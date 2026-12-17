#define _POSIX_C_SOURCE 200809L

#include "storage.h"

#include <errno.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct storage_ctx {
    sqlite3 *db;
    pthread_mutex_t lock;
};

static bool ensure_parent_dirs(const char *path) {
    if ((path == NULL) || (path[0] == '\0')) {
        return false;
    }
    if (strcmp(path, ":memory:") == 0) {
        return true;
    }

    size_t len = strlen(path);
    if (len >= 512U) {
        return false;
    }

    char tmp[512];
    memcpy(tmp, path, len + 1U);

    for (size_t i = 1U; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if ((mkdir(tmp, 0755) != 0) && (errno != EEXIST)) {
                return false;
            }
            tmp[i] = '/';
        }
    }
    return true;
}

static bool exec_sql(sqlite3 *db, const char *sql) {
    char *errmsg = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[storage] SQL error: %s\n", (errmsg != NULL) ? errmsg : sqlite3_errmsg(db));
        sqlite3_free(errmsg);
        return false;
    }
    return true;
}

storage_t *storage_open(const char *db_path) {
    if ((db_path == NULL) || (db_path[0] == '\0')) {
        return NULL;
    }
    if (!ensure_parent_dirs(db_path)) {
        return NULL;
    }

    storage_t *st = (storage_t *)calloc(1U, sizeof(*st));
    if (st == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return NULL;
    }

    int rc = sqlite3_open_v2(db_path,
                             &st->db,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                             NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[storage] sqlite3_open_v2 failed: %s\n",
                (st->db != NULL) ? sqlite3_errmsg(st->db) : "out of memory");
        if (st->db != NULL) {
            sqlite3_close(st->db);
        }
        pthread_mutex_destroy(&st->lock);
        free(st);
        return NULL;
    }

    static const char *kInitSql =
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "PRAGMA busy_timeout=3000;"
        "CREATE TABLE IF NOT EXISTS devices ("
        "    dev_id              INTEGER PRIMARY KEY,"
        "    transport           TEXT NOT NULL,"
        "    online              INTEGER NOT NULL,"
        "    sample_interval_ms  INTEGER NOT NULL DEFAULT 2000,"
        "    last_seen_ts        INTEGER NOT NULL,"
        "    rx_frames           INTEGER NOT NULL DEFAULT 0,"
        "    crc_errors          INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS telemetry ("
        "    id           INTEGER PRIMARY KEY AUTOINCREMENT,"
        "    dev_id       INTEGER NOT NULL,"
        "    ts           INTEGER NOT NULL,"
        "    uptime_ms    INTEGER NOT NULL,"
        "    temp_c_x100  INTEGER NOT NULL,"
        "    adc_mv       INTEGER NOT NULL,"
        "    led_state    INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_telemetry_dev_ts "
        "    ON telemetry(dev_id, ts DESC, id DESC);";

    if (!exec_sql(st->db, kInitSql)) {
        storage_close(st);
        return NULL;
    }

    return st;
}

void storage_close(storage_t *st) {
    if (st == NULL) {
        return;
    }
    pthread_mutex_lock(&st->lock);
    if (st->db != NULL) {
        sqlite3_close(st->db);
        st->db = NULL;
    }
    pthread_mutex_unlock(&st->lock);
    pthread_mutex_destroy(&st->lock);
    free(st);
}

bool storage_upsert_device(storage_t *st, const storage_device_t *dev) {
    if ((st == NULL) || (dev == NULL)) {
        return false;
    }

    static const char *kSql =
        "INSERT INTO devices (dev_id, transport, online, sample_interval_ms, last_seen_ts, rx_frames, crc_errors) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7) "
        "ON CONFLICT(dev_id) DO UPDATE SET "
        "    transport = excluded.transport,"
        "    online = excluded.online,"
        "    sample_interval_ms = excluded.sample_interval_ms,"
        "    last_seen_ts = excluded.last_seen_ts,"
        "    rx_frames = excluded.rx_frames,"
        "    crc_errors = excluded.crc_errors;";

    pthread_mutex_lock(&st->lock);
    if (st->db == NULL) {
        pthread_mutex_unlock(&st->lock);
        return false;
    }

    sqlite3_stmt *stmt = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(st->db, kSql, -1, &stmt, NULL) == SQLITE_OK) {
        const char *transport = (dev->transport[0] != '\0') ? dev->transport : "unknown";
        sqlite3_bind_int(stmt, 1, (int)dev->dev_id);
        sqlite3_bind_text(stmt, 2, transport, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 3, dev->online ? 1 : 0);
        sqlite3_bind_int64(stmt, 4, (sqlite3_int64)dev->sample_interval_ms);
        sqlite3_bind_int64(stmt, 5, (sqlite3_int64)dev->last_seen_ts);
        sqlite3_bind_int64(stmt, 6, (sqlite3_int64)dev->rx_frames);
        sqlite3_bind_int64(stmt, 7, (sqlite3_int64)dev->crc_errors);

        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }

    pthread_mutex_unlock(&st->lock);
    return ok;
}

bool storage_set_device_online(storage_t *st, uint16_t dev_id, bool online) {
    if (st == NULL) {
        return false;
    }

    static const char *kSql = "UPDATE devices SET online = ?1 WHERE dev_id = ?2;";

    pthread_mutex_lock(&st->lock);
    if (st->db == NULL) {
        pthread_mutex_unlock(&st->lock);
        return false;
    }

    sqlite3_stmt *stmt = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(st->db, kSql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, online ? 1 : 0);
        sqlite3_bind_int(stmt, 2, (int)dev_id);
        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }

    pthread_mutex_unlock(&st->lock);
    return ok;
}

int storage_list_devices(storage_t *st, storage_device_t *out, size_t max_count) {
    if ((st == NULL) || (out == NULL) || (max_count == 0U)) {
        return -1;
    }

    static const char *kSql =
        "SELECT dev_id, transport, online, sample_interval_ms, last_seen_ts, rx_frames, crc_errors "
        "FROM devices ORDER BY dev_id ASC LIMIT ?1;";

    pthread_mutex_lock(&st->lock);
    if (st->db == NULL) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }

    sqlite3_stmt *stmt = NULL;
    int count = -1;
    if (sqlite3_prepare_v2(st->db, kSql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, (sqlite3_int64)max_count);
        count = 0;
        int rc;
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            if ((size_t)count >= max_count) {
                break;
            }
            storage_device_t *d = &out[count];
            memset(d, 0, sizeof(*d));
            d->dev_id = (uint16_t)sqlite3_column_int(stmt, 0);
            const unsigned char *tr = sqlite3_column_text(stmt, 1);
            if (tr != NULL) {
                snprintf(d->transport, sizeof(d->transport), "%s", (const char *)tr);
            }
            d->online = (sqlite3_column_int(stmt, 2) != 0);
            d->sample_interval_ms = (uint32_t)sqlite3_column_int64(stmt, 3);
            d->last_seen_ts = (int64_t)sqlite3_column_int64(stmt, 4);
            d->rx_frames = (uint64_t)sqlite3_column_int64(stmt, 5);
            d->crc_errors = (uint64_t)sqlite3_column_int64(stmt, 6);
            count++;
        }
        if (rc != SQLITE_DONE) {
            count = -1;
        }
        sqlite3_finalize(stmt);
    }

    pthread_mutex_unlock(&st->lock);
    return count;
}

bool storage_insert_telemetry(storage_t *st, const storage_telemetry_t *rec) {
    if ((st == NULL) || (rec == NULL)) {
        return false;
    }

    static const char *kSql =
        "INSERT INTO telemetry (dev_id, ts, uptime_ms, temp_c_x100, adc_mv, led_state) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6);";

    pthread_mutex_lock(&st->lock);
    if (st->db == NULL) {
        pthread_mutex_unlock(&st->lock);
        return false;
    }

    sqlite3_stmt *stmt = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(st->db, kSql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, (int)rec->dev_id);
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)rec->ts);
        sqlite3_bind_int64(stmt, 3, (sqlite3_int64)rec->uptime_ms);
        sqlite3_bind_int(stmt, 4, (int)rec->temp_c_x100);
        sqlite3_bind_int(stmt, 5, (int)rec->adc_mv);
        sqlite3_bind_int(stmt, 6, (int)rec->led_state);

        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }

    pthread_mutex_unlock(&st->lock);
    return ok;
}

int storage_query_telemetry(storage_t *st,
                            uint16_t dev_id,
                            storage_telemetry_t *out,
                            size_t max_count) {
    if ((st == NULL) || (out == NULL) || (max_count == 0U)) {
        return -1;
    }

    static const char *kSql =
        "SELECT id, dev_id, ts, uptime_ms, temp_c_x100, adc_mv, led_state "
        "FROM telemetry WHERE dev_id = ?1 ORDER BY ts DESC, id DESC LIMIT ?2;";

    pthread_mutex_lock(&st->lock);
    if (st->db == NULL) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }

    sqlite3_stmt *stmt = NULL;
    int count = -1;
    if (sqlite3_prepare_v2(st->db, kSql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, (int)dev_id);
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_count);
        count = 0;
        int rc;
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            if ((size_t)count >= max_count) {
                break;
            }
            storage_telemetry_t *r = &out[count];
            memset(r, 0, sizeof(*r));
            r->id = (int64_t)sqlite3_column_int64(stmt, 0);
            r->dev_id = (uint16_t)sqlite3_column_int(stmt, 1);
            r->ts = (int64_t)sqlite3_column_int64(stmt, 2);
            r->uptime_ms = (uint32_t)sqlite3_column_int64(stmt, 3);
            r->temp_c_x100 = (int16_t)sqlite3_column_int(stmt, 4);
            r->adc_mv = (uint16_t)sqlite3_column_int(stmt, 5);
            r->led_state = (uint8_t)sqlite3_column_int(stmt, 6);
            count++;
        }
        if (rc != SQLITE_DONE) {
            count = -1;
        }
        sqlite3_finalize(stmt);
    }

    pthread_mutex_unlock(&st->lock);
    return count;
}
