#include "ring_buffer.h"

#include <string.h>

static bool rb_is_valid(const ring_buffer_t *rb) {
    return (rb != NULL) && (rb->buf != NULL) && (rb->capacity >= 2U);
}

static size_t rb_used_from_indices(size_t head, size_t tail, size_t capacity) {
    if (head >= tail) {
        return head - tail;
    }
    return capacity - tail + head;
}

bool rb_init(ring_buffer_t *rb, uint8_t *storage, size_t capacity) {
    if (rb == NULL) {
        return false;
    }
    if ((storage == NULL) || (capacity < 2U)) {
        rb->buf = NULL;
        rb->capacity = 0U;
        rb->head = 0U;
        rb->tail = 0U;
        return false;
    }

    rb->buf = storage;
    rb->capacity = capacity;
    rb->head = 0U;
    rb->tail = 0U;
    return true;
}

void rb_reset(ring_buffer_t *rb) {
    if (!rb_is_valid(rb)) {
        return;
    }
    rb->head = 0U;
    rb->tail = 0U;
}

size_t rb_capacity(const ring_buffer_t *rb) {
    if (!rb_is_valid(rb)) {
        return 0U;
    }
    return rb->capacity - 1U;
}

size_t rb_used(const ring_buffer_t *rb) {
    if (!rb_is_valid(rb)) {
        return 0U;
    }
    size_t h = rb->head;
    size_t t = rb->tail;
    return rb_used_from_indices(h, t, rb->capacity);
}

size_t rb_free(const ring_buffer_t *rb) {
    if (!rb_is_valid(rb)) {
        return 0U;
    }
    size_t h = rb->head;
    size_t t = rb->tail;
    size_t used = rb_used_from_indices(h, t, rb->capacity);
    return (rb->capacity - 1U) - used;
}

bool rb_is_empty(const ring_buffer_t *rb) {
    if (!rb_is_valid(rb)) {
        return true;
    }
    return rb->head == rb->tail;
}

bool rb_is_full(const ring_buffer_t *rb) {
    if (!rb_is_valid(rb)) {
        return true;
    }
    return rb_free(rb) == 0U;
}

bool rb_push_byte(ring_buffer_t *rb, uint8_t byte) {
    if (!rb_is_valid(rb)) {
        return false;
    }

    size_t h = rb->head;
    size_t next = (h + 1U >= rb->capacity) ? 0U : (h + 1U);
    if (next == rb->tail) {
        return false;
    }

    /* Write payload before publishing updated head for SPSC safety. */
    rb->buf[h] = byte;
    rb->head = next;
    return true;
}

bool rb_pop_byte(ring_buffer_t *rb, uint8_t *out) {
    if (!rb_is_valid(rb) || (out == NULL)) {
        return false;
    }

    size_t t = rb->tail;
    if (t == rb->head) {
        return false;
    }

    /* Read payload before publishing updated tail for SPSC safety. */
    *out = rb->buf[t];
    size_t next = (t + 1U >= rb->capacity) ? 0U : (t + 1U);
    rb->tail = next;
    return true;
}

size_t rb_write(ring_buffer_t *rb, const uint8_t *data, size_t len) {
    if (!rb_is_valid(rb) || (len == 0U) || (data == NULL)) {
        return 0U;
    }

    size_t cap = rb->capacity;
    size_t h = rb->head;
    size_t t = rb->tail;
    size_t used = rb_used_from_indices(h, t, cap);
    size_t free_space = (cap - 1U) - used;
    size_t to_write = (len < free_space) ? len : free_space;
    if (to_write == 0U) {
        return 0U;
    }

    size_t first = cap - h;
    if (first > to_write) {
        first = to_write;
    }
    memcpy(&rb->buf[h], data, first);

    size_t second = to_write - first;
    if (second > 0U) {
        memcpy(&rb->buf[0], data + first, second);
    }

    size_t new_h = (second > 0U) ? second : ((h + first == cap) ? 0U : (h + first));
    rb->head = new_h;
    return to_write;
}

size_t rb_read(ring_buffer_t *rb, uint8_t *out, size_t len) {
    if (!rb_is_valid(rb) || (len == 0U) || (out == NULL)) {
        return 0U;
    }

    size_t cap = rb->capacity;
    size_t h = rb->head;
    size_t t = rb->tail;
    size_t used = rb_used_from_indices(h, t, cap);
    size_t to_read = (len < used) ? len : used;
    if (to_read == 0U) {
        return 0U;
    }

    size_t first = cap - t;
    if (first > to_read) {
        first = to_read;
    }
    memcpy(out, &rb->buf[t], first);

    size_t second = to_read - first;
    if (second > 0U) {
        memcpy(out + first, &rb->buf[0], second);
    }

    size_t new_t = (second > 0U) ? second : ((t + first == cap) ? 0U : (t + first));
    rb->tail = new_t;
    return to_read;
}

size_t rb_peek(const ring_buffer_t *rb, uint8_t *out, size_t len) {
    if (!rb_is_valid(rb) || (len == 0U) || (out == NULL)) {
        return 0U;
    }

    size_t cap = rb->capacity;
    size_t h = rb->head;
    size_t t = rb->tail;
    size_t used = rb_used_from_indices(h, t, cap);
    size_t to_peek = (len < used) ? len : used;
    if (to_peek == 0U) {
        return 0U;
    }

    size_t first = cap - t;
    if (first > to_peek) {
        first = to_peek;
    }
    memcpy(out, &rb->buf[t], first);

    size_t second = to_peek - first;
    if (second > 0U) {
        memcpy(out + first, &rb->buf[0], second);
    }

    return to_peek;
}
