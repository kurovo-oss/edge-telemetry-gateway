#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_node.h"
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

/* ---- Fake BSP backend for PC host testing of exact STM32 app_node.c ---- */
static uint32_t s_tick_ms = 0U;
static uint8_t s_rx_buf[512];
static ring_buffer_t s_rx_rb;
static uint8_t s_tx_buf[1024];
static size_t s_tx_len = 0U;
static uint8_t s_gpio_mask = 0U;
static int16_t s_fake_temp = 2645; /* 26.45 C */
static uint16_t s_fake_adc = 1424U;
static bool s_key0_raw = false;

static void fake_bsp_reset(void) {
    s_tick_ms = 0U;
    (void)rb_init(&s_rx_rb, s_rx_buf, sizeof(s_rx_buf));
    s_tx_len = 0U;
    s_gpio_mask = 0U;
    s_fake_temp = 2645;
    s_fake_adc = 1424U;
    s_key0_raw = false;
}

static uint32_t fake_get_tick_ms(void) {
    return s_tick_ms;
}

static size_t fake_uart_write(const uint8_t *data, size_t len) {
    ASSERT_TRUE((s_tx_len + len) <= sizeof(s_tx_buf));
    memcpy(&s_tx_buf[s_tx_len], data, len);
    s_tx_len += len;
    return len;
}

static size_t fake_uart_read(uint8_t *out, size_t max_len) {
    return rb_read(&s_rx_rb, out, max_len);
}

static void fake_gpio_set(uint8_t target, uint8_t action) {
    uint8_t bit = (uint8_t)(1U << target);
    if (action == PROTO_GPIO_OFF) {
        s_gpio_mask = (uint8_t)(s_gpio_mask & (uint8_t)(~bit));
    } else if (action == PROTO_GPIO_ON) {
        s_gpio_mask = (uint8_t)(s_gpio_mask | bit);
    } else if (action == PROTO_GPIO_TOGGLE) {
        s_gpio_mask = (uint8_t)(s_gpio_mask ^ bit);
    }
}

static uint8_t fake_gpio_get_mask(void) {
    return s_gpio_mask;
}

static void fake_read_sensor(int16_t *temp_c_x100, uint16_t *adc_mv) {
    *temp_c_x100 = s_fake_temp;
    *adc_mv = s_fake_adc;
}

static bool fake_key0_is_pressed(void) {
    return s_key0_raw;
}

static const bsp_ops_t s_fake_ops = {
    .get_tick_ms = fake_get_tick_ms,
    .uart_write = fake_uart_write,
    .uart_read = fake_uart_read,
    .gpio_set = fake_gpio_set,
    .gpio_get_mask = fake_gpio_get_mask,
    .read_sensor = fake_read_sensor,
    .key0_is_pressed = fake_key0_is_pressed
};

typedef struct {
    proto_frame_t frames[16];
    size_t count;
} tx_capture_t;

static void capture_cb(const proto_frame_t *frame, void *ctx) {
    tx_capture_t *cap = (tx_capture_t *)ctx;
    ASSERT_TRUE(cap->count < 16U);
    cap->frames[cap->count++] = *frame;
}

static tx_capture_t drain_tx_frames(void) {
    proto_parser_t p;
    proto_parser_init(&p);
    tx_capture_t cap;
    memset(&cap, 0, sizeof(cap));
    (void)proto_parser_feed(&p, s_tx_buf, s_tx_len, capture_cb, &cap);
    s_tx_len = 0U;
    return cap;
}

static void inject_cmd_frame(uint8_t seq, uint16_t dev_id, uint8_t cmd, const uint8_t *payload, uint16_t len) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = seq;
    tx.dev_id = dev_id;
    tx.cmd = cmd;
    tx.len = len;
    if (len > 0U) {
        memcpy(tx.payload, payload, len);
    }
    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    ASSERT_TRUE(n > 0U);
    ASSERT_EQ_U32(rb_write(&s_rx_rb, wire, n), n);
}

static void test_boot_periodic_and_tick_wraparound(void) {
    fake_bsp_reset();
    app_node_t node;
    ASSERT_TRUE(!app_node_init(NULL, 1U, &s_fake_ops));
    ASSERT_TRUE(!app_node_init(&node, 0U, &s_fake_ops));
    ASSERT_TRUE(!app_node_init(&node, 1U, NULL));

    /* Start near uint32_t wrap-around (49.7-day SysTick overflow!) */
    s_tick_ms = 0xFFFFF800U;
    ASSERT_TRUE(app_node_init(&node, 1U, &s_fake_ops));

    /* First poll emits immediate heartbeat + telemetry */
    app_node_poll(&node);
    tx_capture_t cap = drain_tx_frames();
    ASSERT_EQ_U32(cap.count, 2U);
    ASSERT_EQ_U32(cap.frames[0].cmd, PROTO_CMD_HEARTBEAT);
    ASSERT_EQ_U32(cap.frames[1].cmd, PROTO_CMD_TELEMETRY);

    proto_telemetry_t tel;
    ASSERT_TRUE(proto_decode_telemetry(cap.frames[1].payload, cap.frames[1].len, &tel));
    ASSERT_TRUE(tel.temp_c_x100 == 2645);
    ASSERT_EQ_U32(tel.adc_mv, 1424U);

    /* Advance 2000ms across 0xFFFFFFFF -> 0x00000000 wrap-around */
    s_tick_ms += 2000U;
    app_node_poll(&node);
    cap = drain_tx_frames();
    ASSERT_EQ_U32(cap.count, 1U);
    ASSERT_EQ_U32(cap.frames[0].cmd, PROTO_CMD_TELEMETRY);

    /* Advance another 1000ms (total 3000ms since boot) -> heartbeat + LED1 toggle */
    s_tick_ms += 1000U;
    app_node_poll(&node);
    cap = drain_tx_frames();
    ASSERT_EQ_U32(cap.count, 1U);
    ASSERT_EQ_U32(cap.frames[0].cmd, PROTO_CMD_HEARTBEAT);
    ASSERT_TRUE((s_gpio_mask & (1U << PROTO_GPIO_LED1)) != 0U);
}

static void test_remote_commands_and_error_acks(void) {
    fake_bsp_reset();
    app_node_t node;
    ASSERT_TRUE(app_node_init(&node, 1U, &s_fake_ops));
    app_node_poll(&node);
    (void)drain_tx_frames();

    /* 1. Valid CTRL_GPIO: turn on LED0 and BEEP */
    uint8_t pl[8];
    proto_ctrl_gpio_t gp = {.target = PROTO_GPIO_LED0, .action = PROTO_GPIO_ON};
    size_t plen = proto_encode_ctrl_gpio(&gp, pl, sizeof(pl));
    inject_cmd_frame(11U, 1U, PROTO_CMD_CTRL_GPIO, pl, (uint16_t)plen);

    gp.target = PROTO_GPIO_BEEP;
    gp.action = PROTO_GPIO_ON;
    plen = proto_encode_ctrl_gpio(&gp, pl, sizeof(pl));
    inject_cmd_frame(12U, 1U, PROTO_CMD_CTRL_GPIO, pl, (uint16_t)plen);

    /* 2. Valid SET_INTERVAL = 500ms */
    proto_set_interval_t si = {.interval_ms = 500U};
    plen = proto_encode_set_interval(&si, pl, sizeof(pl));
    inject_cmd_frame(13U, 1U, PROTO_CMD_SET_INTERVAL, pl, (uint16_t)plen);

    /* 3. Invalid SET_INTERVAL = 50ms -> must reply ERR_PARAM */
    si.interval_ms = 50U;
    plen = proto_encode_set_interval(&si, pl, sizeof(pl));
    inject_cmd_frame(14U, 1U, PROTO_CMD_SET_INTERVAL, pl, (uint16_t)plen);

    /* 4. Command for a different dev_id (99) -> must be ignored */
    inject_cmd_frame(15U, 99U, PROTO_CMD_SET_INTERVAL, pl, (uint16_t)plen);

    /* Poll multiple times to drain RX buffer */
    app_node_poll(&node);
    app_node_poll(&node);

    ASSERT_EQ_U32(s_gpio_mask, (1U << PROTO_GPIO_LED0) | (1U << PROTO_GPIO_BEEP));
    ASSERT_EQ_U32(node.sample_interval_ms, 500U);

    tx_capture_t cap = drain_tx_frames();
    ASSERT_EQ_U32(cap.count, 4U);
    proto_ack_t ack;

    ASSERT_TRUE(proto_decode_ack(cap.frames[0].payload, cap.frames[0].len, &ack));
    ASSERT_EQ_U32(ack.orig_seq, 11U);
    ASSERT_EQ_U32(ack.status, PROTO_STATUS_OK);

    ASSERT_TRUE(proto_decode_ack(cap.frames[1].payload, cap.frames[1].len, &ack));
    ASSERT_EQ_U32(ack.orig_seq, 12U);
    ASSERT_EQ_U32(ack.status, PROTO_STATUS_OK);

    ASSERT_TRUE(proto_decode_ack(cap.frames[2].payload, cap.frames[2].len, &ack));
    ASSERT_EQ_U32(ack.orig_seq, 13U);
    ASSERT_EQ_U32(ack.status, PROTO_STATUS_OK);

    ASSERT_TRUE(proto_decode_ack(cap.frames[3].payload, cap.frames[3].len, &ack));
    ASSERT_EQ_U32(ack.orig_seq, 14U);
    ASSERT_EQ_U32(ack.status, PROTO_STATUS_ERR_PARAM);
}

static void test_key0_debounce_and_alarm_silence(void) {
    fake_bsp_reset();
    app_node_t node;
    ASSERT_TRUE(app_node_init(&node, 1U, &s_fake_ops));
    app_node_poll(&node);
    (void)drain_tx_frames();

    /* Turn BEEP alarm ON */
    fake_gpio_set(PROTO_GPIO_BEEP, PROTO_GPIO_ON);
    ASSERT_TRUE((s_gpio_mask & (1U << PROTO_GPIO_BEEP)) != 0U);

    /* Short 10ms bounce (< 20ms threshold) must NOT trigger */
    s_tick_ms = 100U;
    s_key0_raw = true;
    app_node_poll(&node);
    s_tick_ms = 110U;
    s_key0_raw = false;
    app_node_poll(&node);
    tx_capture_t cap = drain_tx_frames();
    ASSERT_EQ_U32(cap.count, 0U);
    ASSERT_TRUE((s_gpio_mask & (1U << PROTO_GPIO_BEEP)) != 0U);

    /* Stable press held >= 20ms must silence BEEP and emit immediate telemetry */
    s_tick_ms = 200U;
    s_key0_raw = true;
    app_node_poll(&node);
    s_tick_ms = 225U;
    app_node_poll(&node);
    cap = drain_tx_frames();
    ASSERT_EQ_U32(cap.count, 1U);
    ASSERT_EQ_U32(cap.frames[0].cmd, PROTO_CMD_TELEMETRY);
    ASSERT_TRUE((s_gpio_mask & (1U << PROTO_GPIO_BEEP)) == 0U);
}

int main(void) {
    test_boot_periodic_and_tick_wraparound();
    test_remote_commands_and_error_acks();
    test_key0_debounce_and_alarm_silence();
    printf("test_stm32_app (host-simulated STM32 app_node): ALL PASSED\n");
    return 0;
}
