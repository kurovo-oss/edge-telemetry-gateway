#ifndef EDGELINK_RING_BUFFER_H
#define EDGELINK_RING_BUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Static lock-free SPSC (single-producer, single-consumer) byte ring buffer.
 *
 * Design notes:
 * - Zero dynamic memory allocation (caller provides backing storage).
 * - Reserves 1 slot to distinguish full from empty, so usable capacity is
 *   (capacity - 1) bytes and minimum valid capacity is 2.
 * - Safe for MCU ISR producer + main-loop consumer without disabling interrupts,
 *   because producer only updates `head` and consumer only updates `tail`.
 */
typedef struct {
    uint8_t *buf;
    size_t capacity;
    volatile size_t head;
    volatile size_t tail;
} ring_buffer_t;

bool rb_init(ring_buffer_t *rb, uint8_t *storage, size_t capacity);
void rb_reset(ring_buffer_t *rb);

size_t rb_capacity(const ring_buffer_t *rb);
size_t rb_used(const ring_buffer_t *rb);
size_t rb_free(const ring_buffer_t *rb);
bool rb_is_empty(const ring_buffer_t *rb);
bool rb_is_full(const ring_buffer_t *rb);

bool rb_push_byte(ring_buffer_t *rb, uint8_t byte);
bool rb_pop_byte(ring_buffer_t *rb, uint8_t *out);

size_t rb_write(ring_buffer_t *rb, const uint8_t *data, size_t len);
size_t rb_read(ring_buffer_t *rb, uint8_t *out, size_t len);
size_t rb_peek(const ring_buffer_t *rb, uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_RING_BUFFER_H */
