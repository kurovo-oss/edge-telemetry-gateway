#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "storage.h"

#define ASSERT_TRUE(cond)                                                          \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

#define ASSERT_EQ_I64(actual, expected)                                            \
    do {                                                                           \
        int64_t _a = (int64_t)(actual);                                            \
        int64_t _e = (int64_t)(expected);                                          \
        if (_a != _e) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s (%lld) != %s (%lld)\n",                \
                    __FILE__, __LINE__, #actual, (long long)_a,                    \
                    #expected, (long long)_e);                                     \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

static void remove_test_files(const char *db_path) {
    char wal[256];
    char shm[256];
    snprintf(wal, sizeof(wal), "%s-wal", db_path);
    snprintf(shm, sizeof(shm), "%s-shm", db_path);
    (void)unlink(db_path);
    (void)unlink(wal);
    (void)unlink(shm);
}

static void test_invalid_args(void) {
    ASSERT_TRUE(storage_open(NULL) == NULL);
    ASSERT_TRUE(storage_open("") == NULL);
    storage_close(NULL);

    storage_device_t d;
    storage_telemetry_t t;
    ASSERT_TRUE(!storage_upsert_device(NULL, &d));
    ASSERT_TRUE(!storage_set_device_online(NULL, 1U, false));
    ASSERT_EQ_I64(storage_list_devices(NULL, &d, 1U), -1);
    ASSERT_TRUE(!storage_insert_telemetry(NULL, &t));
    ASSERT_EQ_I64(storage_query_telemetry(NULL, 1U, &t, 1U), -1);
}

static void test_persistence_across_reopen(void) {
    const char *db_path = "/tmp/edgelink_t21_test/nested/edgelink_test.db";
    remove_test_files(db_path);

    /* Phase 1: Open, create schema, write devices & telemetry, then CLOSE. */
    storage_t *st = storage_open(db_path);
    ASSERT_TRUE(st != NULL);

    storage_device_t d1 = {
        .dev_id = 1U,
        .transport = "serial",
        .online = true,
        .sample_interval_ms = 2000U,
        .last_seen_ts = 1700000100,
        .rx_frames = 10U,
        .crc_errors = 1U
    };
    storage_device_t d2 = {
        .dev_id = 2U,
        .transport = "tcp",
        .online = true,
        .sample_interval_ms = 1000U,
        .last_seen_ts = 1700000105,
        .rx_frames = 25U,
        .crc_errors = 0U
    };
    ASSERT_TRUE(storage_upsert_device(st, &d1));
    ASSERT_TRUE(storage_upsert_device(st, &d2));

    /* Upsert update on d1 + offline transition on d2 */
    d1.sample_interval_ms = 500U;
    d1.rx_frames = 15U;
    ASSERT_TRUE(storage_upsert_device(st, &d1));
    ASSERT_TRUE(storage_set_device_online(st, 2U, false));

    /* Insert 5 telemetry records (including negative temperature and same-second burst) */
    for (int i = 0; i < 5; ++i) {
        storage_telemetry_t rec = {
            .id = 0,
            .dev_id = 1U,
            .ts = 1700000200 + (i / 2),
            .uptime_ms = (uint32_t)(1000 * (i + 1)),
            .temp_c_x100 = (int16_t)(-1550 + i * 500),
            .adc_mv = (uint16_t)(1200 + i * 100),
            .led_state = (uint8_t)(i & 0x07)
        };
        ASSERT_TRUE(storage_insert_telemetry(st, &rec));
    }

    storage_close(st);
    st = NULL;

    /* Phase 2: Reopen from disk to prove true persistence (anti-mock verification). */
    st = storage_open(db_path);
    ASSERT_TRUE(st != NULL);

    storage_device_t devs[4];
    int dev_cnt = storage_list_devices(st, devs, 4U);
    ASSERT_EQ_I64(dev_cnt, 2);
    ASSERT_EQ_I64(devs[0].dev_id, 1);
    ASSERT_TRUE(strcmp(devs[0].transport, "serial") == 0);
    ASSERT_TRUE(devs[0].online);
    ASSERT_EQ_I64(devs[0].sample_interval_ms, 500);
    ASSERT_EQ_I64(devs[0].rx_frames, 15);
    ASSERT_EQ_I64(devs[0].crc_errors, 1);

    ASSERT_EQ_I64(devs[1].dev_id, 2);
    ASSERT_TRUE(strcmp(devs[1].transport, "tcp") == 0);
    ASSERT_TRUE(!devs[1].online);

    /* Query latest 3 rows (ORDER BY ts DESC, id DESC) */
    storage_telemetry_t rows[3];
    int row_cnt = storage_query_telemetry(st, 1U, rows, 3U);
    ASSERT_EQ_I64(row_cnt, 3);
    /* Latest is i=4 -> uptime=5000, temp=-1550+2000=450 */
    ASSERT_EQ_I64(rows[0].uptime_ms, 5000);
    ASSERT_EQ_I64(rows[0].temp_c_x100, 450);
    ASSERT_EQ_I64(rows[1].uptime_ms, 4000);
    ASSERT_EQ_I64(rows[2].uptime_ms, 3000);

    /* Query all 5 rows to verify negative temperature at i=0 */
    storage_telemetry_t all_rows[8];
    ASSERT_EQ_I64(storage_query_telemetry(st, 1U, all_rows, 8U), 5);
    ASSERT_EQ_I64(all_rows[4].temp_c_x100, -1550);
    ASSERT_EQ_I64(all_rows[4].adc_mv, 1200);

    /* Empty result for unknown device */
    ASSERT_EQ_I64(storage_query_telemetry(st, 999U, all_rows, 8U), 0);

    /* Guard against zero max_count */
    ASSERT_EQ_I64(storage_list_devices(st, devs, 0U), -1);
    ASSERT_EQ_I64(storage_query_telemetry(st, 1U, rows, 0U), -1);

    storage_close(st);
    remove_test_files(db_path);
}

int main(void) {
    test_invalid_args();
    test_persistence_across_reopen();
    printf("test_storage: ALL PASSED\n");
    return 0;
}
