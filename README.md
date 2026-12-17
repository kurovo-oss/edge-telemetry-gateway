# EdgeLink：端—边协同高可靠数据采集终端与边缘网关系统（全栈纯 C）

基于 **STM32F103ZET6（正点原子精英板）** 与 **Linux（C99 + POSIX）** 的全栈纯 C 端—边协同工程：上下位机**复用同一份零 `malloc` 纯 C 二进制协议库**，打通「端侧采集与状态机解析 → 串口/TCP 混合 `epoll` 多线程网关 → SQLite WAL 本地持久化 → CLI 同步 ACK 双向控制」完整闭环。

- 需求规划：[PRD.md](./PRD.md)
- 详细架构与协议规范：[DESIGN.md](./DESIGN.md)
- 分步任务进度：[TASKS.md](./TASKS.md)
- V2 进阶演进（FreeRTOS / Bootloader OTA / W25Q128 断网缓存）：[TODO.md](./TODO.md)
- STM32 CubeMX + Keil 上板指南：[firmware_stm32/CUBEMX_KEIL_GUIDE.md](./firmware_stm32/CUBEMX_KEIL_GUIDE.md)

---

## 一、系统总体架构

```mermaid
flowchart LR
    subgraph MCU["下位机: STM32F103ZET6 (正点原子精英板)"]
        BSP["bsp_stm32f1_hal.c<br/>USART1 IT / ADC1 片内温度 / LED / BEEP / KEY0"]
        APP["app_node.c (硬件无关业务层)<br/>SysTick 溢出安全定时 / 20ms 消抖 / 控制执行"]
        CMN1["common/ (零 malloc 纯 C 协议库)<br/>SPSC RingBuffer + CRC16 + FSM"]
        BSP <--> APP
        APP <--> CMN1
    end

    subgraph SIM["PC 虚拟仿真节点 (tools/)"]
        MOCK["mock_device.c (1~50+ 并发模拟终端)"]
    end

    subgraph GW["Linux 纯 C 边缘网关 (gateway_linux/)"]
        IO["io_thread (epoll + eventfd)<br/>统一接入 termios 原始串口 & 非阻塞 TCP"]
        MQ["msg_queue (有界线程安全环形队列)<br/>pthread_mutex + pthread_cond"]
        WK["worker_thread<br/>解包入库 / 心跳超时离线扫描 / ACK 唤醒"]
        DB[("SQLite3 (WAL 模式)<br/>devices & telemetry 表")]
        CLI["cli_thread (交互式控制台)<br/>list / history / led / set-interval / stats"]

        IO -->|"try_push"| MQ
        MQ -->|"pop_timeout(1s)"| WK
        WK --> DB
        CLI -->|"sync ACK (1.5s 超时)"| IO
        CLI --> DB
    end

    CMN1 <==>|"USART1 115200 8N1<br/>二进制帧协议"| IO
    MOCK <==>|"TCP :9000<br/>二进制帧协议"| IO
```

---

## 二、核心工程亮点

### 1. 跨平台纯 C 公共协议库（`common/`）
- **零动态内存分配（零 `malloc`）**：全部静态缓冲区 + C99 标准整型，Keil（STM32）与 Linux GCC 原样编译复用。
- **无锁 SPSC 静态环形缓冲区（`ring_buffer`）**：预留 1 字节区分空满，不共享 `count` 变量，天然适配 STM32「串口中断只写 `head` + 主循环只读 `tail`」。
- **显式小端序列化 + 流式 FSM 解析（`proto` + `crc16`）**：禁止强转结构体指针规避字节对齐坑；状态机内置处理粘包、逐字节拆包、`0xAA 0xAA 0x55` 与 `0xAA 0x55 0xAA 0x55` 假帧头快速恢复、CRC16-CCITT 校验与非法超长帧拦截。

### 2. Linux 纯 C 边缘网关（`gateway_linux/`）
- **`epoll` + `eventfd` 统一 I/O 复用**：同一事件循环同时管理真实串口（POSIX `termios` 严格原始 8N1 模式，透传 `0x03/0x0D/0x11/0x13` 不被内核吞掉）与最多 64 路非阻塞 TCP 连接；正确区分串口 `VMIN=0/VTIME=0` 读空返回 `0` 与 TCP EOF。
- **多线程解耦与优雅退出**：`io_thread`（非阻塞 `try_push` 防阻塞网络）→ `msg_queue` → `worker_thread`（带 1s 超时扫描设备心跳离线）；退出按「`eventfd` 停产 → `msg_queue_close` 排空 → 关库」顺序，无死锁、无丢数据、零泄漏。
- **无竞态同步 ACK 双向控制**：CLI 下发控制命令前先加锁预置等待标志，再发帧并 `pthread_cond_timedwait`，杜绝本地回环场景下“先 signal 后 wait”导致的唤醒丢失。
- **SQLite3 WAL 持久化**：自动创建父目录、全预处理语句（Prepared Statements）防注入、`(dev_id, ts DESC, id DESC)` 联合索引。

### 3. STM32F103ZET6 解耦固件层（`firmware_stm32/`）
- **BSP 依赖注入（`bsp_ops_t`）**：硬件驱动与业务逻辑彻底解耦，同一份 [app_node.c](./firmware_stm32/app/app_node.c) 既可编译烧录至精英板，又可在 Linux PC 端挂 Mock BSP 跑 ASan/UBSan 单元测试（覆盖 49.7 天 `SysTick` 32 位溢出回绕与 KEY0 20ms 非阻塞消抖）。
- **HAL + 标准库对照**：[bsp_stm32f1_hal.c](./firmware_stm32/bsp/bsp_stm32f1_hal.c) 附带关键外设的标准库等价注释，并实现 `HAL_UART_ErrorCallback` 清除 `ORE/NE/FE` 错帧防串口锁死、纯 `int32_t` 定点温度换算（零浮点开销）。

---

## 三、二进制通信协议速览

```text
+--------+-----+-----+--------+-----+-------+-----------+-------+
| SOF(2) | VER | SEQ | DEV_ID | CMD | LEN   | PAYLOAD   | CRC16 |
| AA 55  | 01  | 1B  | 2B LE  | 1B  | 2B LE | 0~256 B   | 2B LE |
+--------+-----+-----+--------+-----+-------+-----------+-------+
```

| CMD | 名称 | 方向 | 负载说明（小端序） |
| :--- | :--- | :--- | :--- |
| `0x01` | `CMD_HEARTBEAT` | 端 → 边 | `uptime_ms(4B)` + `interval_ms(4B)` |
| `0x02` | `CMD_TELEMETRY` | 端 → 边 | `uptime_ms(4B)` + `temp_c_x100(2B signed)` + `adc_mv(2B)` + `led_state(1B)` |
| `0x10` | `CMD_SET_INTERVAL` | 边 → 端 | `interval_ms(4B)`（合法范围 `200 ~ 60000 ms`） |
| `0x11` | `CMD_CTRL_GPIO` | 边 → 端 | `target(1B: 0=LED0, 1=LED1, 2=BEEP)` + `action(1B: 0=OFF, 1=ON, 2=TOGGLE)` |
| `0x80` | `CMD_ACK` | 双向 | `orig_seq(1B)` + `orig_cmd(1B)` + `status(1B: 0=OK)` |

---

## 四、快速构建、测试与运行（Linux / WSL2）

### 1. 编译与运行全部 6 组自动化测试（开启 `-Werror` + ASan/UBSan）
```bash
cmake -S . -B build -DENABLE_SANITIZERS=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

| 测试套件 | 验证内容 |
| :--- | :--- |
| `test_ring_buffer` | 非法参数、满写不覆盖、跨边界 `peek/read`、10 万字节随机块回绕压测 |
| `test_proto` | CRC16 标准向量 `0x29B1`、粘包、经 `ring_buffer` 拆包、假帧头恢复、1-bit 翻转、超长帧拦截 |
| `test_storage` | 自动建目录、WAL 写入、**关库重开磁盘持久化校验**、负温度与倒序分页 |
| `test_msg_queue` | 4 生产者 × 2 消费者 10,000 条高竞争并发一致性 + 优雅排空退出 |
| `test_gateway_serial` | Linux PTY 伪终端实测 `termios` 原始模式二进制透传（含 `0x03/0x0D/0x11/0x13`）、串口双向 ACK、2s 心跳超时标离线 |
| `test_stm32_app` | 直接编译真实 STM32 `app_node.c`，验证 `SysTick` 32 位回绕、远程指令 ACK、KEY0 20ms 消抖 |

### 2. 启动网关与交互式 CLI 联调
```bash
# 终端 1：启动 Linux 边缘网关（可附加 --serial /dev/ttyUSB0 --baud 115200 接入 STM32 精英板）
./build/gateway_linux/edgelink_gateway --port 9000 --db ./data/edgelink.db

# 终端 2：启动纯 C 虚拟终端模拟设备（无硬件时也能双向联调）
./build/tools/mock_device --port 9000 --id 101 --interval 1000
```

在网关 CLI 中可执行：`help`、`list`、`history 101 10`、`led 101 on`、`led 101 on beep`、`set-interval 101 500`、`stats`、`quit`。

### 3. 一键复现 50 并发节点压测
```bash
./tools/stress_test.sh
```

---

## 五、实测性能与质量指标

测试环境：WSL2 Ubuntu 22.04（Linux 6.18）、GCC 11.4.0、SQLite 3.37.2，编译门禁 `-Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion`。

| 指标项 | 实测结果 | 说明 |
| :--- | :--- | :--- |
| **自动化测试通过率** | **6 / 6 (100%)** | Debug+ASan/UBSan 与 Release(`-O3`) 双构建均 0 警告全 PASS |
| **50 节点并发连接与落库** | **50 / 50 在线接入，500 / 500 遥测入库** | 50 进程 × 10 遥测 + 50 心跳 = 550 帧，耗时 `1965 ms`（~`279.9 frames/s`） |
| **丢包率 / 队列丢弃 / CRC 错帧** | **0.00% / 0 / 0** | 断连后 50 台设备全部自动切换为 `OFFLINE` |
| **内存泄漏与越界检测** | **0 errors / 0 leaks** | 全程开启 `ASAN_OPTIONS=detect_leaks=1` 优雅退出验证 |
| **Release 二进制体积与内存峰值** | **54 KB / 3.5 MB (`VmHWM=3612 KB`)** | `-O3` 无插桩构建，50 节点并发 + SQLite WAL 峰值常驻内存 |

---

## 六、求职简历项目描述参考（按投递岗位选用）

> 注：投递前建议先按 [CUBEMX_KEIL_GUIDE.md](./firmware_stm32/CUBEMX_KEIL_GUIDE.md) 在正点原子精英板上完整跑通实机联调，把实机现象记熟。

### 版本 A：投递「单片机 / 嵌入式软件开发（MCU/RTOS）」方向
> **EdgeLink 端—边协同工业数据采集终端（STM32F103ZET6 + 纯 C 协议栈）**
> - **跨平台通信协议栈**：零 `malloc` 手写 C99 二进制帧协议（显式小端编解码、CRC16-CCITT、无锁 SPSC 静态环形队列与流式 FSM 状态机），覆盖粘包/拆包/假帧头恢复/1-bit 翻转等 9 组对抗单测，STM32 与 Linux 网关原样复用。
> - **硬件解耦与主机端测试**：基于 STM32F103ZET6 设计薄 `bsp_ops_t` 硬件抽象层，隔离 HAL 驱动与纯 C 业务状态机；实现 USART1 中断收发与 `ORE` 错帧自恢复、片内温度定点运算、32 位 `SysTick` 溢出安全定时及 KEY0 20ms 非阻塞消抖，并在 Linux 主机挂 Mock BSP 通过 ASan/UBSan 自动化验证。
> - **端边双向控制**：实现心跳保活、周期遥测、远程动态修改采样周期及板载 LED/蜂鸣器控制与 ACK 闭环。

### 版本 B：投递「嵌入式 Linux 应用开发 / 物联网网关」方向
> **EdgeLink Linux 纯 C 多线程边缘数据采集网关（POSIX / epoll / SQLite）**
> - **高并发统一接入架构**：基于 Linux `epoll` + `eventfd` 实现非阻塞 I/O 线程，统一接入真实串口（`termios` 严格原始 8N1 模式，解决 `VMIN=0/VTIME=0` 读空与 EOF 误判）与多路 TCP 终端；通过有界线程安全环形队列（`pthread_mutex/cond`）解耦 I/O 解析与业务落盘线程，支持优雅停产排空退出。
> - **持久化与双向控制**：基于 SQLite3（WAL 模式 + 预处理语句 + 联合索引）存储设备状态与历史遥测；设计无竞态同步 ACK 等待机制与交互式 CLI 控制台，支持设备查询、历史检索、远程指令下发与心跳超时离线判定。
> - **质量与压测验证**：建立 6 组 CTest（含 Linux PTY 伪终端串口集成测试与 1 万条高竞争并发队列测试）及 50 并发节点压测脚本；在 `-Werror` + ASan/UBSan/LSan 下实现 **0 警告、0 丢包、0 内存泄漏**，Release 版二进制仅 54 KB、50 并发峰值内存 3.5 MB。
