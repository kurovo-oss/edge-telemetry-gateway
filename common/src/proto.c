#include "proto.h"

#include <string.h>

#include "crc16.h"

static void put_le16(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
}

static uint16_t get_le16(const uint8_t *src) {
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

static void put_le32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((v >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint32_t get_le32(const uint8_t *src) {
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
}

size_t proto_encode_frame(const proto_frame_t *frame, uint8_t *out_buf, size_t out_cap) {
    if ((frame == NULL) || (out_buf == NULL)) {
        return 0U;
    }
    if (frame->len > PROTO_MAX_PAYLOAD) {
        return 0U;
    }

    size_t total_len = PROTO_MIN_FRAME_LEN + (size_t)frame->len;
    if (out_cap < total_len) {
        return 0U;
    }

    out_buf[0] = PROTO_SOF0;
    out_buf[1] = PROTO_SOF1;
    out_buf[2] = (frame->ver == 0U) ? PROTO_VERSION_V1 : frame->ver;
    out_buf[3] = frame->seq;
    put_le16(&out_buf[4], frame->dev_id);
    out_buf[6] = frame->cmd;
    put_le16(&out_buf[7], frame->len);

    if (frame->len > 0U) {
        memcpy(&out_buf[PROTO_SOF_LEN + PROTO_HEADER_LEN], frame->payload, frame->len);
    }

    size_t crc_input_len = PROTO_HEADER_LEN + (size_t)frame->len;
    uint16_t crc = crc16_ccitt(&out_buf[PROTO_SOF_LEN], crc_input_len);
    put_le16(&out_buf[PROTO_SOF_LEN + crc_input_len], crc);

    return total_len;
}

size_t proto_encode_heartbeat(const proto_heartbeat_t *in, uint8_t *buf, size_t cap) {
    if ((in == NULL) || (buf == NULL) || (cap < PROTO_HEARTBEAT_PAYLOAD_LEN)) {
        return 0U;
    }
    put_le32(&buf[0], in->uptime_ms);
    put_le32(&buf[4], in->interval_ms);
    return PROTO_HEARTBEAT_PAYLOAD_LEN;
}

bool proto_decode_heartbeat(const uint8_t *buf, size_t len, proto_heartbeat_t *out) {
    if ((buf == NULL) || (out == NULL) || (len != PROTO_HEARTBEAT_PAYLOAD_LEN)) {
        return false;
    }
    out->uptime_ms = get_le32(&buf[0]);
    out->interval_ms = get_le32(&buf[4]);
    return true;
}

size_t proto_encode_telemetry(const proto_telemetry_t *in, uint8_t *buf, size_t cap) {
    if ((in == NULL) || (buf == NULL) || (cap < PROTO_TELEMETRY_PAYLOAD_LEN)) {
        return 0U;
    }
    put_le32(&buf[0], in->uptime_ms);
    put_le16(&buf[4], (uint16_t)in->temp_c_x100);
    put_le16(&buf[6], in->adc_mv);
    buf[8] = in->led_state;
    return PROTO_TELEMETRY_PAYLOAD_LEN;
}

bool proto_decode_telemetry(const uint8_t *buf, size_t len, proto_telemetry_t *out) {
    if ((buf == NULL) || (out == NULL) || (len != PROTO_TELEMETRY_PAYLOAD_LEN)) {
        return false;
    }
    out->uptime_ms = get_le32(&buf[0]);
    out->temp_c_x100 = (int16_t)get_le16(&buf[4]);
    out->adc_mv = get_le16(&buf[6]);
    out->led_state = buf[8];
    return true;
}

size_t proto_encode_set_interval(const proto_set_interval_t *in, uint8_t *buf, size_t cap) {
    if ((in == NULL) || (buf == NULL) || (cap < PROTO_SET_INTERVAL_PAYLOAD_LEN)) {
        return 0U;
    }
    put_le32(&buf[0], in->interval_ms);
    return PROTO_SET_INTERVAL_PAYLOAD_LEN;
}

bool proto_decode_set_interval(const uint8_t *buf, size_t len, proto_set_interval_t *out) {
    if ((buf == NULL) || (out == NULL) || (len != PROTO_SET_INTERVAL_PAYLOAD_LEN)) {
        return false;
    }
    out->interval_ms = get_le32(&buf[0]);
    return true;
}

size_t proto_encode_ctrl_gpio(const proto_ctrl_gpio_t *in, uint8_t *buf, size_t cap) {
    if ((in == NULL) || (buf == NULL) || (cap < PROTO_CTRL_GPIO_PAYLOAD_LEN)) {
        return 0U;
    }
    buf[0] = in->target;
    buf[1] = in->action;
    return PROTO_CTRL_GPIO_PAYLOAD_LEN;
}

bool proto_decode_ctrl_gpio(const uint8_t *buf, size_t len, proto_ctrl_gpio_t *out) {
    if ((buf == NULL) || (out == NULL) || (len != PROTO_CTRL_GPIO_PAYLOAD_LEN)) {
        return false;
    }
    out->target = buf[0];
    out->action = buf[1];
    return true;
}

size_t proto_encode_ack(const proto_ack_t *in, uint8_t *buf, size_t cap) {
    if ((in == NULL) || (buf == NULL) || (cap < PROTO_ACK_PAYLOAD_LEN)) {
        return 0U;
    }
    buf[0] = in->orig_seq;
    buf[1] = in->orig_cmd;
    buf[2] = in->status;
    return PROTO_ACK_PAYLOAD_LEN;
}

bool proto_decode_ack(const uint8_t *buf, size_t len, proto_ack_t *out) {
    if ((buf == NULL) || (out == NULL) || (len != PROTO_ACK_PAYLOAD_LEN)) {
        return false;
    }
    out->orig_seq = buf[0];
    out->orig_cmd = buf[1];
    out->status = buf[2];
    return true;
}

void proto_parser_init(proto_parser_t *parser) {
    if (parser == NULL) {
        return;
    }
    memset(parser, 0, sizeof(*parser));
    parser->state = PROTO_STATE_WAIT_SOF0;
}

void proto_parser_reset_state(proto_parser_t *parser) {
    if (parser == NULL) {
        return;
    }
    parser->state = PROTO_STATE_WAIT_SOF0;
    parser->idx = 0U;
}

bool proto_parser_feed_byte(proto_parser_t *parser, uint8_t byte, proto_frame_t *out_frame) {
    if (parser == NULL) {
        return false;
    }

    switch (parser->state) {
        case PROTO_STATE_WAIT_SOF0:
            if (byte == PROTO_SOF0) {
                parser->state = PROTO_STATE_WAIT_SOF1;
            }
            return false;

        case PROTO_STATE_WAIT_SOF1:
            if (byte == PROTO_SOF1) {
                parser->idx = 0U;
                parser->state = PROTO_STATE_READ_HEADER;
            } else if (byte != PROTO_SOF0) {
                parser->state = PROTO_STATE_WAIT_SOF0;
            }
            /* If byte == PROTO_SOF0, stay in WAIT_SOF1 for 0xAA 0xAA 0x55 recovery. */
            return false;

        case PROTO_STATE_READ_HEADER:
            if ((parser->idx == 0U) && (byte != PROTO_VERSION_V1)) {
                parser->stats.ver_errors++;
                parser->state = (byte == PROTO_SOF0) ? PROTO_STATE_WAIT_SOF1 : PROTO_STATE_WAIT_SOF0;
                return false;
            }

            parser->hdr_buf[parser->idx++] = byte;
            if (parser->idx < PROTO_HEADER_LEN) {
                return false;
            }

            {
                uint8_t ver = parser->hdr_buf[0];
                uint8_t seq = parser->hdr_buf[1];
                uint16_t dev_id = get_le16(&parser->hdr_buf[2]);
                uint8_t cmd = parser->hdr_buf[4];
                uint16_t payload_len = get_le16(&parser->hdr_buf[5]);

                if (payload_len > PROTO_MAX_PAYLOAD) {
                    parser->stats.len_errors++;
                    proto_parser_reset_state(parser);
                    return false;
                }

                parser->frame.ver = ver;
                parser->frame.seq = seq;
                parser->frame.dev_id = dev_id;
                parser->frame.cmd = cmd;
                parser->frame.len = payload_len;
                parser->idx = 0U;
                parser->state = (payload_len > 0U) ? PROTO_STATE_READ_PAYLOAD : PROTO_STATE_READ_CRC;
            }
            return false;

        case PROTO_STATE_READ_PAYLOAD:
            parser->frame.payload[parser->idx++] = byte;
            if (parser->idx >= (size_t)parser->frame.len) {
                parser->idx = 0U;
                parser->state = PROTO_STATE_READ_CRC;
            }
            return false;

        case PROTO_STATE_READ_CRC:
            parser->crc_buf[parser->idx++] = byte;
            if (parser->idx < PROTO_CRC_LEN) {
                return false;
            }

            {
                uint16_t calc_crc = crc16_ccitt_update(CRC16_CCITT_INIT,
                                                       parser->hdr_buf,
                                                       PROTO_HEADER_LEN);
                if (parser->frame.len > 0U) {
                    calc_crc = crc16_ccitt_update(calc_crc,
                                                  parser->frame.payload,
                                                  parser->frame.len);
                }
                uint16_t rx_crc = get_le16(parser->crc_buf);
                proto_parser_reset_state(parser);

                if (calc_crc != rx_crc) {
                    parser->stats.crc_errors++;
                    return false;
                }

                parser->stats.rx_frames++;
                if (out_frame != NULL) {
                    *out_frame = parser->frame;
                }
                return true;
            }

        default:
            proto_parser_reset_state(parser);
            return false;
    }
}

size_t proto_parser_feed(proto_parser_t *parser,
                         const uint8_t *data,
                         size_t len,
                         proto_frame_cb_t cb,
                         void *user_ctx) {
    if ((parser == NULL) || (data == NULL) || (len == 0U)) {
        return 0U;
    }

    size_t count = 0U;
    for (size_t i = 0U; i < len; ++i) {
        if (proto_parser_feed_byte(parser, data[i], NULL)) {
            count++;
            if (cb != NULL) {
                cb(&parser->frame, user_ctx);
            }
        }
    }
    return count;
}
