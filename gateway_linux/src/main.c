#define _POSIX_C_SOURCE 200809L

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cli.h"
#include "edgelink_version.h"
#include "gateway.h"

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int signo) {
    (void)signo;
    g_stop = 1;
}

static void print_usage(const char *prog) {
    printf("Usage: %s [options]\n"
           "  --port <tcp_port>    TCP listen port (default 9000, 0 to disable)\n"
           "  --serial <dev>       Serial device path (e.g. /dev/ttyUSB0)\n"
           "  --baud <rate>        Serial baud rate (default 115200)\n"
           "  --timeout <sec>      Heartbeat offline timeout in seconds (default 10)\n"
           "  --db <sqlite_path>   SQLite database path (default ./data/edgelink.db)\n"
           "  --no-cli             Run in headless mode without stdin CLI\n"
           "  -h, --help           Show this help\n",
           prog);
}

int main(int argc, char **argv) {
    uint16_t tcp_port = 9000U;
    const char *db_path = "./data/edgelink.db";
    const char *serial_dev = NULL;
    uint32_t serial_baud = 115200U;
    uint32_t hb_timeout_s = 10U;
    bool no_cli = false;

    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--port") == 0) && (i + 1 < argc)) {
            long val = strtol(argv[++i], NULL, 10);
            if ((val < 0) || (val > 65535)) {
                fprintf(stderr, "Invalid port: %s\n", argv[i]);
                return 1;
            }
            tcp_port = (uint16_t)val;
        } else if ((strcmp(argv[i], "--serial") == 0) && (i + 1 < argc)) {
            serial_dev = argv[++i];
        } else if ((strcmp(argv[i], "--baud") == 0) && (i + 1 < argc)) {
            unsigned long val = strtoul(argv[++i], NULL, 10);
            if (val == 0UL) {
                fprintf(stderr, "Invalid baud rate: %s\n", argv[i]);
                return 1;
            }
            serial_baud = (uint32_t)val;
        } else if ((strcmp(argv[i], "--timeout") == 0) && (i + 1 < argc)) {
            unsigned long val = strtoul(argv[++i], NULL, 10);
            if ((val == 0UL) || (val > 3600UL)) {
                fprintf(stderr, "Invalid timeout: %s (1~3600s)\n", argv[i]);
                return 1;
            }
            hb_timeout_s = (uint32_t)val;
        } else if ((strcmp(argv[i], "--db") == 0) && (i + 1 < argc)) {
            db_path = argv[++i];
        } else if (strcmp(argv[i], "--no-cli") == 0) {
            no_cli = true;
        } else if ((strcmp(argv[i], "-h") == 0) || (strcmp(argv[i], "--help") == 0)) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if ((tcp_port == 0U) && ((serial_dev == NULL) || (serial_dev[0] == '\0'))) {
        fprintf(stderr, "Error: at least one of --port or --serial must be enabled.\n");
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sa.sa_flags = 0; /* Do not set SA_RESTART so fgets() wakes immediately on SIGINT */
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);

    gateway_config_t cfg = {
        .tcp_port = tcp_port,
        .db_path = db_path,
        .serial_dev = serial_dev,
        .serial_baud = serial_baud,
        .queue_capacity = 256U,
        .heartbeat_timeout_s = hb_timeout_s
    };

    gateway_t *gw = gateway_start(&cfg);
    if (gw == NULL) {
        fprintf(stderr, "Failed to start EdgeLink Gateway (port=%u, serial=%s, db=%s)\n",
                (unsigned int)tcp_port,
                (serial_dev != NULL) ? serial_dev : "none",
                db_path);
        return 1;
    }

    printf("EdgeLink Linux Gateway v%s started (TCP=%u, serial=%s@%u, timeout=%us, db=%s)\n",
           EDGELINK_VERSION_STR,
           (unsigned int)tcp_port,
           (serial_dev != NULL) ? serial_dev : "disabled",
           (unsigned int)serial_baud,
           (unsigned int)hb_timeout_s,
           db_path);
    fflush(stdout);

    if (no_cli) {
        printf("Running in headless mode (--no-cli). Press Ctrl+C to stop...\n");
        fflush(stdout);
        struct timespec ts = {.tv_sec = 0, .tv_nsec = 100000000L};
        while (!g_stop) {
            (void)nanosleep(&ts, NULL);
        }
    } else {
        cli_run(gw, stdin, stdout, &g_stop);
    }

    gateway_stats_t stats;
    if (gateway_get_stats(gw, &stats)) {
        printf("\nStopping gateway... stats: total=%llu hb=%llu tel=%llu ack=%llu dropped=%llu\n",
               (unsigned long long)stats.total_frames,
               (unsigned long long)stats.heartbeat_frames,
               (unsigned long long)stats.telemetry_frames,
               (unsigned long long)stats.ack_frames,
               (unsigned long long)stats.dropped_msgs);
    }

    gateway_stop(gw);
    printf("EdgeLink Linux Gateway stopped cleanly.\n");
    return 0;
}
