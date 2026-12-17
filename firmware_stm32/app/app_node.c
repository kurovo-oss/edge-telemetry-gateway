#include "app_node.h"

#include <string.h>

static void send_frame(app_node_t *node, uint8_t cmd, const uint8_t *payload, uint16_t len) {
    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    tx.seq = ++node->tx_seq;
    tx.dev_id = node->dev_id;
    tx.cmd = cmd;
    tx.len = len;
    if ((len > 0U) && (payload != NULL)) {
        memcpy(tx.payload, payload, len);
    }

    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(&tx, wire, sizeof(wire));
    if (n > 0U) {
        (void)node->ops->uart_write(wire, n);
    }
}

static void send_ack(app_node_t *node, uint8_t orig_seq, uint8_t orig_cmd, uint8_t status) {
    proto_ack_t ack = {
        .orig_seq = orig_seq,
        .orig_cmd = orig_cmd,
        .status = status
    };
    uint8_t payload[PROTO_ACK_PAYLOAD_LEN];
    size_t len = proto_encode_ack(&ack, payload, sizeof(payload));
    send_frame(node, PROTO_CMD_ACK, payload, (uint16_t)len);
}

static void send_heartbeat(app_node_t *node, uint32_t now_ms) {
    proto_heartbeat_t hb = {
        .uptime_ms = now_ms,
        .interval_ms = node->sample_interval_ms
    };
    uint8_t payload[PROTO_HEARTBEAT_PAYLOAD_LEN];
    size_t len = proto_encode_heartbeat(&hb, payload, sizeof(payload));
    send_frame(node, PROTO_CMD_HEARTBEAT, payload, (uint16_t)len);
}

static void send_telemetry(app_node_t *node, uint32_t now_ms) {
    int16_t temp_c_x100 = 0;
    uint16_t adc_mv = 0U;
    node->ops->read_sensor(&temp_c_x100, &adc_mv);

    proto_telemetry_t tel = {
        .uptime_ms = now_ms,
        .temp_c_x100 = temp_c_x100,
        .adc_mv = adc_mv,
        .led_state = node->ops->gpio_get_mask()
    };
    uint8_t payload[PROTO_TELEMETRY_PAYLOAD_LEN];
    size_t len = proto_encode_telemetry(&tel, payload, sizeof(payload));
    send_frame(node, PROTO_CMD_TELEMETRY, payload, (uint16_t)len);
}

static void on_rx_frame(const proto_frame_t *frame, void *user_ctx) {
    app_node_t *node = (app_node_t *)user_ctx;

    /* Ignore frames addressed to a different device ID (0x0000 = broadcast allowed) */
    if ((frame->dev_id != 0U) && (frame->dev_id != node->dev_id)) {
        return;
    }

    switch (frame->cmd) {
        case PROTO_CMD_SET_INTERVAL: {
            proto_set_interval_t si;
            if (proto_decode_set_interval(frame->payload, frame->len, &si) &&
                (si.interval_ms >= PROTO_INTERVAL_MIN_MS) &&
                (si.interval_ms <= PROTO_INTERVAL_MAX_MS)) {
                node->sample_interval_ms = si.interval_ms;
                send_ack(node, frame->seq, frame->cmd, PROTO_STATUS_OK);
            } else {
                send_ack(node, frame->seq, frame->cmd, PROTO_STATUS_ERR_PARAM);
            }
            break;
        }

        case PROTO_CMD_CTRL_GPIO: {
            proto_ctrl_gpio_t gp;
            if (proto_decode_ctrl_gpio(frame->payload, frame->len, &gp) &&
                (gp.target <= PROTO_GPIO_BEEP) &&
                (gp.action <= PROTO_GPIO_TOGGLE)) {
                node->ops->gpio_set(gp.target, gp.action);
                send_ack(node, frame->seq, frame->cmd, PROTO_STATUS_OK);
            } else {
                send_ack(node, frame->seq, frame->cmd, PROTO_STATUS_ERR_PARAM);
            }
            break;
        }

        default:
            send_ack(node, frame->seq, frame->cmd, PROTO_STATUS_ERR_UNSUP_CMD);
            break;
    }
}

static void poll_key0_debounce(app_node_t *node, uint32_t now_ms) {
    if (node->ops->key0_is_pressed == NULL) {
        return;
    }

    bool raw = node->ops->key0_is_pressed();
    if (raw != node->key_last_raw) {
        node->key_last_raw = raw;
        node->key_change_ms = now_ms;
        return;
    }

    if ((raw != node->key_stable) && ((uint32_t)(now_ms - node->key_change_ms) >= APP_KEY_DEBOUNCE_MS)) {
        node->key_stable = raw;
        if (node->key_stable) {
            /* Rising press edge: silence buzzer alarm and report telemetry immediately */
            node->ops->gpio_set(PROTO_GPIO_BEEP, PROTO_GPIO_OFF);
            send_telemetry(node, now_ms);
            node->last_tel_ms = now_ms;
        }
    }
}

bool app_node_init(app_node_t *node, uint16_t dev_id, const bsp_ops_t *ops) {
    if ((node == NULL) || (dev_id == 0U) || (ops == NULL)) {
        return false;
    }
    if ((ops->get_tick_ms == NULL) ||
        (ops->uart_write == NULL) ||
        (ops->uart_read == NULL) ||
        (ops->gpio_set == NULL) ||
        (ops->gpio_get_mask == NULL) ||
        (ops->read_sensor == NULL)) {
        return false;
    }

    memset(node, 0, sizeof(*node));
    node->dev_id = dev_id;
    node->ops = ops;
    node->sample_interval_ms = APP_DEFAULT_INTERVAL_MS;
    node->first_run = true;
    proto_parser_init(&node->parser);
    return true;
}

void app_node_poll(app_node_t *node) {
    if ((node == NULL) || (node->ops == NULL)) {
        return;
    }

    uint32_t now_ms = node->ops->get_tick_ms();

    /* 1. Drain UART RX ring buffer and run FSM protocol parser */
    uint8_t rx_chunk[64];
    size_t got = node->ops->uart_read(rx_chunk, sizeof(rx_chunk));
    if (got > 0U) {
        (void)proto_parser_feed(&node->parser, rx_chunk, got, on_rx_frame, node);
    }

    /* 2. Local KEY0 non-blocking 20ms debounce */
    poll_key0_debounce(node, now_ms);

    /* 3. Boot immediate report + unsigned wrap-around safe periodic timers */
    if (node->first_run) {
        node->first_run = false;
        send_heartbeat(node, now_ms);
        send_telemetry(node, now_ms);
        node->last_hb_ms = now_ms;
        node->last_tel_ms = now_ms;
        return;
    }

    if ((uint32_t)(now_ms - node->last_hb_ms) >= APP_HEARTBEAT_PERIOD_MS) {
        node->last_hb_ms = now_ms;
        node->ops->gpio_set(PROTO_GPIO_LED1, PROTO_GPIO_TOGGLE);
        send_heartbeat(node, now_ms);
    }

    if ((uint32_t)(now_ms - node->last_tel_ms) >= node->sample_interval_ms) {
        node->last_tel_ms = now_ms;
        send_telemetry(node, now_ms);
    }
}
