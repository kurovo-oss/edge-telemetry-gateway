#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crc16.h"
#include "proto.h"
#include "ring_buffer.h"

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

typedef struct {
    proto_frame_t frames[16];
    size_t count;
} frame_collector_t;

static void collect_frame_cb(const proto_frame_t *frame, void *user_ctx) {
    frame_collector_t *c = (frame_collector_t *)user_ctx;
    ASSERT_TRUE(c->count < 16U);
    c->frames[c->count++] = *frame;
}

static size_t make_heartbeat_wire(uint8_t seq,
                                  uint16_t dev_id,
                                  uint32_t uptime_ms,
                                  uint32_t interval_ms,
                                  uint8_t *out,
                                  size_t cap) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = seq;
    tx.dev_id = dev_id;
    tx.cmd = PROTO_CMD_HEARTBEAT;
    proto_heartbeat_t hb = {.uptime_ms = uptime_ms, .interval_ms = interval_ms};
    tx.len = (uint16_t)proto_encode_heartbeat(&hb, tx.payload, sizeof(tx.payload));
    return proto_encode_frame(&tx, out, cap);
}

static void test_crc16_standard_vector(void) {
    const uint8_t sample[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    ASSERT_EQ_U32(crc16_ccitt(sample, sizeof(sample)), 0x29B1U);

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
    size_t n = make_heartbeat_wire(1U, 0x0001U, 123456U, 2000U, wire, sizeof(wire));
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

    /* 2. Telemetry (negative temperature) */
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

    /* 4. Zero-length payload */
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

static void test_sticky_packets(void) {
    uint8_t stream[PROTO_MAX_FRAME_LEN * 3U];
    size_t pos = 0U;
    pos += make_heartbeat_wire(10U, 1U, 100U, 1000U, stream + pos, sizeof(stream) - pos);
    pos += make_heartbeat_wire(11U, 2U, 200U, 2000U, stream + pos, sizeof(stream) - pos);
    pos += make_heartbeat_wire(12U, 3U, 300U, 3000U, stream + pos, sizeof(stream) - pos);

    proto_parser_t parser;
    proto_parser_init(&parser);
    frame_collector_t col;
    memset(&col, 0, sizeof(col));

    size_t count = proto_parser_feed(&parser, stream, pos, collect_frame_cb, &col);
    ASSERT_EQ_U32(count, 3U);
    ASSERT_EQ_U32(col.count, 3U);
    ASSERT_EQ_U32(col.frames[0].seq, 10U);
    ASSERT_EQ_U32(col.frames[1].seq, 11U);
    ASSERT_EQ_U32(col.frames[2].seq, 12U);
    ASSERT_EQ_U32(col.frames[2].dev_id, 3U);
}

static void test_fragmented_via_ring_buffer(void) {
    /* Simulate UART ISR writing chunks into ring_buffer while main loop parses. */
    uint8_t rb_storage[32];
    ring_buffer_t rb;
    ASSERT_TRUE(rb_init(&rb, rb_storage, sizeof(rb_storage)));

    uint8_t stream[512];
    size_t total = 0U;
    stream[total++] = 0x13U;
    stream[total++] = 0xAAU; /* noise */
    total += make_heartbeat_wire(21U, 0x0010U, 1000U, 500U, stream + total, sizeof(stream) - total);
    stream[total++] = 0x00U;
    stream[total++] = 0x55U; /* trailing noise */
    total += make_heartbeat_wire(22U, 0x0010U, 1500U, 500U, stream + total, sizeof(stream) - total);
    total += make_heartbeat_wire(23U, 0x0010U, 2000U, 500U, stream + total, sizeof(stream) - total);

    proto_parser_t parser;
    proto_parser_init(&parser);
    frame_collector_t col;
    memset(&col, 0, sizeof(col));

    const size_t chunk_pattern[5] = {1U, 3U, 2U, 5U, 1U};
    size_t sent = 0U;
    size_t step = 0U;
    while (sent < total || !rb_is_empty(&rb)) {
        if (sent < total) {
            size_t want = chunk_pattern[step % 5U];
            if (want > total - sent) {
                want = total - sent;
            }
            sent += rb_write(&rb, stream + sent, want);
        }

        uint8_t tmp[4];
        size_t got = rb_read(&rb, tmp, sizeof(tmp));
        if (got > 0U) {
            (void)proto_parser_feed(&parser, tmp, got, collect_frame_cb, &col);
        }
        step++;
    }

    ASSERT_EQ_U32(col.count, 3U);
    ASSERT_EQ_U32(col.frames[0].seq, 21U);
    ASSERT_EQ_U32(col.frames[1].seq, 22U);
    ASSERT_EQ_U32(col.frames[2].seq, 23U);
    ASSERT_EQ_U32(parser.stats.crc_errors, 0U);
}

static void test_noise_and_fake_sof_recovery(void) {
    proto_parser_t parser;
    proto_parser_init(&parser);
    frame_collector_t col;
    memset(&col, 0, sizeof(col));

    uint8_t valid[PROTO_MAX_FRAME_LEN];
    size_t vlen = make_heartbeat_wire(77U, 0x0007U, 777U, 1000U, valid, sizeof(valid));

    /* Case 1: 0xAA 0xAA 0x55 -> valid frame (skip first 0xAA of valid since prefix provides 0xAA 0xAA) */
    uint8_t buf1[PROTO_MAX_FRAME_LEN + 8U];
    buf1[0] = 0x12U;
    buf1[1] = 0xAAU;
    buf1[2] = 0x00U;
    buf1[3] = 0xAAU; /* extra 0xAA right before valid's 0xAA 0x55 */
    memcpy(buf1 + 4U, valid, vlen);
    ASSERT_EQ_U32(proto_parser_feed(&parser, buf1, vlen + 4U, collect_frame_cb, &col), 1U);
    ASSERT_EQ_U32(col.frames[0].seq, 77U);

    /* Case 2: 0xAA 0x55 immediately followed by a real frame (0xAA 0x55 0xAA 0x55 0x01 ...) */
    uint8_t buf2[PROTO_MAX_FRAME_LEN + 2U];
    buf2[0] = PROTO_SOF0;
    buf2[1] = PROTO_SOF1;
    memcpy(buf2 + 2U, valid, vlen);
    ASSERT_EQ_U32(proto_parser_feed(&parser, buf2, vlen + 2U, collect_frame_cb, &col), 1U);
    ASSERT_EQ_U32(col.count, 2U);
    ASSERT_EQ_U32(col.frames[1].seq, 77U);
    ASSERT_EQ_U32(parser.stats.ver_errors, 1U);
}

static void test_embedded_sof_in_max_payload(void) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = 99U;
    tx.dev_id = 0xBEEFU;
    tx.cmd = PROTO_CMD_TELEMETRY;
    tx.len = PROTO_MAX_PAYLOAD; /* 256 bytes */
    for (size_t i = 0U; i < PROTO_MAX_PAYLOAD; i += 2U) {
        tx.payload[i] = PROTO_SOF0;
        tx.payload[i + 1U] = PROTO_SOF1;
    }

    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    ASSERT_EQ_U32(n, PROTO_MAX_FRAME_LEN);

    proto_parser_t parser;
    proto_parser_init(&parser);
    frame_collector_t col;
    memset(&col, 0, sizeof(col));

    ASSERT_EQ_U32(proto_parser_feed(&parser, wire, n, collect_frame_cb, &col), 1U);
    ASSERT_EQ_U32(col.frames[0].len, PROTO_MAX_PAYLOAD);
    ASSERT_TRUE(memcmp(col.frames[0].payload, tx.payload, PROTO_MAX_PAYLOAD) == 0);
}

static void test_crc_1bit_corruption_and_recovery(void) {
    uint8_t good[PROTO_MAX_FRAME_LEN];
    size_t len = make_heartbeat_wire(5U, 1U, 500U, 1000U, good, sizeof(good));

    proto_parser_t parser;
    proto_parser_init(&parser);
    frame_collector_t col;
    memset(&col, 0, sizeof(col));

    /* Flip 1 bit in header (SEQ byte), payload, and CRC byte */
    const size_t flip_positions[3] = {3U, PROTO_SOF_LEN + PROTO_HEADER_LEN, len - 1U};
    for (size_t k = 0U; k < 3U; ++k) {
        uint8_t bad[PROTO_MAX_FRAME_LEN];
        memcpy(bad, good, len);
        bad[flip_positions[k]] ^= 0x01U;
        ASSERT_EQ_U32(proto_parser_feed(&parser, bad, len, collect_frame_cb, &col), 0U);
    }
    ASSERT_EQ_U32(parser.stats.crc_errors, 3U);

    /* Immediately following valid frame must recover cleanly */
    ASSERT_EQ_U32(proto_parser_feed(&parser, good, len, collect_frame_cb, &col), 1U);
    ASSERT_EQ_U32(col.count, 1U);
    ASSERT_EQ_U32(col.frames[0].seq, 5U);
}

static void test_invalid_version_and_oversize_len(void) {
    proto_parser_t parser;
    proto_parser_init(&parser);
    frame_collector_t col;
    memset(&col, 0, sizeof(col));

    /* Bad version (0x99) */
    const uint8_t bad_ver[9] = {0xAA, 0x55, 0x99, 0x01, 0x01, 0x00, 0x01, 0x00, 0x00};
    ASSERT_EQ_U32(proto_parser_feed(&parser, bad_ver, sizeof(bad_ver), collect_frame_cb, &col), 0U);
    ASSERT_EQ_U32(parser.stats.ver_errors, 1U);

    /* Oversize payload length = 257 (0x0101 LE) */
    const uint8_t bad_len_257[9] = {0xAA, 0x55, 0x01, 0x01, 0x01, 0x00, 0x01, 0x01, 0x01};
    ASSERT_EQ_U32(proto_parser_feed(&parser, bad_len_257, sizeof(bad_len_257), collect_frame_cb, &col), 0U);
    ASSERT_EQ_U32(parser.stats.len_errors, 1U);

    /* Oversize payload length = 65535 (0xFFFF LE) */
    const uint8_t bad_len_max[9] = {0xAA, 0x55, 0x01, 0x02, 0x01, 0x00, 0x01, 0xFF, 0xFF};
    ASSERT_EQ_U32(proto_parser_feed(&parser, bad_len_max, sizeof(bad_len_max), collect_frame_cb, &col), 0U);
    ASSERT_EQ_U32(parser.stats.len_errors, 2U);

    /* Next valid frame must still decode */
    uint8_t good[PROTO_MAX_FRAME_LEN];
    size_t len = make_heartbeat_wire(88U, 1U, 888U, 1000U, good, sizeof(good));
    ASSERT_EQ_U32(proto_parser_feed(&parser, good, len, collect_frame_cb, &col), 1U);
    ASSERT_EQ_U32(col.frames[0].seq, 88U);
}

static void test_invalid_api_args(void) {
    uint8_t small_buf[4];
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.len = 10U;

    ASSERT_EQ_U32(proto_encode_frame(NULL, small_buf, sizeof(small_buf)), 0U);
    ASSERT_EQ_U32(proto_encode_frame(&tx, NULL, 64U), 0U);
    ASSERT_EQ_U32(proto_encode_frame(&tx, small_buf, sizeof(small_buf)), 0U);
    tx.len = PROTO_MAX_PAYLOAD + 1U;
    uint8_t big_buf[PROTO_MAX_FRAME_LEN + 16U];
    ASSERT_EQ_U32(proto_encode_frame(&tx, big_buf, sizeof(big_buf)), 0U);

    /* Payload encode/decode guards */
    proto_heartbeat_t hb;
    proto_telemetry_t tel;
    proto_set_interval_t si;
    proto_ctrl_gpio_t gp;
    proto_ack_t ack;

    ASSERT_EQ_U32(proto_encode_heartbeat(NULL, big_buf, sizeof(big_buf)), 0U);
    ASSERT_EQ_U32(proto_encode_heartbeat(&hb, small_buf, sizeof(small_buf)), 0U);
    ASSERT_TRUE(!proto_decode_heartbeat(small_buf, 3U, &hb));
    ASSERT_TRUE(!proto_decode_heartbeat(NULL, PROTO_HEARTBEAT_PAYLOAD_LEN, &hb));

    ASSERT_EQ_U32(proto_encode_telemetry(&tel, small_buf, sizeof(small_buf)), 0U);
    ASSERT_TRUE(!proto_decode_telemetry(small_buf, 4U, &tel));

    ASSERT_EQ_U32(proto_encode_set_interval(&si, small_buf, 2U), 0U);
    ASSERT_TRUE(!proto_decode_set_interval(small_buf, 2U, &si));

    ASSERT_EQ_U32(proto_encode_ctrl_gpio(&gp, small_buf, 1U), 0U);
    ASSERT_TRUE(!proto_decode_ctrl_gpio(small_buf, 1U, &gp));

    ASSERT_EQ_U32(proto_encode_ack(&ack, small_buf, 2U), 0U);
    ASSERT_TRUE(!proto_decode_ack(small_buf, 2U, &ack));

    /* Parser NULL safety */
    proto_parser_init(NULL);
    proto_parser_reset_state(NULL);
    ASSERT_TRUE(!proto_parser_feed_byte(NULL, 0xAAU, NULL));
    ASSERT_EQ_U32(proto_parser_feed(NULL, small_buf, 4U, NULL, NULL), 0U);
}

int main(void) {
    test_crc16_standard_vector();
    test_roundtrip_all_v1_commands();
    test_sticky_packets();
    test_fragmented_via_ring_buffer();
    test_noise_and_fake_sof_recovery();
    test_embedded_sof_in_max_payload();
    test_crc_1bit_corruption_and_recovery();
    test_invalid_version_and_oversize_len();
    test_invalid_api_args();
    printf("test_proto (T1.3 full adversarial suite): ALL PASSED\n");
    return 0;
}
