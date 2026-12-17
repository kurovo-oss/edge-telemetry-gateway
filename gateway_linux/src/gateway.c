#define _POSIX_C_SOURCE 200809L

#include "gateway.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "msg_queue.h"
#include "proto.h"
#include "transport.h"

#define GATEWAY_MAX_CACHED_DEVS     128U
#define GATEWAY_DEFAULT_QUEUE       256U
#define GATEWAY_DEFAULT_HB_TIMEOUT  10U

typedef struct {
    bool in_use;
    storage_device_t info;
} dev_cache_entry_t;

struct gateway_ctx {
    storage_t *storage;
    msg_queue_t queue;
    transport_t *transport;
    pthread_t worker_tid;
    uint32_t heartbeat_timeout_s;

    pthread_mutex_t state_lock;
    gateway_stats_t stats;
    uint8_t tx_seq;
    dev_cache_entry_t cache[GATEWAY_MAX_CACHED_DEVS];

    pthread_mutex_t ack_lock;
    pthread_cond_t ack_cond;
    bool ack_waiting;
    uint16_t ack_wait_dev_id;
    uint8_t ack_wait_seq;
    bool ack_received;
    uint8_t ack_status;
};

static dev_cache_entry_t *find_or_create_dev_locked(gateway_t *gw, uint16_t dev_id) {
    dev_cache_entry_t *empty = NULL;
    for (size_t i = 0U; i < GATEWAY_MAX_CACHED_DEVS; ++i) {
        if (gw->cache[i].in_use && (gw->cache[i].info.dev_id == dev_id)) {
            return &gw->cache[i];
        }
        if (!gw->cache[i].in_use && (empty == NULL)) {
            empty = &gw->cache[i];
        }
    }
    if (empty != NULL) {
        memset(empty, 0, sizeof(*empty));
        empty->in_use = true;
        empty->info.dev_id = dev_id;
        empty->info.sample_interval_ms = 2000U;
    }
    return empty;
}

static void handle_frame_msg(gateway_t *gw, const gateway_msg_t *msg) {
    const proto_frame_t *f = &msg->frame;

    pthread_mutex_lock(&gw->state_lock);
    gw->stats.total_frames++;
    dev_cache_entry_t *entry = find_or_create_dev_locked(gw, f->dev_id);
    storage_device_t dev_snapshot;
    bool have_dev = false;

    if (entry != NULL) {
        snprintf(entry->info.transport, sizeof(entry->info.transport), "%s", msg->transport);
        entry->info.online = true;
        entry->info.last_seen_ts = msg->rx_ts;
        entry->info.rx_frames++;
        entry->info.crc_errors = msg->parser_crc_errors;
        dev_snapshot = entry->info;
        have_dev = true;
    }

    switch (f->cmd) {
        case PROTO_CMD_HEARTBEAT: {
            proto_heartbeat_t hb;
            if (proto_decode_heartbeat(f->payload, f->len, &hb)) {
                gw->stats.heartbeat_frames++;
                if (entry != NULL) {
                    entry->info.sample_interval_ms = hb.interval_ms;
                    dev_snapshot = entry->info;
                }
            }
            pthread_mutex_unlock(&gw->state_lock);

            if (have_dev) {
                (void)storage_upsert_device(gw->storage, &dev_snapshot);
            }
            break;
        }

        case PROTO_CMD_TELEMETRY: {
            proto_telemetry_t tel;
            bool ok = proto_decode_telemetry(f->payload, f->len, &tel);
            if (ok) {
                gw->stats.telemetry_frames++;
            }
            pthread_mutex_unlock(&gw->state_lock);

            if (have_dev) {
                (void)storage_upsert_device(gw->storage, &dev_snapshot);
            }
            if (ok) {
                storage_telemetry_t rec = {
                    .id = 0,
                    .dev_id = f->dev_id,
                    .ts = msg->rx_ts,
                    .uptime_ms = tel.uptime_ms,
                    .temp_c_x100 = tel.temp_c_x100,
                    .adc_mv = tel.adc_mv,
                    .led_state = tel.led_state
                };
                (void)storage_insert_telemetry(gw->storage, &rec);
            }
            break;
        }

        case PROTO_CMD_ACK: {
            proto_ack_t ack;
            bool ok = proto_decode_ack(f->payload, f->len, &ack);
            if (ok) {
                gw->stats.ack_frames++;
            }
            pthread_mutex_unlock(&gw->state_lock);

            if (have_dev) {
                (void)storage_upsert_device(gw->storage, &dev_snapshot);
            }
            if (ok) {
                pthread_mutex_lock(&gw->ack_lock);
                if (gw->ack_waiting &&
                    (f->dev_id == gw->ack_wait_dev_id) &&
                    (ack.orig_seq == gw->ack_wait_seq)) {
                    gw->ack_received = true;
                    gw->ack_status = ack.status;
                    pthread_cond_signal(&gw->ack_cond);
                }
                pthread_mutex_unlock(&gw->ack_lock);
            }
            break;
        }

        default:
            pthread_mutex_unlock(&gw->state_lock);
            break;
    }
}

static void handle_disconnect_msg(gateway_t *gw, const gateway_msg_t *msg) {
    pthread_mutex_lock(&gw->state_lock);
    dev_cache_entry_t *entry = find_or_create_dev_locked(gw, msg->dev_id);
    if (entry != NULL) {
        entry->info.online = false;
    }
    pthread_mutex_unlock(&gw->state_lock);

    (void)storage_set_device_online(gw->storage, msg->dev_id, false);
    printf("[gateway] device %u disconnected (%s)\n",
           (unsigned int)msg->dev_id, msg->transport);
    fflush(stdout);
}

static void check_heartbeat_timeouts(gateway_t *gw) {
    int64_t now = (int64_t)time(NULL);
    uint16_t timed_out_ids[GATEWAY_MAX_CACHED_DEVS];
    size_t timed_out_cnt = 0U;

    pthread_mutex_lock(&gw->state_lock);
    for (size_t i = 0U; i < GATEWAY_MAX_CACHED_DEVS; ++i) {
        if (gw->cache[i].in_use && gw->cache[i].info.online) {
            int64_t elapsed = now - gw->cache[i].info.last_seen_ts;
            if (elapsed >= (int64_t)gw->heartbeat_timeout_s) {
                gw->cache[i].info.online = false;
                timed_out_ids[timed_out_cnt++] = gw->cache[i].info.dev_id;
            }
        }
    }
    pthread_mutex_unlock(&gw->state_lock);

    for (size_t i = 0U; i < timed_out_cnt; ++i) {
        (void)storage_set_device_online(gw->storage, timed_out_ids[i], false);
        printf("[gateway] device %u heartbeat timeout (>=%us), marked OFFLINE\n",
               (unsigned int)timed_out_ids[i], (unsigned int)gw->heartbeat_timeout_s);
        fflush(stdout);
    }
}

static void *worker_thread_entry(void *arg) {
    gateway_t *gw = (gateway_t *)arg;
    gateway_msg_t msg;
    int64_t last_scan_ts = (int64_t)time(NULL);

    for (;;) {
        msg_pop_status_t st = msg_queue_pop_timeout(&gw->queue, &msg, 1000U);
        if (st == MSG_POP_OK) {
            if (msg.type == GW_MSG_FRAME) {
                handle_frame_msg(gw, &msg);
            } else if (msg.type == GW_MSG_DISCONNECT) {
                handle_disconnect_msg(gw, &msg);
            }
        } else if (st == MSG_POP_CLOSED) {
            break;
        }

        int64_t now = (int64_t)time(NULL);
        if (now > last_scan_ts) {
            last_scan_ts = now;
            check_heartbeat_timeouts(gw);
        }
    }
    return NULL;
}

gateway_t *gateway_start(const gateway_config_t *cfg) {
    if ((cfg == NULL) || (cfg->db_path == NULL)) {
        return NULL;
    }

    (void)signal(SIGPIPE, SIG_IGN);

    gateway_t *gw = (gateway_t *)calloc(1U, sizeof(*gw));
    if (gw == NULL) {
        return NULL;
    }
    gw->heartbeat_timeout_s = (cfg->heartbeat_timeout_s > 0U)
                                  ? cfg->heartbeat_timeout_s
                                  : GATEWAY_DEFAULT_HB_TIMEOUT;

    if (pthread_mutex_init(&gw->state_lock, NULL) != 0) {
        free(gw);
        return NULL;
    }
    if (pthread_mutex_init(&gw->ack_lock, NULL) != 0) {
        pthread_mutex_destroy(&gw->state_lock);
        free(gw);
        return NULL;
    }
    if (pthread_cond_init(&gw->ack_cond, NULL) != 0) {
        pthread_mutex_destroy(&gw->ack_lock);
        pthread_mutex_destroy(&gw->state_lock);
        free(gw);
        return NULL;
    }

    gw->storage = storage_open(cfg->db_path);
    if (gw->storage == NULL) {
        goto fail_storage;
    }

    size_t qcap = (cfg->queue_capacity > 0U) ? cfg->queue_capacity : GATEWAY_DEFAULT_QUEUE;
    if (!msg_queue_init(&gw->queue, qcap)) {
        goto fail_queue;
    }

    if (pthread_create(&gw->worker_tid, NULL, worker_thread_entry, gw) != 0) {
        goto fail_worker;
    }

    transport_config_t tcfg = {
        .tcp_port = cfg->tcp_port,
        .serial_dev = cfg->serial_dev,
        .serial_baud = cfg->serial_baud
    };
    gw->transport = transport_start(&tcfg, &gw->queue);
    if (gw->transport == NULL) {
        goto fail_transport;
    }

    return gw;

fail_transport:
    msg_queue_close(&gw->queue);
    (void)pthread_join(gw->worker_tid, NULL);
fail_worker:
    msg_queue_destroy(&gw->queue);
fail_queue:
    storage_close(gw->storage);
fail_storage:
    pthread_cond_destroy(&gw->ack_cond);
    pthread_mutex_destroy(&gw->ack_lock);
    pthread_mutex_destroy(&gw->state_lock);
    free(gw);
    return NULL;
}

void gateway_stop(gateway_t *gw) {
    if (gw == NULL) {
        return;
    }

    transport_stop(gw->transport);
    gw->transport = NULL;

    msg_queue_close(&gw->queue);
    (void)pthread_join(gw->worker_tid, NULL);
    msg_queue_destroy(&gw->queue);

    storage_close(gw->storage);
    gw->storage = NULL;

    pthread_cond_destroy(&gw->ack_cond);
    pthread_mutex_destroy(&gw->ack_lock);
    pthread_mutex_destroy(&gw->state_lock);
    free(gw);
}

bool gateway_get_stats(gateway_t *gw, gateway_stats_t *out) {
    if ((gw == NULL) || (out == NULL)) {
        return false;
    }
    pthread_mutex_lock(&gw->state_lock);
    *out = gw->stats;
    pthread_mutex_unlock(&gw->state_lock);
    out->dropped_msgs = msg_queue_dropped(&gw->queue);
    return true;
}

int gateway_list_devices(gateway_t *gw, storage_device_t *out, size_t max_count) {
    if (gw == NULL) {
        return -1;
    }
    return storage_list_devices(gw->storage, out, max_count);
}

int gateway_query_history(gateway_t *gw,
                          uint16_t dev_id,
                          storage_telemetry_t *out,
                          size_t max_count) {
    if (gw == NULL) {
        return -1;
    }
    return storage_query_telemetry(gw->storage, dev_id, out, max_count);
}

static gateway_cmd_result_t send_frame_and_wait_ack(gateway_t *gw,
                                                    const proto_frame_t *tx,
                                                    uint32_t timeout_ms,
                                                    uint8_t *device_status) {
    uint8_t wire[PROTO_MAX_FRAME_LEN];
    size_t n = proto_encode_frame(tx, wire, sizeof(wire));
    if (n == 0U) {
        return GW_CMD_ERR_PARAM;
    }

    /* Arm ACK waiter BEFORE sending to prevent loopback lost-wakeup races. */
    pthread_mutex_lock(&gw->ack_lock);
    gw->ack_waiting = true;
    gw->ack_wait_dev_id = tx->dev_id;
    gw->ack_wait_seq = tx->seq;
    gw->ack_received = false;
    gw->ack_status = 0U;
    pthread_mutex_unlock(&gw->ack_lock);

    if (!transport_send_to_device(gw->transport, tx->dev_id, wire, n)) {
        pthread_mutex_lock(&gw->ack_lock);
        gw->ack_waiting = false;
        pthread_mutex_unlock(&gw->ack_lock);
        return GW_CMD_ERR_OFFLINE;
    }

    if (timeout_ms == 0U) {
        pthread_mutex_lock(&gw->ack_lock);
        gw->ack_waiting = false;
        pthread_mutex_unlock(&gw->ack_lock);
        return GW_CMD_OK;
    }

    struct timespec deadline;
    (void)clock_gettime(CLOCK_REALTIME, &deadline);
    uint64_t nsec_total = (uint64_t)deadline.tv_nsec + ((uint64_t)(timeout_ms % 1000U) * 1000000ULL);
    deadline.tv_sec += (time_t)(timeout_ms / 1000U) + (time_t)(nsec_total / 1000000000ULL);
    deadline.tv_nsec = (long)(nsec_total % 1000000000ULL);

    pthread_mutex_lock(&gw->ack_lock);
    while (!gw->ack_received) {
        int rc = pthread_cond_timedwait(&gw->ack_cond, &gw->ack_lock, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    bool received = gw->ack_received;
    uint8_t status = gw->ack_status;
    gw->ack_waiting = false;
    pthread_mutex_unlock(&gw->ack_lock);

    if (!received) {
        return GW_CMD_ERR_TIMEOUT;
    }
    if (device_status != NULL) {
        *device_status = status;
    }
    return (status == PROTO_STATUS_OK) ? GW_CMD_OK : GW_CMD_ERR_DEVICE;
}

bool gateway_send_set_interval(gateway_t *gw, uint16_t dev_id, uint32_t interval_ms) {
    return gateway_set_interval_sync(gw, dev_id, interval_ms, 0U, NULL) == GW_CMD_OK;
}

bool gateway_send_ctrl_gpio(gateway_t *gw, uint16_t dev_id, uint8_t target, uint8_t action) {
    return gateway_ctrl_gpio_sync(gw, dev_id, target, action, 0U, NULL) == GW_CMD_OK;
}

gateway_cmd_result_t gateway_set_interval_sync(gateway_t *gw,
                                               uint16_t dev_id,
                                               uint32_t interval_ms,
                                               uint32_t timeout_ms,
                                               uint8_t *device_status) {
    if ((gw == NULL) || (interval_ms < PROTO_INTERVAL_MIN_MS) || (interval_ms > PROTO_INTERVAL_MAX_MS)) {
        return GW_CMD_ERR_PARAM;
    }

    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    pthread_mutex_lock(&gw->state_lock);
    tx.seq = ++gw->tx_seq;
    pthread_mutex_unlock(&gw->state_lock);
    tx.dev_id = dev_id;
    tx.cmd = PROTO_CMD_SET_INTERVAL;

    proto_set_interval_t body = {.interval_ms = interval_ms};
    tx.len = (uint16_t)proto_encode_set_interval(&body, tx.payload, sizeof(tx.payload));

    gateway_cmd_result_t res = send_frame_and_wait_ack(gw, &tx, timeout_ms, device_status);
    if (res == GW_CMD_OK) {
        pthread_mutex_lock(&gw->state_lock);
        dev_cache_entry_t *entry = find_or_create_dev_locked(gw, dev_id);
        storage_device_t snap;
        bool has_snap = false;
        if (entry != NULL) {
            entry->info.sample_interval_ms = interval_ms;
            snap = entry->info;
            has_snap = true;
        }
        pthread_mutex_unlock(&gw->state_lock);
        if (has_snap) {
            (void)storage_upsert_device(gw->storage, &snap);
        }
    }
    return res;
}

gateway_cmd_result_t gateway_ctrl_gpio_sync(gateway_t *gw,
                                            uint16_t dev_id,
                                            uint8_t target,
                                            uint8_t action,
                                            uint32_t timeout_ms,
                                            uint8_t *device_status) {
    if ((gw == NULL) || (target > PROTO_GPIO_BEEP) || (action > PROTO_GPIO_TOGGLE)) {
        return GW_CMD_ERR_PARAM;
    }

    proto_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.ver = PROTO_VERSION_V1;
    pthread_mutex_lock(&gw->state_lock);
    tx.seq = ++gw->tx_seq;
    pthread_mutex_unlock(&gw->state_lock);
    tx.dev_id = dev_id;
    tx.cmd = PROTO_CMD_CTRL_GPIO;

    proto_ctrl_gpio_t body = {.target = target, .action = action};
    tx.len = (uint16_t)proto_encode_ctrl_gpio(&body, tx.payload, sizeof(tx.payload));

    return send_frame_and_wait_ack(gw, &tx, timeout_ms, device_status);
}
