# DESIGN：EdgeLink 系统架构与技术设计文档

## 1. 技术栈选型与理由

| 模块 | 选型 | 选择理由 |
| :--- | :--- | :--- |
| **公共协议库 (`common/`)** | C99 纯 C（零 `malloc`） | 仅依赖标准整型/内存头文件，Keil（ARMCC/AC6）与 Linux GCC 原样编译复用，杜绝内存碎片 |
| **下位机 (`firmware_stm32/`)** | STM32F103ZET6 + STM32CubeMX（HAL 库）+ Keil MDK | 兼顾企业主流 HAL 库与你熟悉的 Keil 环境；底层通过 `bsp/` 薄封装，附带与标准库外设配置对照说明 |
| **Linux 网关 (`gateway_linux/`)** | Ubuntu (WSL2/VM) + GCC + CMake + POSIX (`epoll`, `pthread`, `termios`, `socket`) | 100% 命中嵌入式 Linux 核心技术栈，无多余依赖 |
| **本地数据库** | SQLite3 | 单文件嵌入式数据库，零运维、嵌入式设备真实常用 |
| **质量保障** | 自写轻量纯 C 单测 + GCC `-Wall -Wextra -fsanitize=address,undefined` + Valgrind | 尽早拦截指针越界、未初始化内存与内存泄漏 |

---

## 2. 系统总体架构

```text
+-----------------------------------+          USART1 (115200 8N1)         +--------------------------------------------------+
|   STM32F103ZET6 正点原子精英板      | <==================================> |          Linux 纯 C 边缘网关 (gateway_linux)       |
|  - bsp/: USART1 / ADC1 / LED / KEY|                                      |  [io_thread] epoll 监听 串口 fd + TCP 模拟节点 fd  |
|  - app/: 采集任务 / 控制执行 / 心跳  |          TCP (127.0.0.1:9000)        |     └─ 每连接独立 RingBuffer + FSM 解析完整帧       |
|  - common/: 跨平台纯 C 协议库       |   (mock_device 多节点仿真/压测)  ===>  |                    ↓ (线程安全环形队列)             |
+-----------------------------------+                                      |  [worker_thread] 业务状态更新 + SQLite3 持久化      |
                                                                           |  [cli_thread]    交互式命令查看与远程指令下发       |
                                                                           +--------------------------------------------------+
```

---

## 3. 二进制通信协议规范（`common/include/proto.h`）

所有多字节整数字段统一采用 **小端序（Little-Endian）**，通过显式字节位移序列化/反序列化，**严禁直接强转结构体指针**（规避不同编译器字节对齐差异）。

### 3.1 帧结构

| 字段 | 长度 | 说明 |
| :--- | :--- | :--- |
| `SOF` | 2 B | 固定帧头 `0xAA` `0x55` |
| `VER` | 1 B | 协议版本，V1 固定 `0x01` |
| `SEQ` | 1 B | 递增序号 `0~255`，用于匹配 ACK 与查重 |
| `DEV_ID` | 2 B | 设备 ID（小端 `uint16_t`，如 STM32 默认 `0x0001`） |
| `CMD` | 1 B | 命令字 |
| `LEN` | 2 B | `PAYLOAD` 长度（小端 `uint16_t`，范围 `0 ~ 256`） |
| `PAYLOAD` | `LEN` B | 业务负载数据 |
| `CRC16` | 2 B | 对 `[VER .. PAYLOAD]` 区间计算的 CRC16-CCITT（多项式 `0x1021`，初值 `0xFFFF`） |

> 单帧最小长度 = `2 + 1 + 1 + 2 + 1 + 2 + 0 + 2 = 11` 字节；最大长度 = `11 + 256 = 267` 字节。

### 3.2 V1 命令字清单

| CMD | 名称 | 方向 | Payload 格式（均为小端） |
| :--- | :--- | :--- | :--- |
| `0x01` | `CMD_HEARTBEAT` | 端 → 边 | `uptime_ms (uint32)` + `interval_ms (uint32)`（共 8 B） |
| `0x02` | `CMD_TELEMETRY` | 端 → 边 | `uptime_ms (uint32)` + `temp_c_x100 (int16)` + `adc_mv (uint16)` + `led_state (uint8)`（共 9 B） |
| `0x10` | `CMD_SET_INTERVAL` | 边 → 端 | `interval_ms (uint32)`（合法范围 `200 ~ 60000` ms，共 4 B） |
| `0x11` | `CMD_CTRL_GPIO` | 边 → 端 | `target (uint8: 0=LED0, 1=LED1, 2=BEEP)` + `action (uint8: 0=OFF, 1=ON, 2=TOGGLE)`（共 2 B） |
| `0x80` | `CMD_ACK` | 双向 | `orig_seq (uint8)` + `orig_cmd (uint8)` + `status (uint8: 0=OK, 非0=错误码)`（共 3 B） |

### 3.3 解析状态机（FSM）

状态流转：`WAIT_SOF0` → `WAIT_SOF1` → `READ_HEADER` → `READ_PAYLOAD` → `READ_CRC` → 校验通过回调上层。
- 容错处理：若 `WAIT_SOF1` 收到 `0xAA` 保持在 `WAIT_SOF1`（防止 `0xAA 0xAA 0x55` 漏帧）；若 `LEN > 256` 或 CRC 校验失败，计数 `crc_errors++` / `len_errors++` 并立即复位至 `WAIT_SOF0`。

---

## 4. SQLite 数据库表结构（`gateway_linux`）

数据库文件默认：`./data/edgelink.db`（目录不存在时自动创建，启用 WAL 模式提升并发读写性能）。

### 表 1：`devices`（设备状态表）
```sql
CREATE TABLE IF NOT EXISTS devices (
    dev_id              INTEGER PRIMARY KEY,
    transport           TEXT NOT NULL,          -- 'serial' 或 'tcp'
    online              INTEGER NOT NULL,       -- 1=在线, 0=离线
    sample_interval_ms  INTEGER NOT NULL DEFAULT 2000,
    last_seen_ts        INTEGER NOT NULL,       -- Unix 秒级时间戳
    rx_frames           INTEGER NOT NULL DEFAULT 0,
    crc_errors          INTEGER NOT NULL DEFAULT 0
);
```

### 表 2：`telemetry`（历史遥测数据表）
```sql
CREATE TABLE IF NOT EXISTS telemetry (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    dev_id       INTEGER NOT NULL,
    ts           INTEGER NOT NULL,              -- 网关接收时间（Unix 秒）
    uptime_ms    INTEGER NOT NULL,              -- 终端运行时间（毫秒）
    temp_c_x100  INTEGER NOT NULL,              -- 温度 * 100（如 2536 表示 25.36℃）
    adc_mv       INTEGER NOT NULL,              -- ADC 电压毫伏值
    led_state    INTEGER NOT NULL               -- bit0=LED0, bit1=LED1, bit2=BEEP
);
CREATE INDEX IF NOT EXISTS idx_telemetry_dev_ts ON telemetry(dev_id, ts DESC);
```

---

## 5. 正点原子 STM32F103ZET6 精英板硬件资源映射

> ⚠️ 实机烧录前请按你手头精英板丝印/原理图核对一次引脚定义。

| 外设 | 引脚 | 配置 | 用途 |
| :--- | :--- | :--- | :--- |
| `USART1` | `PA9(TX)` / `PA10(RX)` | 115200 8N1，中断/DMA 接收 | 连接板载 CH340 USB 串口与 Linux 网关通信 |
| `ADC1` | 片内温度传感器（`CH16`） | 12-bit 单次/定时触发 | 零外接模块直接采集真实变化温度数据 |
| `LED0` / `LED1` | `PB5` / `PE5` | 推挽输出，低电平点亮 | 远程控制演示与运行状态心跳指示 |
| `BEEP` | `PB8` | 推挽输出，高电平发声 | 远程告警控制演示 |
| `KEY0` | `PE4` | 上拉输入，低电平按下 | 本地手动触发立即上报 / 消警 |
| `W25Q128`（V2 预留） | `SPI2` (`PB12~15`) | 外部 16MB SPI Flash | V2 用于断网缓存与 OTA 固件暂存 |

---

## 6. 项目目录结构

```text
edge-telemetry-gateway/
├── PRD.md                       # 需求文档
├── DESIGN.md                    # 技术设计文档（本文件）
├── TASKS.md                     # V1 分步任务清单
├── TODO.md                      # V2 进阶演进计划（FreeRTOS / OTA / 压测）
├── README.md                    # 项目说明、编译运行指南与性能指标
├── .gitignore                   # 忽略构建产物、Keil 临时文件、本地 db 文件
├── CMakeLists.txt               # 顶层 CMake 构建与 Sanitizers 配置
├── common/                      # 跨平台纯 C 协议库（STM32 & Linux 共用）
│   ├── include/
│   │   ├── edgelink_version.h   # 版本号定义
│   │   ├── ring_buffer.h        # 静态环形缓冲区
│   │   ├── crc16.h              # CRC16-CCITT 校验
│   │   └── proto.h              # 帧编解码与状态机解析器
│   └── src/
│       ├── ring_buffer.c
│       ├── crc16.c
│       └── proto.c
├── tests/                       # PC 端纯 C 自动化单元测试
│   ├── CMakeLists.txt
│   ├── test_ring_buffer.c
│   ├── test_proto.c
│   ├── test_storage.c
│   ├── test_msg_queue.c
│   ├── test_gateway_serial.c
│   └── test_stm32_app.c
├── tools/                       # 纯 C 虚拟模拟终端（支持多节点 TCP 联调/压测）
│   ├── CMakeLists.txt
│   ├── mock_device.c
│   └── stress_test.sh           # 一键 6 组单测 + 50 并发节点 ASan/LSan 压测脚本
├── gateway_linux/               # Linux 纯 C 边缘网关（CMake）
│   ├── CMakeLists.txt
│   ├── include/
│   │   ├── msg_queue.h          # 线程安全生产者-消费者队列
│   │   ├── storage.h            # SQLite3 封装
│   │   ├── transport.h          # 串口 / TCP 统一 I/O 管理（epoll）
│   │   ├── gateway.h            # 网关核心调度与同步控制接口
│   │   └── cli.h                # 交互式命令行控制台
│   └── src/
│       ├── msg_queue.c
│       ├── storage.c
│       ├── transport.c
│       ├── gateway.c
│       ├── cli.c
│       └── main.c
└── firmware_stm32/              # STM32F103ZET6 工程（CubeMX + Keil MDK）
    ├── CUBEMX_KEIL_GUIDE.md     # 5 分钟 CubeMX 生成与 Keil 接入指南
    ├── bsp/
    │   ├── bsp_board.h          # 平台无关硬件操作接口（ops 函数指针表）
    │   └── bsp_stm32f1_hal.c    # 正点原子精英板 HAL 实现（附标准库对照注释）
    └── app/
        ├── app_node.h           # 节点业务状态机头文件
        └── app_node.c           # 纯 C 业务层（STM32 与 PC 单测原样共用）
```
