# TASKS：EdgeLink V1（MVP）分步开发任务清单

严格遵循「**每次只做一个小任务 → 先确认方案 → 编写并实测验证 → Git 存档**」的节奏推进。

---

## 阶段 0：最小骨架与 Git 存档

- [x] **T0.1 项目骨架搭建与 Git 初始化**
  - 创建目录结构、`.gitignore`（排除 `build/`、`*.db`、Keil `Objects/`/`Listings/` 等）及基础 `CMakeLists.txt`。
  - 在 Linux 环境下跑通最小编译与 Hello World 启动，确认 GCC / CMake / SQLite3 开发库齐备。
  - 执行首次 `git init` 与初始 `commit`。

---

## 阶段 1：跨平台纯 C 协议库（`common/`）

- [x] **T1.1 实现静态环形缓冲区（`ring_buffer`）**
  - 零 `malloc`，支持初始化、单字节/批量写入、读取、查看可用长度、清空及满缓冲区安全处理。
  - 验收：编写边界单测（空读、满写、回绕读写、反复压测）全部 PASS。

- [x] **T1.2 实现 CRC16 与二进制协议编解码 + FSM 状态机（`crc16` + `proto`）**
  - 实现小端显式序列化、CRC16-CCITT 校验、5 类 V1 命令字负载编解码、流式 FSM 解析器。
  - 验收：编码后喂入状态机，完整还原原始命令与负载。

- [x] **T1.3 协议库“找茬”边界与内存安全验收（`tests/test_proto.c`）**
  - 覆盖测试：多帧粘包、逐字节拆包、帧前随机噪声、`0xAA 0xAA 0x55` 假帧头、CRC 篡改 1 bit、非法超长帧 `LEN > 256`。
  - 验收：开启 `-Wall -Wextra -Werror -fsanitize=address,undefined` 编译运行全部 PASS。

---

## 阶段 2：Linux 纯 C 边缘网关（`gateway_linux/`）

- [x] **T2.1 实现 SQLite3 存储层（`storage`）**
  - 自动建目录、建 `devices` 和 `telemetry` 表、开启 WAL 模式，实现设备状态 upsert、遥测插入、历史记录查询。
  - 验收：写入测试数据 → 退出重启进程 → 查询历史记录仍在（防假数据）。

- [x] **T2.2 实现 `epoll` TCP 接入 + 线程安全队列 + `worker_thread` + `mock_device`**
  - 实现基于互斥锁 + 条件变量的环形消息队列（`msg_queue`）。
  - `io_thread` 用 `epoll` 接收模拟设备连接并解析协议帧；`worker_thread` 消费入库。
  - 验收：运行 `mock_device` 连入网关，实时在数据库看到心跳与遥测记录，断开连接无报错泄漏。

- [x] **T2.3 实现交互式 CLI 控制台与双向控制闭环**
  - 支持命令：`help`、`list`、`history <dev_id> [n]`、`led <dev_id> <0|1|2>`、`set-interval <dev_id> <ms>`、`stats`、`quit`。
  - 验收：CLI 下发控制指令，`mock_device` 收到后回复 ACK，非法参数/空输入/离线设备给出友好中文提示且不崩溃。

- [x] **T2.4 接入 Linux 真实串口（`termios`）与心跳超时离线检测**
  - 统一串口 fd 与 TCP fd 接入同一个 `epoll` 循环（115200 8N1 原始模式）。
  - 增加心跳超时扫描（10 秒未收到包标记 `OFFLINE`）及 `SIGINT/SIGTERM` 优雅退出。
  - 验收：串口断拔/模拟节点退出后状态正确切换为 `OFFLINE`，`Ctrl+C` 干净释放资源。

---

## 阶段 3：STM32F103ZET6 精英板固件（`firmware_stm32/`）

> 当前状态：`bsp/`、`app/`、`CUBEMX_KEIL_GUIDE.md` 与 PC 端 `test_stm32_app` 单测已全部完成并通过，待你在本机按指南用 CubeMX + Keil 烧录实机验证后勾选以下 3 项。

- [ ] **T3.1 STM32 最小可运行骨架（CubeMX + Keil MDK）**
  - 配置 72MHz 主频、USART1（115200 8N1）、LED0(`PB5`)/LED1(`PE5`)/BEEP(`PB8`)/KEY0(`PE4`)、SysTick 1ms 时基。
  - 验收：Keil 0 Error / 0 Warning 编译烧录，LED0 规律闪烁，串口助手看到启动信息。

- [ ] **T3.2 移植 `common/` 协议库，跑通串口收发与远程控制**
  - 配置 USART1 中断（或 DMA+空闲中断）写入 `ring_buffer`，主循环调用 `proto` 状态机解析。
  - 验收：STM32 定时发心跳，接收网关 `led` / `set-interval` 指令后硬件实时动作并回传 ACK。

- [ ] **T3.3 接入 ADC1 片内温度采集 + 按键手动触发，完成端—边实机联调**
  - 封装 `bsp_adc` 读取片内温度并换算为 `temp_c_x100`，支持 KEY0 本地按键防抖触发立即上报。
  - 验收：精英板通过 USB 串口直连 Linux 网关，CLI 可实时看温度曲线数据、改采样间隔、控 LED 亮灭；重启网关历史数据仍在。

---

## 阶段 4：V1 验收、压测与交付收尾

- [x] **T4.1 4 层验收与压测**
  - 运行 ASan / UBSan / LSan 验证网关在 6 组 `ctest` 及 50 并发节点压测下零内存泄漏（`-Werror` Debug 与 Release 双构建 0 警告）。
  - 编写可复现压测脚本 `tools/stress_test.sh`，实测 50 虚拟节点并发（550 帧、500 条遥测入库、0.00% 丢包、Release 体积 54KB / 峰值内存 3.5MB）。

- [x] **T4.2 完善 `README.md` 与简历亮点整理**
  - 补充 Mermaid 架构图、Linux 构建/测试/压测指南、实测性能指标表，以及针对 MCU 岗与 Linux 岗的两套简历项目描述。
