# TODO：EdgeLink V2 进阶演进计划

> 本清单用于沉淀 V1（MVP）跑通后再逐步叠加的硬核面试加分项。**V1 未全部验收通过前，严禁提前开发以下功能。**

---

## V2.1 STM32 端平滑迁移至 FreeRTOS（核心加分项）
- [ ] 在保持 `common/` 与 `app/` 核心逻辑基本不变的前提下，引入 FreeRTOS。
- [ ] 拆分 3 个核心任务：
  - `task_sensor`：定时采集传感器并通过 `xQueue` 发送给通信任务；
  - `task_comm`：串口 DMA+空闲中断触发二值信号量唤醒解析，处理收发与 ACK；
  - `task_monitor`：喂独立看门狗（IWDG）、定期打印各任务栈高水位（`uxTaskGetStackHighWaterMark`）。
- [ ] 总结演进对比（裸机前后台 vs FreeRTOS 实时性与解耦收益），写入 `README.md`。

## V2.2 真机 Bootloader + 串口分片 OTA 固件升级（面试大杀器）
- [ ] 规划 STM32F103ZET6（512KB Flash）分区表：
  - Bootloader（0x08000000，32KB）
  - App 分区（0x08008000，256KB+）
  - 元数据标志区（记录版本号、固件长度、CRC32、升级状态与启动失败计数）
- [ ] 配合板载 `W25Q128` 外部 SPI Flash 暂存新固件分片。
- [ ] 扩展协议命令字：`CMD_OTA_START` / `CMD_OTA_DATA` / `CMD_OTA_END`，支持超时重传、断点续传、CRC32 整包校验。
- [ ] 实现 Bootloader 校验跳转 + 看门狗防变砖（新固件首次启动未在规定时间内确认成功则自动回滚旧固件）。
- [ ] 在 Linux 网关新增 `ota <dev_id> <firmware.bin>` 命令，实时显示升级进度百分比。

## V2.3 W25Q128 断网本地缓存与断点补传
- [ ] 在板载 W25Q128 上设计简易环形日志存储区（带扇区擦除与掉电保护）。
- [ ] 网关失联（连续心跳无应答）时，STM32 将遥测数据写入 W25Q128；重连后按时间顺序自动补传历史数据。

## V2.4 Linux 网关工程化增强
- [ ] 增加分级异步日志模块（`DEBUG/INFO/WARN/ERROR`），支持 CLI 动态调整日志级别。
- [ ] 增加配置热加载（配置文件 `gateway.conf` 指定串口路径、波特率、TCP 端口、超时时间）。
- [ ] 增加 `systemd` 服务脚本与 Valgrind 长时间稳定性压测报告。
