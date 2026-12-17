#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ring_buffer.h"

#define ASSERT_TRUE(cond)                                                          \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

#define ASSERT_EQ_SZ(actual, expected)                                             \
    do {                                                                           \
        size_t _a = (actual);                                                      \
        size_t _e = (expected);                                                    \
        if (_a != _e) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s (%zu) != %s (%zu)\n",                  \
                    __FILE__, __LINE__, #actual, _a, #expected, _e);               \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

static void test_invalid_args(void) {
    ring_buffer_t rb;
    uint8_t storage[8];
    uint8_t b = 0U;

    ASSERT_TRUE(!rb_init(NULL, storage, sizeof(storage)));
    ASSERT_TRUE(!rb_init(&rb, NULL, sizeof(storage)));
    ASSERT_TRUE(!rb_init(&rb, storage, 0U));
    ASSERT_TRUE(!rb_init(&rb, storage, 1U));

    /* Uninitialized / failed rb must behave safely. */
    ASSERT_EQ_SZ(rb_capacity(&rb), 0U);
    ASSERT_EQ_SZ(rb_used(&rb), 0U);
    ASSERT_EQ_SZ(rb_free(&rb), 0U);
    ASSERT_TRUE(rb_is_empty(&rb));
    ASSERT_TRUE(rb_is_full(&rb));
    ASSERT_TRUE(!rb_push_byte(&rb, 0x11U));
    ASSERT_TRUE(!rb_pop_byte(&rb, &b));
    ASSERT_EQ_SZ(rb_write(&rb, storage, 4U), 0U);
    ASSERT_EQ_SZ(rb_read(&rb, storage, 4U), 0U);
    ASSERT_EQ_SZ(rb_peek(&rb, storage, 4U), 0U);

    /* Minimum valid capacity = 2 -> usable capacity = 1. */
    ASSERT_TRUE(rb_init(&rb, storage, 2U));
    ASSERT_EQ_SZ(rb_capacity(&rb), 1U);
    ASSERT_TRUE(rb_push_byte(&rb, 0x5AU));
    ASSERT_TRUE(rb_is_full(&rb));
    ASSERT_TRUE(!rb_push_byte(&rb, 0xA5U));
    ASSERT_TRUE(rb_pop_byte(&rb, &b));
    ASSERT_TRUE(b == 0x5AU);
    ASSERT_TRUE(rb_is_empty(&rb));

    /* NULL out/data pointers on valid rb. */
    ASSERT_TRUE(!rb_pop_byte(&rb, NULL));
    ASSERT_EQ_SZ(rb_write(&rb, NULL, 3U), 0U);
    ASSERT_EQ_SZ(rb_read(&rb, NULL, 3U), 0U);
    ASSERT_EQ_SZ(rb_peek(&rb, NULL, 3U), 0U);
    ASSERT_EQ_SZ(rb_write(&rb, storage, 0U), 0U);
    ASSERT_EQ_SZ(rb_read(&rb, storage, 0U), 0U);
}

static void test_byte_full_empty_and_reset(void) {
    ring_buffer_t rb;
    uint8_t storage[6]; /* usable = 5 */
    ASSERT_TRUE(rb_init(&rb, storage, sizeof(storage)));
    ASSERT_EQ_SZ(rb_capacity(&rb), 5U);
    ASSERT_EQ_SZ(rb_used(&rb), 0U);
    ASSERT_EQ_SZ(rb_free(&rb), 5U);

    for (uint8_t i = 0U; i < 5U; ++i) {
        ASSERT_TRUE(rb_push_byte(&rb, (uint8_t)(0x10U + i)));
        ASSERT_EQ_SZ(rb_used(&rb), (size_t)(i + 1U));
        ASSERT_EQ_SZ(rb_free(&rb), (size_t)(4U - i));
    }
    ASSERT_TRUE(rb_is_full(&rb));
    ASSERT_TRUE(!rb_push_byte(&rb, 0xFFU)); /* Must not overwrite existing bytes */

    for (uint8_t i = 0U; i < 5U; ++i) {
        uint8_t b = 0U;
        ASSERT_TRUE(rb_pop_byte(&rb, &b));
        ASSERT_TRUE(b == (uint8_t)(0x10U + i));
    }
    ASSERT_TRUE(rb_is_empty(&rb));
    uint8_t dummy = 0xAAU;
    ASSERT_TRUE(!rb_pop_byte(&rb, &dummy));
    ASSERT_TRUE(dummy == 0xAAU);

    /* Reset test */
    ASSERT_TRUE(rb_push_byte(&rb, 0x01U));
    ASSERT_TRUE(rb_push_byte(&rb, 0x02U));
    rb_reset(&rb);
    ASSERT_TRUE(rb_is_empty(&rb));
    ASSERT_EQ_SZ(rb_used(&rb), 0U);
    ASSERT_EQ_SZ(rb_free(&rb), 5U);
}

static void test_wrap_around_bulk_and_peek(void) {
    ring_buffer_t rb;
    uint8_t storage[10]; /* usable = 9 */
    ASSERT_TRUE(rb_init(&rb, storage, sizeof(storage)));

    const uint8_t in1[7] = {1, 2, 3, 4, 5, 6, 7};
    ASSERT_EQ_SZ(rb_write(&rb, in1, sizeof(in1)), 7U);

    /* Pop 5 bytes so tail advances to 5, head is at 7 */
    uint8_t out[16];
    ASSERT_EQ_SZ(rb_read(&rb, out, 5U), 5U);
    ASSERT_TRUE(memcmp(out, in1, 5U) == 0);
    ASSERT_EQ_SZ(rb_used(&rb), 2U);
    ASSERT_EQ_SZ(rb_free(&rb), 7U);

    /* Write 9 bytes -> only 7 fit, wraps around end of storage */
    const uint8_t in2[9] = {8, 9, 10, 11, 12, 13, 14, 15, 16};
    ASSERT_EQ_SZ(rb_write(&rb, in2, sizeof(in2)), 7U);
    ASSERT_TRUE(rb_is_full(&rb));

    /* Peek across wrap-around without consuming */
    uint8_t peek_buf[9];
    memset(peek_buf, 0, sizeof(peek_buf));
    ASSERT_EQ_SZ(rb_peek(&rb, peek_buf, sizeof(peek_buf)), 9U);
    const uint8_t expected[9] = {6, 7, 8, 9, 10, 11, 12, 13, 14};
    ASSERT_TRUE(memcmp(peek_buf, expected, sizeof(expected)) == 0);
    ASSERT_EQ_SZ(rb_used(&rb), 9U); /* Unchanged after peek */

    /* Read more than available -> returns exact used (9) */
    memset(out, 0, sizeof(out));
    ASSERT_EQ_SZ(rb_read(&rb, out, sizeof(out)), 9U);
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
    ASSERT_TRUE(rb_is_empty(&rb));
}

static void test_stress_100k_stream(void) {
    ring_buffer_t rb;
    uint8_t storage[17]; /* odd size, usable = 16 */
    ASSERT_TRUE(rb_init(&rb, storage, sizeof(storage)));

    const size_t total_bytes = 100000U;
    size_t produced = 0U;
    size_t consumed = 0U;
    uint32_t rng = 0x12345678U;

    uint8_t wbuf[23];
    uint8_t rbuf[23];

    while (consumed < total_bytes) {
        /* Simple deterministic LCG */
        rng = rng * 1664525U + 1013904223U;
        size_t wlen = (size_t)((rng >> 16) % sizeof(wbuf)) + 1U;
        if (produced < total_bytes) {
            if (wlen > total_bytes - produced) {
                wlen = total_bytes - produced;
            }
            for (size_t i = 0U; i < wlen; ++i) {
                wbuf[i] = (uint8_t)((produced + i) & 0xFFU);
            }
            size_t written = rb_write(&rb, wbuf, wlen);
            produced += written;
        }

        ASSERT_EQ_SZ(rb_used(&rb) + rb_free(&rb), rb_capacity(&rb));

        rng = rng * 1664525U + 1013904223U;
        size_t rlen = (size_t)((rng >> 16) % sizeof(rbuf)) + 1U;
        size_t got = rb_read(&rb, rbuf, rlen);
        for (size_t i = 0U; i < got; ++i) {
            uint8_t expect = (uint8_t)((consumed + i) & 0xFFU);
            ASSERT_TRUE(rbuf[i] == expect);
        }
        consumed += got;

        ASSERT_EQ_SZ(rb_used(&rb) + rb_free(&rb), rb_capacity(&rb));
    }

    ASSERT_EQ_SZ(produced, total_bytes);
    ASSERT_EQ_SZ(consumed, total_bytes);
    ASSERT_TRUE(rb_is_empty(&rb));
}

int main(void) {
    test_invalid_args();
    test_byte_full_empty_and_reset();
    test_wrap_around_bulk_and_peek();
    test_stress_100k_stream();
    printf("test_ring_buffer: ALL PASSED\n");
    return 0;
}
