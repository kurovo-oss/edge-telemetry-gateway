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
    printf("Usage: %s [--port <tcp_port>] [--db <sqlite_path>] [--no-cli]\n", prog);
}

int main(int argc, char **argv) {
    uint16_t tcp_port = 9000U;
    const char *db_path = "./data/edgelink.db";
    bool no_cli = false;

    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--port") == 0) && (i + 1 < argc)) {
            long val = strtol(argv[++i], NULL, 10);
            if ((val <= 0) || (val > 65535)) {
                fprintf(stderr, "Invalid port: %s\n", argv[i]);
                return 1;
            }
            tcp_port = (uint16_t)val;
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

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sa.sa_flags = 0; /* Do not set SA_RESTART so fgets() wakes immediately on SIGINT */
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);

    gateway_config_t cfg = {
        .tcp_port = tcp_port,
        .db_path = db_path,
        .serial_dev = NULL,
        .serial_baud = 115200U,
        .queue_capacity = 256U
    };

    gateway_t *gw = gateway_start(&cfg);
    if (gw == NULL) {
        fprintf(stderr, "Failed to start EdgeLink Gateway (port=%u, db=%s)\n",
                (unsigned int)tcp_port, db_path);
        return 1;
    }

    printf("EdgeLink Linux Gateway v%s started (TCP port=%u, db=%s)\n",
           EDGELINK_VERSION_STR, (unsigned int)tcp_port, db_path);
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
