#ifndef EDGELINK_MSG_QUEUE_H
#define EDGELINK_MSG_QUEUE_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GW_MSG_FRAME = 0,
    GW_MSG_DISCONNECT
} gateway_msg_type_t;

typedef struct {
    gateway_msg_type_t type;
    int conn_fd;
    char transport[16];
    uint16_t dev_id;
    int64_t rx_ts;
    uint32_t parser_crc_errors;
    proto_frame_t frame;
} gateway_msg_t;

typedef struct {
    gateway_msg_t *items;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
    uint64_t dropped;
    bool closed;
    pthread_mutex_t lock;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
} msg_queue_t;

bool msg_queue_init(msg_queue_t *q, size_t capacity);
void msg_queue_destroy(msg_queue_t *q);

/**
 * Mark queue closed and wake all blocked producers/consumers.
 */
void msg_queue_close(msg_queue_t *q);

/**
 * Non-blocking push (for epoll I/O thread). Returns false and increments dropped
 * if full or closed.
 */
bool msg_queue_try_push(msg_queue_t *q, const gateway_msg_t *msg);

/**
 * Blocking push. Returns false if queue is closed.
 */
bool msg_queue_push(msg_queue_t *q, const gateway_msg_t *msg);

typedef enum {
    MSG_POP_OK = 0,
    MSG_POP_TIMEOUT,
    MSG_POP_CLOSED
} msg_pop_status_t;

/**
 * Blocking pop. Drains remaining items even after close; returns false only
 * when closed and empty.
 */
bool msg_queue_pop(msg_queue_t *q, gateway_msg_t *out);

/**
 * Blocking pop with timeout (milliseconds). Drains remaining items even after close.
 */
msg_pop_status_t msg_queue_pop_timeout(msg_queue_t *q, gateway_msg_t *out, uint32_t timeout_ms);

uint64_t msg_queue_dropped(msg_queue_t *q);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_MSG_QUEUE_H */
