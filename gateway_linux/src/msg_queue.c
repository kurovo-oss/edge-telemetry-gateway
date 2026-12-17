#define _POSIX_C_SOURCE 200809L

#include "msg_queue.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool msg_queue_init(msg_queue_t *q, size_t capacity) {
    if ((q == NULL) || (capacity == 0U)) {
        return false;
    }

    memset(q, 0, sizeof(*q));
    q->items = (gateway_msg_t *)calloc(capacity, sizeof(gateway_msg_t));
    if (q->items == NULL) {
        return false;
    }

    if (pthread_mutex_init(&q->lock, NULL) != 0) {
        free(q->items);
        q->items = NULL;
        return false;
    }
    if (pthread_cond_init(&q->not_empty, NULL) != 0) {
        pthread_mutex_destroy(&q->lock);
        free(q->items);
        q->items = NULL;
        return false;
    }
    if (pthread_cond_init(&q->not_full, NULL) != 0) {
        pthread_cond_destroy(&q->not_empty);
        pthread_mutex_destroy(&q->lock);
        free(q->items);
        q->items = NULL;
        return false;
    }

    q->capacity = capacity;
    return true;
}

void msg_queue_destroy(msg_queue_t *q) {
    if (q == NULL) {
        return;
    }
    if (q->items != NULL) {
        pthread_cond_destroy(&q->not_full);
        pthread_cond_destroy(&q->not_empty);
        pthread_mutex_destroy(&q->lock);
        free(q->items);
        q->items = NULL;
    }
    q->capacity = 0U;
    q->count = 0U;
}

void msg_queue_close(msg_queue_t *q) {
    if ((q == NULL) || (q->items == NULL)) {
        return;
    }
    pthread_mutex_lock(&q->lock);
    q->closed = true;
    pthread_cond_broadcast(&q->not_empty);
    pthread_cond_broadcast(&q->not_full);
    pthread_mutex_unlock(&q->lock);
}

bool msg_queue_try_push(msg_queue_t *q, const gateway_msg_t *msg) {
    if ((q == NULL) || (q->items == NULL) || (msg == NULL)) {
        return false;
    }

    pthread_mutex_lock(&q->lock);
    if (q->closed || (q->count >= q->capacity)) {
        q->dropped++;
        pthread_mutex_unlock(&q->lock);
        return false;
    }

    q->items[q->head] = *msg;
    q->head = (q->head + 1U) % q->capacity;
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
    return true;
}

bool msg_queue_push(msg_queue_t *q, const gateway_msg_t *msg) {
    if ((q == NULL) || (q->items == NULL) || (msg == NULL)) {
        return false;
    }

    pthread_mutex_lock(&q->lock);
    while (!q->closed && (q->count >= q->capacity)) {
        pthread_cond_wait(&q->not_full, &q->lock);
    }
    if (q->closed) {
        pthread_mutex_unlock(&q->lock);
        return false;
    }

    q->items[q->head] = *msg;
    q->head = (q->head + 1U) % q->capacity;
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
    return true;
}

bool msg_queue_pop(msg_queue_t *q, gateway_msg_t *out) {
    if ((q == NULL) || (q->items == NULL) || (out == NULL)) {
        return false;
    }

    pthread_mutex_lock(&q->lock);
    while (!q->closed && (q->count == 0U)) {
        pthread_cond_wait(&q->not_empty, &q->lock);
    }
    if (q->count == 0U) {
        pthread_mutex_unlock(&q->lock);
        return false;
    }

    *out = q->items[q->tail];
    q->tail = (q->tail + 1U) % q->capacity;
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return true;
}

msg_pop_status_t msg_queue_pop_timeout(msg_queue_t *q, gateway_msg_t *out, uint32_t timeout_ms) {
    if ((q == NULL) || (q->items == NULL) || (out == NULL)) {
        return MSG_POP_CLOSED;
    }

    struct timespec deadline;
    (void)clock_gettime(CLOCK_REALTIME, &deadline);
    uint64_t nsec_total = (uint64_t)deadline.tv_nsec + ((uint64_t)(timeout_ms % 1000U) * 1000000ULL);
    deadline.tv_sec += (time_t)(timeout_ms / 1000U) + (time_t)(nsec_total / 1000000000ULL);
    deadline.tv_nsec = (long)(nsec_total % 1000000000ULL);

    pthread_mutex_lock(&q->lock);
    while (!q->closed && (q->count == 0U)) {
        int rc = pthread_cond_timedwait(&q->not_empty, &q->lock, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }

    if (q->count == 0U) {
        bool is_closed = q->closed;
        pthread_mutex_unlock(&q->lock);
        return is_closed ? MSG_POP_CLOSED : MSG_POP_TIMEOUT;
    }

    *out = q->items[q->tail];
    q->tail = (q->tail + 1U) % q->capacity;
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return MSG_POP_OK;
}

uint64_t msg_queue_dropped(msg_queue_t *q) {
    if ((q == NULL) || (q->items == NULL)) {
        return 0U;
    }
    pthread_mutex_lock(&q->lock);
    uint64_t val = q->dropped;
    pthread_mutex_unlock(&q->lock);
    return val;
}
