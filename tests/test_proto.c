#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crc16.h"
#include "proto.h"

#define ASSERT_TRUE(cond)                                                          \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

#define ASSERT_EQ_U32(actual, expected)                                            \
    do {                                                                           \
        uint32_t _a = (uint32_t)(actual);                                          \
        uint32_t _e = (uint32_t)(expected);                                        \
        if (_a != _e) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s (%u) != %s (%u)\n",                    \
                    __FILE__, __LINE__, #actual, _a, #expected, _e);               \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

static void test_crc16_standard_vector(void) {
    const uint8_t sample[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    ASSERT_EQ_U32(crc16_ccitt(sample, sizeof(sample)), 0x29B1U);

    /* Incremental update must equal one-shot */
    uint16_t inc = crc16_ccitt_update(CRC16_CCITT_INIT, sample, 4U);
    inc = crc16_ccitt_update(inc, sample + 4U, 5U);
    ASSERT_EQ_U32(inc, 0x29B1U);
}

static void test_roundtrip_all_v1_commands(void) {
    proto_parser_t parser;
    proto_parser_init(&parser);

    uint8_t wire[PROTO_MAX_FRAME_LEN];
    proto_frame_t tx;
    proto_frame_t rx;

    /* 1. Heartbeat */
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = 1U;
    tx.dev_id = 0x0001U;
    tx.cmd = PROTO_CMD_HEARTBEAT;
    proto_heartbeat_t hb_in = {.uptime_ms = 123456U, .interval_ms = 2000U};
    tx.len = (uint16_t)proto_encode_heartbeat(&hb_in, tx.payload, sizeof(tx.payload));
    ASSERT_EQ_U32(tx.len, PROTO_HEARTBEAT_PAYLOAD_LEN);

    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    ASSERT_EQ_U32(n, PROTO_MIN_FRAME_LEN + PROTO_HEARTBEAT_PAYLOAD_LEN);

    bool got = false;
    for (size_t i = 0U; i < n; ++i) {
        got = proto_parser_feed_byte(&parser, wire[i], &rx);
        if (i + 1U < n) {
            ASSERT_TRUE(!got);
        }
    }
    ASSERT_TRUE(got);
    ASSERT_EQ_U32(rx.seq, 1U);
    ASSERT_EQ_U32(rx.dev_id, 0x0001U);
    ASSERT_EQ_U32(rx.cmd, PROTO_CMD_HEARTBEAT);

    proto_heartbeat_t hb_out;
    ASSERT_TRUE(proto_decode_heartbeat(rx.payload, rx.len, &hb_out));
    ASSERT_EQ_U32(hb_out.uptime_ms, 123456U);
    ASSERT_EQ_U32(hb_out.interval_ms, 2000U);

    /* 2. Telemetry (including negative temperature check) */
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = 2U;
    tx.dev_id = 0x0102U;
    tx.cmd = PROTO_CMD_TELEMETRY;
    proto_telemetry_t tel_in = {
        .uptime_ms = 987654321U,
        .temp_c_x100 = -1234,
        .adc_mv = 1650U,
        .led_state = 0x05U
    };
    tx.len = (uint16_t)proto_encode_telemetry(&tel_in, tx.payload, sizeof(tx.payload));
    n = proto_encode_frame(&tx, wire, sizeof(wire));
    ASSERT_TRUE(n > 0U);

    for (size_t i = 0U; i < n; ++i) {
        got = proto_parser_feed_byte(&parser, wire[i], &rx);
    }
    ASSERT_TRUE(got);
    proto_telemetry_t tel_out;
    ASSERT_TRUE(proto_decode_telemetry(rx.payload, rx.len, &tel_out));
    ASSERT_EQ_U32(tel_out.uptime_ms, 987654321U);
    ASSERT_TRUE(tel_out.temp_c_x100 == -1234);
    ASSERT_EQ_U32(tel_out.adc_mv, 1650U);
    ASSERT_EQ_U32(tel_out.led_state, 0x05U);

    /* 3. Set interval + Ctrl GPIO + ACK */
    proto_set_interval_t si_in = {.interval_ms = 500U};
    proto_set_interval_t si_out;
    ASSERT_EQ_U32(proto_encode_set_interval(&si_in, tx.payload, sizeof(tx.payload)),
                  PROTO_SET_INTERVAL_PAYLOAD_LEN);
    ASSERT_TRUE(proto_decode_set_interval(tx.payload, PROTO_SET_INTERVAL_PAYLOAD_LEN, &si_out));
    ASSERT_EQ_U32(si_out.interval_ms, 500U);

    proto_ctrl_gpio_t gp_in = {.target = PROTO_GPIO_LED0, .action = PROTO_GPIO_TOGGLE};
    proto_ctrl_gpio_t gp_out;
    ASSERT_EQ_U32(proto_encode_ctrl_gpio(&gp_in, tx.payload, sizeof(tx.payload)),
                  PROTO_CTRL_GPIO_PAYLOAD_LEN);
    ASSERT_TRUE(proto_decode_ctrl_gpio(tx.payload, PROTO_CTRL_GPIO_PAYLOAD_LEN, &gp_out));
    ASSERT_EQ_U32(gp_out.target, PROTO_GPIO_LED0);
    ASSERT_EQ_U32(gp_out.action, PROTO_GPIO_TOGGLE);

    proto_ack_t ack_in = {.orig_seq = 42U, .orig_cmd = PROTO_CMD_CTRL_GPIO, .status = PROTO_STATUS_OK};
    proto_ack_t ack_out;
    ASSERT_EQ_U32(proto_encode_ack(&ack_in, tx.payload, sizeof(tx.payload)),
                  PROTO_ACK_PAYLOAD_LEN);
    ASSERT_TRUE(proto_decode_ack(tx.payload, PROTO_ACK_PAYLOAD_LEN, &ack_out));
    ASSERT_EQ_U32(ack_out.orig_seq, 42U);
    ASSERT_EQ_U32(ack_out.orig_cmd, PROTO_CMD_CTRL_GPIO);
    ASSERT_EQ_U32(ack_out.status, PROTO_STATUS_OK);

    /* Zero-length payload frame */
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = 3U;
    tx.dev_id = 0x0009U;
    tx.cmd = PROTO_CMD_HEARTBEAT;
    tx.len = 0U;
    n = proto_encode_frame(&tx, wire, sizeof(wire));
    ASSERT_EQ_U32(n, PROTO_MIN_FRAME_LEN);
    for (size_t i = 0U; i < n; ++i) {
        got = proto_parser_feed_byte(&parser, wire[i], &rx);
    }
    ASSERT_TRUE(got);
    ASSERT_EQ_U32(rx.len, 0U);
    ASSERT_EQ_U32(parser.stats.rx_frames, 3U);
    ASSERT_EQ_U32(parser.stats.crc_errors, 0U);
}

int main(void) {
    test_crc16_standard_vector();
    test_roundtrip_all_v1_commands();
    printf("test_proto (T1.2 basic): ALL PASSED\n");
    return 0;
}
