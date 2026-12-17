#ifndef EDGELINK_STORAGE_H
#define EDGELINK_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct storage_ctx storage_t;

typedef struct {
    uint16_t dev_id;
    char transport[16];
    bool online;
    uint32_t sample_interval_ms;
    int64_t last_seen_ts;
    uint64_t rx_frames;
    uint64_t crc_errors;
} storage_device_t;

typedef struct {
    int64_t id;
    uint16_t dev_id;
    int64_t ts;
    uint32_t uptime_ms;
    int16_t temp_c_x100;
    uint16_t adc_mv;
    uint8_t led_state;
} storage_telemetry_t;

/**
 * Open (or create) SQLite database, creating parent directories automatically,
 * enabling WAL mode, and initializing schema tables/indexes.
 * Returns NULL on failure.
 */
storage_t *storage_open(const char *db_path);

/**
 * Close database and release resources. Safe to call with NULL.
 */
void storage_close(storage_t *st);

bool storage_upsert_device(storage_t *st, const storage_device_t *dev);
bool storage_set_device_online(storage_t *st, uint16_t dev_id, bool online);

/**
 * List up to `max_count` devices ordered by dev_id ASC.
 * Returns number of devices written (>= 0), or -1 on error.
 */
int storage_list_devices(storage_t *st, storage_device_t *out, size_t max_count);

bool storage_insert_telemetry(storage_t *st, const storage_telemetry_t *rec);

/**
 * Query up to `max_count` latest telemetry rows for `dev_id` (ORDER BY ts DESC, id DESC).
 * Returns number of rows written (>= 0), or -1 on error.
 */
int storage_query_telemetry(storage_t *st,
                            uint16_t dev_id,
                            storage_telemetry_t *out,
                            size_t max_count);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_STORAGE_H */
