#ifndef EDGELINK_CLI_H
#define EDGELINK_CLI_H

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>

#include "gateway.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Execute a single CLI line. Returns false if the user entered quit/exit.
 */
bool cli_exec_line(gateway_t *gw, const char *line, FILE *out);

/**
 * Run interactive CLI loop reading lines from `in` until quit/exit, EOF, or *stop_flag != 0.
 */
void cli_run(gateway_t *gw, FILE *in, FILE *out, volatile sig_atomic_t *stop_flag);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_CLI_H */
