#ifndef EDGELINK_TRANSPORT_H
#define EDGELINK_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "msg_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct transport_ctx transport_t;

typedef struct {
    uint16_t tcp_port;
    const char *serial_dev;   /* Reserved for T2.4; NULL disables serial */
    uint32_t serial_baud;
} transport_config_t;

/**
 * Create epoll-based transport manager and start background I/O thread.
 * Decoded frames and disconnect events are pushed to `queue`.
 */
transport_t *transport_start(const transport_config_t *cfg, msg_queue_t *queue);

/**
 * Stop I/O thread cleanly, close all sockets/fds, and free resources.
 */
void transport_stop(transport_t *tr);

/**
 * Thread-safe send of raw encoded bytes to the active connection associated with `dev_id`.
 */
bool transport_send_to_device(transport_t *tr,
                              uint16_t dev_id,
                              const uint8_t *data,
                              size_t len);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_TRANSPORT_H */
