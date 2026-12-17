#ifndef EDGELINK_GATEWAY_H
#define EDGELINK_GATEWAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gateway_ctx gateway_t;

typedef struct {
    uint16_t tcp_port;
    const char *db_path;
    const char *serial_dev;
    uint32_t serial_baud;
    size_t queue_capacity;
    uint32_t heartbeat_timeout_s;  /* 0 = default 10s */
} gateway_config_t;

typedef struct {
    uint64_t total_frames;
    uint64_t heartbeat_frames;
    uint64_t telemetry_frames;
    uint64_t ack_frames;
    uint64_t dropped_msgs;
} gateway_stats_t;

typedef enum {
    GW_CMD_OK = 0,
    GW_CMD_ERR_PARAM,
    GW_CMD_ERR_OFFLINE,
    GW_CMD_ERR_TIMEOUT,
    GW_CMD_ERR_DEVICE
} gateway_cmd_result_t;

gateway_t *gateway_start(const gateway_config_t *cfg);
void gateway_stop(gateway_t *gw);

bool gateway_get_stats(gateway_t *gw, gateway_stats_t *out);
int gateway_list_devices(gateway_t *gw, storage_device_t *out, size_t max_count);
int gateway_query_history(gateway_t *gw,
                          uint16_t dev_id,
                          storage_telemetry_t *out,
                          size_t max_count);

bool gateway_send_set_interval(gateway_t *gw, uint16_t dev_id, uint32_t interval_ms);
bool gateway_send_ctrl_gpio(gateway_t *gw, uint16_t dev_id, uint8_t target, uint8_t action);

gateway_cmd_result_t gateway_set_interval_sync(gateway_t *gw,
                                               uint16_t dev_id,
                                               uint32_t interval_ms,
                                               uint32_t timeout_ms,
                                               uint8_t *device_status);

gateway_cmd_result_t gateway_ctrl_gpio_sync(gateway_t *gw,
                                            uint16_t dev_id,
                                            uint8_t target,
                                            uint8_t action,
                                            uint32_t timeout_ms,
                                            uint8_t *device_status);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_GATEWAY_H */
