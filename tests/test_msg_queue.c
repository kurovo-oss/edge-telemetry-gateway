#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "msg_queue.h"

#define ASSERT_TRUE(cond)                                                          \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

#define NUM_PRODUCERS 4
#define NUM_CONSUMERS 2
#define ITEMS_PER_PROD 2500

typedef struct {
    msg_queue_t *q;
    int prod_id;
} prod_arg_t;

typedef struct {
    msg_queue_t *q;
    uint64_t count;
    uint64_t sum;
} cons_arg_t;

static void *producer_fn(void *arg) {
    prod_arg_t *p = (prod_arg_t *)arg;
    for (int i = 0; i < ITEMS_PER_PROD; ++i) {
        gateway_msg_t msg;
        memset(&msg, 0, sizeof(msg));
        msg.type = GW_MSG_FRAME;
        msg.dev_id = (uint16_t)(p->prod_id + 1);
        msg.rx_ts = (int64_t)(p->prod_id * ITEMS_PER_PROD + i + 1);
        ASSERT_TRUE(msg_queue_push(p->q, &msg));
    }
    return NULL;
}

static void *consumer_fn(void *arg) {
    cons_arg_t *c = (cons_arg_t *)arg;
    gateway_msg_t msg;
    while (msg_queue_pop(c->q, &msg)) {
        c->count++;
        c->sum += (uint64_t)msg.rx_ts;
    }
    return NULL;
}

static void test_try_push_full_and_close(void) {
    msg_queue_t q;
    ASSERT_TRUE(!msg_queue_init(&q, 0U));
    ASSERT_TRUE(msg_queue_init(&q, 2U));

    gateway_msg_t m;
    memset(&m, 0, sizeof(m));
    m.rx_ts = 10;
    ASSERT_TRUE(msg_queue_try_push(&q, &m));
    m.rx_ts = 20;
    ASSERT_TRUE(msg_queue_try_push(&q, &m));
    m.rx_ts = 30;
    ASSERT_TRUE(!msg_queue_try_push(&q, &m)); /* full -> dropped */
    ASSERT_TRUE(msg_queue_dropped(&q) == 1U);

    /* Close while items remain: pop must drain remaining 2 items before returning false */
    msg_queue_close(&q);
    ASSERT_TRUE(!msg_queue_push(&q, &m));

    gateway_msg_t out;
    ASSERT_TRUE(msg_queue_pop(&q, &out));
    ASSERT_TRUE(out.rx_ts == 10);
    ASSERT_TRUE(msg_queue_pop(&q, &out));
    ASSERT_TRUE(out.rx_ts == 20);
    ASSERT_TRUE(!msg_queue_pop(&q, &out));

    msg_queue_destroy(&q);
}

static void test_concurrent_mpmc(void) {
    msg_queue_t q;
    ASSERT_TRUE(msg_queue_init(&q, 16U)); /* small queue to force heavy contention */

    pthread_t prods[NUM_PRODUCERS];
    pthread_t conss[NUM_CONSUMERS];
    prod_arg_t pargs[NUM_PRODUCERS];
    cons_arg_t cargs[NUM_CONSUMERS];

    for (int i = 0; i < NUM_CONSUMERS; ++i) {
        cargs[i].q = &q;
        cargs[i].count = 0U;
        cargs[i].sum = 0U;
        ASSERT_TRUE(pthread_create(&conss[i], NULL, consumer_fn, &cargs[i]) == 0);
    }

    for (int i = 0; i < NUM_PRODUCERS; ++i) {
        pargs[i].q = &q;
        pargs[i].prod_id = i;
        ASSERT_TRUE(pthread_create(&prods[i], NULL, producer_fn, &pargs[i]) == 0);
    }

    for (int i = 0; i < NUM_PRODUCERS; ++i) {
        ASSERT_TRUE(pthread_join(prods[i], NULL) == 0);
    }

    msg_queue_close(&q);

    uint64_t total_count = 0U;
    uint64_t total_sum = 0U;
    for (int i = 0; i < NUM_CONSUMERS; ++i) {
        ASSERT_TRUE(pthread_join(conss[i], NULL) == 0);
        total_count += cargs[i].count;
        total_sum += cargs[i].sum;
    }

    uint64_t expected_count = (uint64_t)NUM_PRODUCERS * (uint64_t)ITEMS_PER_PROD;
    uint64_t expected_sum = expected_count * (expected_count + 1U) / 2U;
    ASSERT_TRUE(total_count == expected_count);
    ASSERT_TRUE(total_sum == expected_sum);

    msg_queue_destroy(&q);
}

int main(void) {
    test_try_push_full_and_close();
    test_concurrent_mpmc();
    printf("test_msg_queue: ALL PASSED\n");
    return 0;
}
