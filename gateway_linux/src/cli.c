#define _POSIX_C_SOURCE 200809L

#include "cli.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "proto.h"

#define CLI_LINE_MAX      256U
#define CLI_ACK_TIMEOUT   1500U
#define CLI_MAX_DEVICES   64U
#define CLI_MAX_HISTORY   100U

static bool parse_u32_strict(const char *s, uint32_t *out) {
    if ((s == NULL) || (s[0] == '\0') || (s[0] == '-') || (s[0] == '+')) {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long val = strtoul(s, &end, 10);
    if ((errno != 0) || (end == s) || (*end != '\0') || (val > (unsigned long)UINT32_MAX)) {
        return false;
    }
    *out = (uint32_t)val;
    return true;
}

static void format_timestamp(int64_t ts, char *buf, size_t cap) {
    time_t t = (time_t)ts;
    struct tm tm_val;
    if (localtime_r(&t, &tm_val) != NULL) {
        (void)strftime(buf, cap, "%Y-%m-%d %H:%M:%S", &tm_val);
    } else {
        snprintf(buf, cap, "%lld", (long long)ts);
    }
}

static void format_temp_c(int16_t temp_c_x100, char *buf, size_t cap) {
    int val = (int)temp_c_x100;
    const char *sign = "";
    if (val < 0) {
        sign = "-";
        val = -val;
    }
    snprintf(buf, cap, "%s%d.%02d", sign, val / 100, val % 100);
}

static void print_help(FILE *out) {
    fprintf(out,
            "可用命令:\n"
            "  help                                    显示命令帮助\n"
            "  list                                    查看所有设备状态\n"
            "  history <dev_id> [n]                    查询设备最近 n 条遥测记录 (默认 10, 最大 100)\n"
            "  led <dev_id> <0|1|2|off|on|toggle> [led0|led1|beep]\n"
            "                                          远程控制板载 LED / 蜂鸣器\n"
            "  set-interval <dev_id> <ms>              修改采样周期 (200 ~ 60000 ms)\n"
            "  stats                                   查看网关收发与队列统计\n"
            "  quit / exit                             优雅退出网关\n");
}

static void print_cmd_result(FILE *out,
                             const char *op,
                             uint16_t dev_id,
                             gateway_cmd_result_t res,
                             uint8_t dev_status) {
    switch (res) {
        case GW_CMD_OK:
            fprintf(out, "[OK] %s -> 设备 %u 已确认执行成功 (ACK=0)\n", op, (unsigned int)dev_id);
            break;
        case GW_CMD_ERR_OFFLINE:
            fprintf(out, "[ERR] 设备 %u 当前未在线或未建立连接，下发失败。\n", (unsigned int)dev_id);
            break;
        case GW_CMD_ERR_TIMEOUT:
            fprintf(out, "[ERR] %s 已下发至设备 %u，但等待 ACK 超时 (%u ms)。\n",
                    op, (unsigned int)dev_id, (unsigned int)CLI_ACK_TIMEOUT);
            break;
        case GW_CMD_ERR_DEVICE:
            fprintf(out, "[ERR] 设备 %u 拒绝执行 %s (status=%u)。\n",
                    (unsigned int)dev_id, op, (unsigned int)dev_status);
            break;
        case GW_CMD_ERR_PARAM:
        default:
            fprintf(out, "[ERR] %s 参数非法。\n", op);
            break;
    }
}

static void handle_list(gateway_t *gw, FILE *out) {
    storage_device_t devs[CLI_MAX_DEVICES];
    int count = gateway_list_devices(gw, devs, CLI_MAX_DEVICES);
    if (count < 0) {
        fprintf(out, "[ERR] 查询设备列表失败。\n");
        return;
    }
    if (count == 0) {
        fprintf(out, "暂无设备接入。\n");
        return;
    }

    fprintf(out, "%-6s %-8s %-8s %-12s %-10s %-8s %-19s\n",
            "DEV_ID", "LINK", "STATUS", "INTERVAL(ms)", "RX_FRAMES", "CRC_ERR", "LAST_SEEN");
    fprintf(out, "-------------------------------------------------------------------------------\n");
    for (int i = 0; i < count; ++i) {
        char ts_str[32];
        format_timestamp(devs[i].last_seen_ts, ts_str, sizeof(ts_str));
        fprintf(out, "%-6u %-8s %-8s %-12u %-10llu %-8llu %-19s\n",
                (unsigned int)devs[i].dev_id,
                devs[i].transport,
                devs[i].online ? "ONLINE" : "OFFLINE",
                (unsigned int)devs[i].sample_interval_ms,
                (unsigned long long)devs[i].rx_frames,
                (unsigned long long)devs[i].crc_errors,
                ts_str);
    }
}

static void handle_history(gateway_t *gw, int argc, char **argv, FILE *out) {
    if (argc < 2) {
        fprintf(out, "用法: history <dev_id> [n]\n");
        return;
    }

    uint32_t dev_id = 0U;
    if (!parse_u32_strict(argv[1], &dev_id) || (dev_id == 0U) || (dev_id > 65535U)) {
        fprintf(out, "[ERR] 非法 dev_id: %s (范围 1~65535)\n", argv[1]);
        return;
    }

    uint32_t limit = 10U;
    if (argc >= 3) {
        if (!parse_u32_strict(argv[2], &limit) || (limit == 0U) || (limit > CLI_MAX_HISTORY)) {
            fprintf(out, "[ERR] 非法条数: %s (范围 1~%u)\n", argv[2], (unsigned int)CLI_MAX_HISTORY);
            return;
        }
    }

    storage_telemetry_t rows[CLI_MAX_HISTORY];
    int count = gateway_query_history(gw, (uint16_t)dev_id, rows, limit);
    if (count < 0) {
        fprintf(out, "[ERR] 查询历史记录失败。\n");
        return;
    }
    if (count == 0) {
        fprintf(out, "设备 %u 暂无历史遥测数据。\n", (unsigned int)dev_id);
        return;
    }

    fprintf(out, "%-6s %-19s %-10s %-9s %-8s %-8s\n",
            "ID", "TIME", "UPTIME(ms)", "TEMP(C)", "ADC(mV)", "LED_HEX");
    fprintf(out, "-------------------------------------------------------------------\n");
    for (int i = 0; i < count; ++i) {
        char ts_str[32];
        char temp_str[16];
        format_timestamp(rows[i].ts, ts_str, sizeof(ts_str));
        format_temp_c(rows[i].temp_c_x100, temp_str, sizeof(temp_str));
        fprintf(out, "%-6lld %-19s %-10u %-9s %-8u 0x%02X\n",
                (long long)rows[i].id,
                ts_str,
                (unsigned int)rows[i].uptime_ms,
                temp_str,
                (unsigned int)rows[i].adc_mv,
                (unsigned int)rows[i].led_state);
    }
}

static bool parse_gpio_action(const char *s, uint8_t *out) {
    if ((strcmp(s, "0") == 0) || (strcmp(s, "off") == 0)) {
        *out = PROTO_GPIO_OFF;
        return true;
    }
    if ((strcmp(s, "1") == 0) || (strcmp(s, "on") == 0)) {
        *out = PROTO_GPIO_ON;
        return true;
    }
    if ((strcmp(s, "2") == 0) || (strcmp(s, "toggle") == 0)) {
        *out = PROTO_GPIO_TOGGLE;
        return true;
    }
    return false;
}

static bool parse_gpio_target(const char *s, uint8_t *out) {
    if ((strcmp(s, "0") == 0) || (strcmp(s, "led0") == 0)) {
        *out = PROTO_GPIO_LED0;
        return true;
    }
    if ((strcmp(s, "1") == 0) || (strcmp(s, "led1") == 0)) {
        *out = PROTO_GPIO_LED1;
        return true;
    }
    if ((strcmp(s, "2") == 0) || (strcmp(s, "beep") == 0)) {
        *out = PROTO_GPIO_BEEP;
        return true;
    }
    return false;
}

static void handle_led(gateway_t *gw, int argc, char **argv, FILE *out) {
    if (argc < 3) {
        fprintf(out, "用法: led <dev_id> <0|1|2|off|on|toggle> [led0|led1|beep]\n");
        return;
    }

    uint32_t dev_id = 0U;
    if (!parse_u32_strict(argv[1], &dev_id) || (dev_id == 0U) || (dev_id > 65535U)) {
        fprintf(out, "[ERR] 非法 dev_id: %s (范围 1~65535)\n", argv[1]);
        return;
    }

    uint8_t action = 0U;
    if (!parse_gpio_action(argv[2], &action)) {
        fprintf(out, "[ERR] 非法动作: %s (支持 0/1/2 或 off/on/toggle)\n", argv[2]);
        return;
    }

    uint8_t target = PROTO_GPIO_LED0;
    if ((argc >= 4) && !parse_gpio_target(argv[3], &target)) {
        fprintf(out, "[ERR] 非法目标: %s (支持 led0/led1/beep 或 0/1/2)\n", argv[3]);
        return;
    }

    uint8_t dev_status = 0U;
    gateway_cmd_result_t res = gateway_ctrl_gpio_sync(gw,
                                                      (uint16_t)dev_id,
                                                      target,
                                                      action,
                                                      CLI_ACK_TIMEOUT,
                                                      &dev_status);
    print_cmd_result(out, "GPIO控制", (uint16_t)dev_id, res, dev_status);
}

static void handle_set_interval(gateway_t *gw, int argc, char **argv, FILE *out) {
    if (argc < 3) {
        fprintf(out, "用法: set-interval <dev_id> <ms>\n");
        return;
    }

    uint32_t dev_id = 0U;
    if (!parse_u32_strict(argv[1], &dev_id) || (dev_id == 0U) || (dev_id > 65535U)) {
        fprintf(out, "[ERR] 非法 dev_id: %s (范围 1~65535)\n", argv[1]);
        return;
    }

    uint32_t interval_ms = 0U;
    if (!parse_u32_strict(argv[2], &interval_ms) ||
        (interval_ms < PROTO_INTERVAL_MIN_MS) ||
        (interval_ms > PROTO_INTERVAL_MAX_MS)) {
        fprintf(out, "[ERR] 非法采样周期: %s (合法范围 %u~%u ms)\n",
                argv[2], (unsigned int)PROTO_INTERVAL_MIN_MS, (unsigned int)PROTO_INTERVAL_MAX_MS);
        return;
    }

    uint8_t dev_status = 0U;
    gateway_cmd_result_t res = gateway_set_interval_sync(gw,
                                                         (uint16_t)dev_id,
                                                         interval_ms,
                                                         CLI_ACK_TIMEOUT,
                                                         &dev_status);
    print_cmd_result(out, "修改采样周期", (uint16_t)dev_id, res, dev_status);
}

static void handle_stats(gateway_t *gw, FILE *out) {
    gateway_stats_t s;
    if (!gateway_get_stats(gw, &s)) {
        fprintf(out, "[ERR] 获取统计失败。\n");
        return;
    }
    fprintf(out,
            "网关运行统计:\n"
            "  总接收帧数 : %llu\n"
            "  心跳帧数   : %llu\n"
            "  遥测帧数   : %llu\n"
            "  ACK 帧数   : %llu\n"
            "  队列丢弃数 : %llu\n",
            (unsigned long long)s.total_frames,
            (unsigned long long)s.heartbeat_frames,
            (unsigned long long)s.telemetry_frames,
            (unsigned long long)s.ack_frames,
            (unsigned long long)s.dropped_msgs);
}

bool cli_exec_line(gateway_t *gw, const char *line, FILE *out) {
    if ((gw == NULL) || (line == NULL) || (out == NULL)) {
        return true;
    }

    char buf[CLI_LINE_MAX];
    snprintf(buf, sizeof(buf), "%s", line);

    char *argv[8];
    int argc = 0;
    char *saveptr = NULL;
    char *tok = strtok_r(buf, " \t\r\n", &saveptr);
    while ((tok != NULL) && (argc < 8)) {
        argv[argc++] = tok;
        tok = strtok_r(NULL, " \t\r\n", &saveptr);
    }

    if (argc == 0) {
        return true;
    }

    if ((strcmp(argv[0], "quit") == 0) || (strcmp(argv[0], "exit") == 0)) {
        fprintf(out, "正在退出 EdgeLink 网关...\n");
        return false;
    }
    if ((strcmp(argv[0], "help") == 0) || (strcmp(argv[0], "?") == 0)) {
        print_help(out);
    } else if (strcmp(argv[0], "list") == 0) {
        handle_list(gw, out);
    } else if (strcmp(argv[0], "history") == 0) {
        handle_history(gw, argc, argv, out);
    } else if (strcmp(argv[0], "led") == 0) {
        handle_led(gw, argc, argv, out);
    } else if (strcmp(argv[0], "set-interval") == 0) {
        handle_set_interval(gw, argc, argv, out);
    } else if (strcmp(argv[0], "stats") == 0) {
        handle_stats(gw, out);
    } else {
        fprintf(out, "未知命令: %s，输入 help 查看帮助。\n", argv[0]);
    }

    fflush(out);
    return true;
}

void cli_run(gateway_t *gw, FILE *in, FILE *out, volatile sig_atomic_t *stop_flag) {
    if ((gw == NULL) || (in == NULL) || (out == NULL)) {
        return;
    }

    bool interactive = (isatty(fileno(in)) != 0);
    char line[CLI_LINE_MAX];

    if (interactive) {
        fprintf(out, "输入 help 查看可用命令，输入 quit 或按 Ctrl+C 退出。\n");
    }

    while ((stop_flag == NULL) || (*stop_flag == 0)) {
        if (interactive) {
            fprintf(out, "edgelink> ");
            fflush(out);
        }

        if (fgets(line, (int)sizeof(line), in) == NULL) {
            if ((stop_flag != NULL) && (*stop_flag != 0)) {
                break;
            }
            if (ferror(in) && (errno == EINTR)) {
                clearerr(in);
                continue;
            }
            break; /* EOF */
        }

        if (!cli_exec_line(gw, line, out)) {
            break;
        }
    }
}
