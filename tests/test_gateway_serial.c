#define _XOPEN_SOURCE 700

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gateway.h"
#include "proto.h"

#define ASSERT_TRUE(cond)                                                          \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

typedef struct {
    int master_fd;
    volatile bool stop;
    bool got_gpio_cmd;
} pty_peer_ctx_t;

static void write_all_fd(int fd, const uint8_t *buf, size_t len) {
    size_t sent = 0U;
    while (sent < len) {
        ssize_t n = write(fd, buf + sent, len - sent);
        if (n > 0) {
            sent += (size_t)n;
        } else if ((n < 0) && (errno == EINTR)) {
            continue;
        } else {
            break;
        }
    }
}

static void peer_on_frame(const proto_frame_t *frame, void *user_ctx) {
    pty_peer_ctx_t *ctx = (pty_peer_ctx_t *)user_ctx;
    if (frame->cmd == PROTO_CMD_CTRL_GPIO) {
        ctx->got_gpio_cmd = true;
        proto_frame_t ack_f;
        memset(&ack_f, 0, sizeof(ack_f));
        ack_f.ver = PROTO_VERSION_V1;
        ack_f.seq = 99U;
        ack_f.dev_id = frame->dev_id;
        ack_f.cmd = PROTO_CMD_ACK;
        proto_ack_t ack = {
            .orig_seq = frame->seq,
            .orig_cmd = frame->cmd,
            .status = PROTO_STATUS_OK
        };
        ack_f.len = (uint16_t)proto_encode_ack(&ack, ack_f.payload, sizeof(ack_f.payload));
        uint8_t wire[PROTO_MAX_FRAME_LEN];
        size_t n = proto_encode_frame(&ack_f, wire, sizeof(wire));
        ASSERT_TRUE(n > 0U);
        write_all_fd(ctx->master_fd, wire, n);
    }
}

static void *pty_peer_thread(void *arg) {
    pty_peer_ctx_t *ctx = (pty_peer_ctx_t *)arg;
    proto_parser_t parser;
    proto_parser_init(&parser);

    while (!ctx->stop) {
        struct pollfd pfd = {.fd = ctx->master_fd, .events = POLLIN, .revents = 0};
        int rc = poll(&pfd, 1U, 50);
        if ((rc > 0) && ((pfd.revents & POLLIN) != 0)) {
            uint8_t buf[128];
            ssize_t n = read(ctx->master_fd, buf, sizeof(buf));
            if (n > 0) {
                (void)proto_parser_feed(&parser, buf, (size_t)n, peer_on_frame, ctx);
            }
        }
    }
    return NULL;
}

static void sleep_ms(uint32_t ms) {
    struct timespec ts = {
        .tv_sec = (time_t)(ms / 1000U),
        .tv_nsec = (long)((ms % 1000U) * 1000000U)
    };
    (void)nanosleep(&ts, NULL);
}

int main(void) {
    const char *db_path = "/tmp/edgelink_t24_serial.db";
    (void)unlink(db_path);
    (void)unlink("/tmp/edgelink_t24_serial.db-wal");
    (void)unlink("/tmp/edgelink_t24_serial.db-shm");

    /* 1. Open Linux pseudo-terminal pair simulating /dev/ttyUSB0 */
    int master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    ASSERT_TRUE(master_fd >= 0);
    ASSERT_TRUE(grantpt(master_fd) == 0);
    ASSERT_TRUE(unlockpt(master_fd) == 0);

    const char *slave_path = ptsname(master_fd);
    ASSERT_TRUE(slave_path != NULL);

    /* 2. Start gateway in serial-only mode with 2-second heartbeat timeout */
    gateway_config_t cfg = {
        .tcp_port = 0U,
        .db_path = db_path,
        .serial_dev = slave_path,
        .serial_baud = 115200U,
        .queue_capacity = 64U,
        .heartbeat_timeout_s = 2U
    };
    gateway_t *gw = gateway_start(&cfg);
    ASSERT_TRUE(gw != NULL);

    pty_peer_ctx_t peer = {.master_fd = master_fd, .stop = false, .got_gpio_cmd = false};
    pthread_t peer_tid;
    ASSERT_TRUE(pthread_create(&peer_tid, NULL, pty_peer_thread, &peer) == 0);

    /* 3. Send telemetry containing tricky control bytes: 0x03(ETX), 0x0D(CR), 0x0A(LF), 0x11(XON), 0x13(XOFF) */
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = 1U;
    tx.dev_id = 1U;
    tx.cmd = PROTO_CMD_TELEMETRY;
    proto_telemetry_t tel = {
        .uptime_ms = 0x13110A0DU,  /* embeds 0x0D, 0x0A, 0x11, 0x13 */
        .temp_c_x100 = 0x030AU,    /* embeds 0x0A, 0x03 (Ctrl-C) */
        .adc_mv = 1500U,
        .led_state = 0x03U
    };
    tx.len = (uint16_t)proto_encode_telemetry(&tel, tx.payload, sizeof(tx.payload));
    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    ASSERT_TRUE(n > 0U);
    write_all_fd(master_fd, wire, n);

    /* Wait until gateway ingests telemetry */
    storage_telemetry_t rows[4];
    int got_rows = 0;
    for (int tries = 0; tries < 20; ++tries) {
        got_rows = gateway_query_history(gw, 1U, rows, 4U);
        if (got_rows >= 1) {
            break;
        }
        sleep_ms(50U);
    }
    ASSERT_TRUE(got_rows == 1);
    ASSERT_TRUE(rows[0].uptime_ms == 0x13110A0DU);
    ASSERT_TRUE(rows[0].temp_c_x100 == 0x030AU);
    ASSERT_TRUE(rows[0].led_state == 0x03U);

    /* 4. Verify device listed as ONLINE over "serial" */
    storage_device_t devs[4];
    ASSERT_TRUE(gateway_list_devices(gw, devs, 4U) == 1);
    ASSERT_TRUE(strcmp(devs[0].transport, "serial") == 0);
    ASSERT_TRUE(devs[0].online);

    /* 5. Verify bidirectional control + ACK over serial */
    uint8_t dev_status = 0xFFU;
    gateway_cmd_result_t cmd_res =
        gateway_ctrl_gpio_sync(gw, 1U, PROTO_GPIO_LED0, PROTO_GPIO_ON, 1500U, &dev_status);
    ASSERT_TRUE(cmd_res == GW_CMD_OK);
    ASSERT_TRUE(dev_status == PROTO_STATUS_OK);
    ASSERT_TRUE(peer.got_gpio_cmd);

    /* 6. Stay silent for > 2s and verify automatic heartbeat timeout marks device OFFLINE */
    bool became_offline = false;
    for (int tries = 0; tries < 40; ++tries) {
        sleep_ms(100U);
        if ((gateway_list_devices(gw, devs, 4U) == 1) && !devs[0].online) {
            became_offline = true;
            break;
        }
    }
    ASSERT_TRUE(became_offline);

    peer.stop = true;
    (void)pthread_join(peer_tid, NULL);
    gateway_stop(gw);
    close(master_fd);

    (void)unlink(db_path);
    (void)unlink("/tmp/edgelink_t24_serial.db-wal");
    (void)unlink("/tmp/edgelink_t24_serial.db-shm");

    printf("test_gateway_serial (PTY raw + ACK + timeout): ALL PASSED\n");
    return 0;
}
