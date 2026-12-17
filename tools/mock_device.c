#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "proto.h"

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int signo) {
    (void)signo;
    g_stop = 1;
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static bool send_all(int fd, const uint8_t *buf, size_t len) {
    size_t sent = 0U;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
        } else if ((n < 0) && (errno == EINTR)) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

typedef struct {
    int sock_fd;
    uint16_t dev_id;
    uint8_t seq;
    uint32_t interval_ms;
    uint8_t led_state;
} mock_ctx_t;

static void send_ack(mock_ctx_t *ctx, uint8_t orig_seq, uint8_t orig_cmd, uint8_t status) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = ++ctx->seq;
    tx.dev_id = ctx->dev_id;
    tx.cmd = PROTO_CMD_ACK;

    proto_ack_t ack = {
        .orig_seq = orig_seq,
        .orig_cmd = orig_cmd,
        .status = status
    };
    tx.len = (uint16_t)proto_encode_ack(&ack, tx.payload, sizeof(tx.payload));

    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    if (n > 0U) {
        (void)send_all(ctx->sock_fd, wire, n);
    }
}

static void on_cmd_frame(const proto_frame_t *frame, void *user_ctx) {
    mock_ctx_t *ctx = (mock_ctx_t *)user_ctx;

    if (frame->cmd == PROTO_CMD_SET_INTERVAL) {
        proto_set_interval_t si;
        if (proto_decode_set_interval(frame->payload, frame->len, &si) &&
            (si.interval_ms >= PROTO_INTERVAL_MIN_MS) &&
            (si.interval_ms <= PROTO_INTERVAL_MAX_MS)) {
            ctx->interval_ms = si.interval_ms;
            printf("[mock %u] interval updated to %u ms\n",
                   (unsigned int)ctx->dev_id, (unsigned int)ctx->interval_ms);
            send_ack(ctx, frame->seq, frame->cmd, PROTO_STATUS_OK);
        } else {
            send_ack(ctx, frame->seq, frame->cmd, PROTO_STATUS_ERR_PARAM);
        }
    } else if (frame->cmd == PROTO_CMD_CTRL_GPIO) {
        proto_ctrl_gpio_t gp;
        if (proto_decode_ctrl_gpio(frame->payload, frame->len, &gp) &&
            (gp.target <= PROTO_GPIO_BEEP) &&
            (gp.action <= PROTO_GPIO_TOGGLE)) {
            uint8_t bit = (uint8_t)(1U << gp.target);
            if (gp.action == PROTO_GPIO_OFF) {
                ctx->led_state = (uint8_t)(ctx->led_state & (uint8_t)(~bit));
            } else if (gp.action == PROTO_GPIO_ON) {
                ctx->led_state = (uint8_t)(ctx->led_state | bit);
            } else {
                ctx->led_state = (uint8_t)(ctx->led_state ^ bit);
            }
            printf("[mock %u] gpio target=%u action=%u -> led_state=0x%02X\n",
                   (unsigned int)ctx->dev_id,
                   (unsigned int)gp.target,
                   (unsigned int)gp.action,
                   (unsigned int)ctx->led_state);
            send_ack(ctx, frame->seq, frame->cmd, PROTO_STATUS_OK);
        } else {
            send_ack(ctx, frame->seq, frame->cmd, PROTO_STATUS_ERR_PARAM);
        }
    } else {
        send_ack(ctx, frame->seq, frame->cmd, PROTO_STATUS_ERR_UNSUP_CMD);
    }
    fflush(stdout);
}

static bool send_heartbeat(mock_ctx_t *ctx, uint32_t uptime_ms) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = ++ctx->seq;
    tx.dev_id = ctx->dev_id;
    tx.cmd = PROTO_CMD_HEARTBEAT;

    proto_heartbeat_t hb = {.uptime_ms = uptime_ms, .interval_ms = ctx->interval_ms};
    tx.len = (uint16_t)proto_encode_heartbeat(&hb, tx.payload, sizeof(tx.payload));

    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    return (n > 0U) && send_all(ctx->sock_fd, wire, n);
}

static bool send_telemetry(mock_ctx_t *ctx, uint32_t uptime_ms, uint32_t sample_idx) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = ++ctx->seq;
    tx.dev_id = ctx->dev_id;
    tx.cmd = PROTO_CMD_TELEMETRY;

    /* Smooth deterministic temperature wave around 25.00 C + device offset */
    int wave = (int)(sample_idx % 20U);
    if (wave > 10) {
        wave = 20 - wave;
    }
    int16_t temp = (int16_t)(2400 + (int)(ctx->dev_id % 10U) * 50 + wave * 35);
    uint16_t adc_mv = (uint16_t)(1400U + (unsigned int)wave * 20U);

    proto_telemetry_t tel = {
        .uptime_ms = uptime_ms,
        .temp_c_x100 = temp,
        .adc_mv = adc_mv,
        .led_state = ctx->led_state
    };
    tx.len = (uint16_t)proto_encode_telemetry(&tel, tx.payload, sizeof(tx.payload));

    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    return (n > 0U) && send_all(ctx->sock_fd, wire, n);
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    uint16_t port = 9000U;
    uint16_t dev_id = 100U;
    uint32_t interval_ms = 1000U;
    uint32_t max_samples = 0U; /* 0 = infinite */

    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--host") == 0) && (i + 1 < argc)) {
            host = argv[++i];
        } else if ((strcmp(argv[i], "--port") == 0) && (i + 1 < argc)) {
            port = (uint16_t)strtoul(argv[++i], NULL, 10);
        } else if ((strcmp(argv[i], "--id") == 0) && (i + 1 < argc)) {
            dev_id = (uint16_t)strtoul(argv[++i], NULL, 10);
        } else if ((strcmp(argv[i], "--interval") == 0) && (i + 1 < argc)) {
            interval_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if ((strcmp(argv[i], "--count") == 0) && (i + 1 < argc)) {
            max_samples = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "Usage: %s [--host ip] [--port p] [--id n] [--interval ms] [--count n]\n",
                    argv[0]);
            return 1;
        }
    }

    (void)signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid host: %s\n", host);
        close(fd);
        return 1;
    }

    if (connect(fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) < 0) {
        perror("connect");
        close(fd);
        return 1;
    }

    mock_ctx_t ctx = {
        .sock_fd = fd,
        .dev_id = dev_id,
        .seq = 0U,
        .interval_ms = interval_ms,
        .led_state = 0U
    };

    proto_parser_t parser;
    proto_parser_init(&parser);

    uint64_t start_ms = monotonic_ms();
    uint64_t next_hb_ms = start_ms;
    uint64_t next_tel_ms = start_ms;
    uint32_t sent_samples = 0U;

    printf("[mock %u] connected to %s:%u (interval=%u ms)\n",
           (unsigned int)dev_id, host, (unsigned int)port, (unsigned int)interval_ms);
    fflush(stdout);

    while (!g_stop) {
        uint64_t now = monotonic_ms();
        uint32_t uptime = (uint32_t)(now - start_ms);

        if (now >= next_hb_ms) {
            if (!send_heartbeat(&ctx, uptime)) {
                break;
            }
            next_hb_ms = now + 3000ULL;
        }

        if (now >= next_tel_ms) {
            if (!send_telemetry(&ctx, uptime, sent_samples)) {
                break;
            }
            sent_samples++;
            if ((max_samples > 0U) && (sent_samples >= max_samples)) {
                /* Wait briefly so any pending ACK/commands flush cleanly */
                struct timespec ts = {.tv_sec = 0, .tv_nsec = 100000000L};
                (void)nanosleep(&ts, NULL);
                break;
            }
            next_tel_ms = now + (uint64_t)ctx.interval_ms;
        }

        uint64_t next_due = (next_hb_ms < next_tel_ms) ? next_hb_ms : next_tel_ms;
        int wait_ms = 50;
        if (next_due > now) {
            uint64_t diff = next_due - now;
            if (diff < (uint64_t)wait_ms) {
                wait_ms = (int)diff;
            }
        } else {
            wait_ms = 0;
        }

        struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
        int prc = poll(&pfd, 1U, wait_ms);
        if (prc > 0) {
            if ((pfd.revents & POLLIN) != 0) {
                uint8_t rxbuf[256];
                ssize_t n = recv(fd, rxbuf, sizeof(rxbuf), 0);
                if (n <= 0) {
                    break;
                }
                (void)proto_parser_feed(&parser, rxbuf, (size_t)n, on_cmd_frame, &ctx);
            }
            if ((pfd.revents & (POLLERR | POLLHUP)) != 0) {
                break;
            }
        }
    }

    close(fd);
    printf("[mock %u] exited (sent %u telemetry frames)\n",
           (unsigned int)dev_id, (unsigned int)sent_samples);
    return 0;
}
