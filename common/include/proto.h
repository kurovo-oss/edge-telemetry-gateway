#ifndef EDGELINK_PROTO_H
#define EDGELINK_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROTO_SOF0          0xAAU
#define PROTO_SOF1          0x55U
#define PROTO_VERSION_V1    0x01U

#define PROTO_SOF_LEN       2U
#define PROTO_HEADER_LEN    7U   /* VER(1) + SEQ(1) + DEV_ID(2) + CMD(1) + LEN(2) */
#define PROTO_CRC_LEN       2U
#define PROTO_MAX_PAYLOAD   256U
#define PROTO_MIN_FRAME_LEN (PROTO_SOF_LEN + PROTO_HEADER_LEN + PROTO_CRC_LEN)
#define PROTO_MAX_FRAME_LEN (PROTO_MIN_FRAME_LEN + PROTO_MAX_PAYLOAD)

#define PROTO_HEARTBEAT_PAYLOAD_LEN    8U
#define PROTO_TELEMETRY_PAYLOAD_LEN    9U
#define PROTO_SET_INTERVAL_PAYLOAD_LEN 4U
#define PROTO_CTRL_GPIO_PAYLOAD_LEN    2U
#define PROTO_ACK_PAYLOAD_LEN          3U

#define PROTO_INTERVAL_MIN_MS 200U
#define PROTO_INTERVAL_MAX_MS 60000U

typedef enum {
    PROTO_CMD_HEARTBEAT    = 0x01U,
    PROTO_CMD_TELEMETRY    = 0x02U,
    PROTO_CMD_SET_INTERVAL = 0x10U,
    PROTO_CMD_CTRL_GPIO    = 0x11U,
    PROTO_CMD_ACK          = 0x80U
} proto_cmd_t;

typedef enum {
    PROTO_STATUS_OK            = 0x00U,
    PROTO_STATUS_ERR_UNKNOWN   = 0x01U,
    PROTO_STATUS_ERR_PARAM     = 0x02U,
    PROTO_STATUS_ERR_UNSUP_CMD = 0x03U,
    PROTO_STATUS_ERR_BUSY      = 0x04U
} proto_status_t;

typedef enum {
    PROTO_GPIO_LED0 = 0U,
    PROTO_GPIO_LED1 = 1U,
    PROTO_GPIO_BEEP = 2U
} proto_gpio_target_t;

typedef enum {
    PROTO_GPIO_OFF    = 0U,
    PROTO_GPIO_ON     = 1U,
    PROTO_GPIO_TOGGLE = 2U
} proto_gpio_action_t;

typedef struct {
    uint32_t uptime_ms;
    uint32_t interval_ms;
} proto_heartbeat_t;

typedef struct {
    uint32_t uptime_ms;
    int16_t temp_c_x100;
    uint16_t adc_mv;
    uint8_t led_state;
} proto_telemetry_t;

typedef struct {
    uint32_t interval_ms;
} proto_set_interval_t;

typedef struct {
    uint8_t target;
    uint8_t action;
} proto_ctrl_gpio_t;

typedef struct {
    uint8_t orig_seq;
    uint8_t orig_cmd;
    uint8_t status;
} proto_ack_t;

typedef struct {
    uint8_t ver;
    uint8_t seq;
    uint16_t dev_id;
    uint8_t cmd;
    uint16_t len;
    uint8_t payload[PROTO_MAX_PAYLOAD];
} proto_frame_t;

typedef enum {
    PROTO_STATE_WAIT_SOF0 = 0,
    PROTO_STATE_WAIT_SOF1,
    PROTO_STATE_READ_HEADER,
    PROTO_STATE_READ_PAYLOAD,
    PROTO_STATE_READ_CRC
} proto_parser_state_t;

typedef struct {
    uint32_t rx_frames;
    uint32_t crc_errors;
    uint32_t len_errors;
    uint32_t ver_errors;
} proto_stats_t;

typedef struct {
    proto_parser_state_t state;
    uint8_t hdr_buf[PROTO_HEADER_LEN];
    size_t idx;
    uint8_t crc_buf[PROTO_CRC_LEN];
    proto_frame_t frame;
    proto_stats_t stats;
} proto_parser_t;

typedef void (*proto_frame_cb_t)(const proto_frame_t *frame, void *user_ctx);

/* Frame encoding */
size_t proto_encode_frame(const proto_frame_t *frame, uint8_t *out_buf, size_t out_cap);

/* Payload serializers / deserializers (explicit little-endian) */
size_t proto_encode_heartbeat(const proto_heartbeat_t *in, uint8_t *buf, size_t cap);
bool proto_decode_heartbeat(const uint8_t *buf, size_t len, proto_heartbeat_t *out);

size_t proto_encode_telemetry(const proto_telemetry_t *in, uint8_t *buf, size_t cap);
bool proto_decode_telemetry(const uint8_t *buf, size_t len, proto_telemetry_t *out);

size_t proto_encode_set_interval(const proto_set_interval_t *in, uint8_t *buf, size_t cap);
bool proto_decode_set_interval(const uint8_t *buf, size_t len, proto_set_interval_t *out);

size_t proto_encode_ctrl_gpio(const proto_ctrl_gpio_t *in, uint8_t *buf, size_t cap);
bool proto_decode_ctrl_gpio(const uint8_t *buf, size_t len, proto_ctrl_gpio_t *out);

size_t proto_encode_ack(const proto_ack_t *in, uint8_t *buf, size_t cap);
bool proto_decode_ack(const uint8_t *buf, size_t len, proto_ack_t *out);

/* Streaming FSM parser */
void proto_parser_init(proto_parser_t *parser);
void proto_parser_reset_state(proto_parser_t *parser);
bool proto_parser_feed_byte(proto_parser_t *parser, uint8_t byte, proto_frame_t *out_frame);
size_t proto_parser_feed(proto_parser_t *parser,
                         const uint8_t *data,
                         size_t len,
                         proto_frame_cb_t cb,
                         void *user_ctx);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_PROTO_H */
