#ifndef EDGELINK_APP_NODE_H
#define EDGELINK_APP_NODE_H

#include <stdbool.h>
#include <stdint.h>

#include "bsp_board.h"
#include "proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define APP_DEFAULT_INTERVAL_MS   2000U
#define APP_HEARTBEAT_PERIOD_MS   3000U
#define APP_KEY_DEBOUNCE_MS       20U

typedef struct {
    uint16_t dev_id;
    const bsp_ops_t *ops;
    proto_parser_t parser;

    uint8_t tx_seq;
    uint32_t sample_interval_ms;
    uint32_t last_hb_ms;
    uint32_t last_tel_ms;
    bool first_run;

    /* KEY0 non-blocking software debounce state */
    bool key_last_raw;
    bool key_stable;
    uint32_t key_change_ms;
} app_node_t;

bool app_node_init(app_node_t *node, uint16_t dev_id, const bsp_ops_t *ops);

/**
 * Non-blocking polling step. Call continuously in bare-metal `while (1)` loop
 * (or from a FreeRTOS task in V2).
 */
void app_node_poll(app_node_t *node);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_APP_NODE_H */
