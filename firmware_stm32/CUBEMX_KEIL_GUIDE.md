# STM32F103ZET6（正点原子精英板）CubeMX + Keil MDK 上板指南

本指南帮助你在 5 分钟内用 **STM32CubeMX + Keil MDK** 生成底层 `Core/` 骨架，并将仓库中已通过 PC 端 ASan 单测的 `common/`、`bsp/` 和 `app/` 代码一键接入烧录。

---

## 一、STM32CubeMX 逐项配置

1. **新建工程**：芯片选择 `STM32F103ZETx`。
2. **SYS / RCC**：
   - `SYS` → `Debug` 选 **Serial Wire**（防锁 SWD 烧录口！）。
   - `RCC` → `High Speed Clock (HSE)` 选 **Crystal/Ceramic Resonator**（外部 8MHz 晶振）。
   - `Clock Configuration`：HSE 8MHz → PLL ×9 → `SYSCLK = 72 MHz`、`APB1 = 36 MHz`、`APB2 = 72 MHz`、`ADC Prescaler = /6 (12 MHz)`。
3. **GPIO（对照精英板丝印/原理图）**：
   - `PB5`（LED0）：`GPIO_Output`，初始电平 `High`（熄灭），推挽输出。
   - `PE5`（LED1）：`GPIO_Output`，初始电平 `High`（熄灭），推挽输出。
   - `PB8`（BEEP）：`GPIO_Output`，初始电平 `Low`（静音），推挽输出。
   - `PE4`（KEY0）：`GPIO_Input`，上拉（`Pull-up`）。
4. **USART1（板载 CH340 USB 转串口）**：
   - `Mode`：`Asynchronous`（自动分配 `PA9=TX`, `PA10=RX`）。
   - `Parameter Settings`：`115200 Bits/s`，`8 Bits`，`None`，`1 Stop Bit`。
   - `NVIC Settings`：勾选 **USART1 global interrupt**（必须开启！用于单字节中断写 `ring_buffer`）。
5. **ADC1（片内温度传感器）**：
   - 勾选 **Temperature Sensor Channel**。
   - `Parameter Settings` → `Rank 1` → `Sampling Time` 选 **239.5 Cycles**（12MHz 下约 19.96μs，满足数据手册 ≥17.1μs 要求）。
6. **Project Manager**：
   - `Project Location`：`h:\my_ask\edge-telemetry-gateway\firmware_stm32`
   - `Project Name`：`edgelink_f103`
   - `Toolchain / IDE`：`MDK-ARM`（V5）
   - `Code Generator`：勾选 `Generate peripheral initialization as a pair of '.c/.h' files per peripheral`。
   - 点击 **GENERATE CODE**。

---

## 二、Keil MDK 接入仓库代码（共 3 步）

### 1. 添加源文件分组
在 Keil 工程中新建 3 个 Group，添加对应 `.c` 文件（**零拷贝直接引用仓库源码**）：
- `EdgeLink_Common`：
  - `common/src/ring_buffer.c`
  - `common/src/crc16.c`
  - `common/src/proto.c`
- `EdgeLink_BSP`：
  - `firmware_stm32/bsp/bsp_stm32f1_hal.c`
- `EdgeLink_App`：
  - `firmware_stm32/app/app_node.c`

### 2. 配置头文件搜索路径与 C99
打开 `Options for Target (魔术棒)` → `C/C++`：
- 勾选 **C99 Mode**（若使用 AC6 选 `gnu99` 或 `c99`）。
- 确认 `Define` 中已有 `STM32F103xE`（CubeMX 默认自带）。
- `Include Paths` 追加以下 3 条相对路径（假设工程 `.uvprojx` 在 `firmware_stm32/edgelink_f103/MDK-ARM/`）：
  - `../../../common/include`
  - `../../bsp`
  - `../../app`

### 3. 在 CubeMX 生成的 `Core/Src/main.c` 中加入 5 行胶水代码

```c
/* USER CODE BEGIN Includes */
#include "bsp_board.h"
#include "app_node.h"
/* USER CODE END Includes */

/* USER CODE BEGIN PV */
static app_node_t g_node;
/* USER CODE END PV */

  /* 在 MX_ADC1_Init() 和 MX_USART1_UART_Init() 之后：*/
  /* USER CODE BEGIN 2 */
  bsp_stm32_init();
  app_node_init(&g_node, 1U, bsp_stm32_get_ops());
  /* USER CODE END 2 */

  /* USER CODE BEGIN WHILE */
  while (1)
  {
    app_node_poll(&g_node);
    /* USER CODE END WHILE */
```

编译确保 **0 Error / 0 Warning**，烧录至 STM32 精英板即可看到 `LED1` 每 3 秒闪烁一次（心跳指示）。

---

## 三、USB 串口接入 WSL2 / Linux 网关实机联调

### 情况 1：在 VMware / VirtualBox Linux 虚拟机中
- 直接将 CH340 USB 串口设备连接到虚拟机，Linux 下会生成 `/dev/ttyUSB0`。
- 运行网关：
  ```bash
  sudo chmod 666 /dev/ttyUSB0
  ./build/gateway_linux/edgelink_gateway --serial /dev/ttyUSB0 --baud 115200 --port 9000
  ```

### 情况 2：在 Windows + WSL2 中
1. 在 Windows 管理员 PowerShell 安装并透传 USB 设备（[usbipd-win](https://github.com/dorssel/usbipd-win)）：
   ```powershell
   usbipd list
   usbipd bind --busid <CH340的BUSID>
   usbipd attach --wsl X5-Compile --busid <CH340的BUSID>
   ```
2. 切到 WSL2，确认 `ls /dev/ttyUSB0` 出现后，运行：
   ```bash
   sudo chmod 666 /dev/ttyUSB0
   ./build/gateway_linux/edgelink_gateway --serial /dev/ttyUSB0 --baud 115200 --port 9000
   ```
3. 在网关 CLI 输入：
   - `list` → 看到 `DEV_ID=1, LINK=serial, STATUS=ONLINE`
   - `history 1 5` → 查看精英板实时片内温度与 ADC 电压
   - `led 1 on` → 精英板 `LED0`（PB5）立刻点亮并返回 `ACK=0`
   - `led 1 on beep` → 蜂鸣器响起，按下板载 `KEY0`（PE4）立刻消警并触发一次立即上报！
   - `set-interval 1 500` → 采样周期动态调整为 500ms
