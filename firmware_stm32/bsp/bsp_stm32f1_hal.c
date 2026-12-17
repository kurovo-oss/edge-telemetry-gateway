/**
 * @file bsp_stm32f1_hal.c
 * @brief STM32F103ZET6 (ALIENTEK Elite Board) BSP based on STM32CubeMX HAL.
 *
 * Pinout (verify against your ALIENTEK Elite board silkscreen/schematic):
 *   - USART1 : PA9(TX), PA10(RX), 115200 8N1 (via onboard CH340 USB-Serial)
 *   - ADC1   : Channel 16 (Internal Temperature Sensor, 12-bit, >=17.1us sample time)
 *   - LED0   : PB5  (Active LOW)
 *   - LED1   : PE5  (Active LOW)
 *   - BEEP   : PB8  (Active HIGH)
 *   - KEY0   : PE4  (Input Pull-Up, Active LOW)
 *
 * Each HAL section includes side-by-side StdPeriph (标准库) equivalence notes
 * so you can compare and master both libraries.
 */

#ifdef STM32F103xE

#include "bsp_board.h"

#include "main.h"
#include "proto.h"
#include "ring_buffer.h"

/* CubeMX generated peripheral handles (from usart.c / adc.c or main.c) */
extern UART_HandleTypeDef huart1;
extern ADC_HandleTypeDef hadc1;

#ifndef BSP_LED0_PORT
#define BSP_LED0_PORT GPIOB
#define BSP_LED0_PIN  GPIO_PIN_5
#endif

#ifndef BSP_LED1_PORT
#define BSP_LED1_PORT GPIOE
#define BSP_LED1_PIN  GPIO_PIN_5
#endif

#ifndef BSP_BEEP_PORT
#define BSP_BEEP_PORT GPIOB
#define BSP_BEEP_PIN  GPIO_PIN_8
#endif

#ifndef BSP_KEY0_PORT
#define BSP_KEY0_PORT GPIOE
#define BSP_KEY0_PIN  GPIO_PIN_4
#endif

#define BSP_UART_RX_BUF_SIZE 512U

static uint8_t s_uart_rx_storage[BSP_UART_RX_BUF_SIZE];
static ring_buffer_t s_uart_rx_rb;
static uint8_t s_uart_rx_byte = 0U;
static uint8_t s_gpio_mask = 0U;

static void apply_gpio_outputs(void) {
    /*
     * HAL vs StdPeriph 对照:
     *   HAL      : HAL_GPIO_WritePin(GPIOB, GPIO_PIN_5, GPIO_PIN_RESET);
     *   标准库   : GPIO_ResetBits(GPIOB, GPIO_Pin_5); / GPIO_SetBits(...);
     * LED0/LED1 为低电平点亮 (Active LOW)，BEEP 为高电平发声 (Active HIGH)。
     */
    bool led0_on = (s_gpio_mask & (1U << PROTO_GPIO_LED0)) != 0U;
    bool led1_on = (s_gpio_mask & (1U << PROTO_GPIO_LED1)) != 0U;
    bool beep_on = (s_gpio_mask & (1U << PROTO_GPIO_BEEP)) != 0U;

    HAL_GPIO_WritePin(BSP_LED0_PORT, BSP_LED0_PIN, led0_on ? GPIO_PIN_RESET : GPIO_PIN_SET);
    HAL_GPIO_WritePin(BSP_LED1_PORT, BSP_LED1_PIN, led1_on ? GPIO_PIN_RESET : GPIO_PIN_SET);
    HAL_GPIO_WritePin(BSP_BEEP_PORT, BSP_BEEP_PIN, beep_on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static uint32_t bsp_get_tick_ms(void) {
    /*
     * HAL vs StdPeriph 对照:
     *   HAL      : HAL_GetTick() (SysTick 1ms 中断自增 uwTick)
     *   标准库   : 在 SysTick_Handler() 中自增全局 volatile uint32_t g_tick_ms
     */
    return HAL_GetTick();
}

static size_t bsp_uart_write(const uint8_t *data, size_t len) {
    if ((data == NULL) || (len == 0U)) {
        return 0U;
    }
    /*
     * HAL vs StdPeriph 对照:
     *   HAL      : HAL_UART_Transmit(&huart1, (uint8_t *)data, len, 100);
     *   标准库   : 轮询 USART_GetFlagStatus(USART1, USART_FLAG_TXE) 后 USART_SendData()
     */
    if (HAL_UART_Transmit(&huart1, (uint8_t *)(uintptr_t)data, (uint16_t)len, 100U) == HAL_OK) {
        return len;
    }
    return 0U;
}

static size_t bsp_uart_read(uint8_t *out, size_t max_len) {
    /* Lock-free SPSC read: ISR writes head, main loop reads tail */
    return rb_read(&s_uart_rx_rb, out, max_len);
}

static void bsp_gpio_set(uint8_t target, uint8_t action) {
    if (target > PROTO_GPIO_BEEP) {
        return;
    }
    uint8_t bit = (uint8_t)(1U << target);
    if (action == PROTO_GPIO_OFF) {
        s_gpio_mask = (uint8_t)(s_gpio_mask & (uint8_t)(~bit));
    } else if (action == PROTO_GPIO_ON) {
        s_gpio_mask = (uint8_t)(s_gpio_mask | bit);
    } else if (action == PROTO_GPIO_TOGGLE) {
        s_gpio_mask = (uint8_t)(s_gpio_mask ^ bit);
    }
    apply_gpio_outputs();
}

static uint8_t bsp_gpio_get_mask(void) {
    return s_gpio_mask;
}

static void bsp_read_sensor(int16_t *temp_c_x100, uint16_t *adc_mv) {
    /*
     * STM32F103 片内温度传感器 (ADC1_IN16) 换算 (RM0008):
     *   V_sense(mV) = raw * 3300 / 4095
     *   T(C)        = (1430 - V_sense) / 4.3 + 25.0
     * 纯定点整数实现 (零浮点开销):
     *   temp_c_x100 = (1430 - V_sense) * 1000 / 43 + 2500
     *
     * HAL vs StdPeriph 对照:
     *   HAL      : HAL_ADC_Start -> HAL_ADC_PollForConversion -> HAL_ADC_GetValue
     *   标准库   : ADC_SoftwareStartConvCmd -> 等待 ADC_FLAG_EOC -> ADC_GetConversionValue
     */
    uint32_t sum = 0U;
    const uint32_t samples = 4U;

    for (uint32_t i = 0U; i < samples; ++i) {
        (void)HAL_ADC_Start(&hadc1);
        if (HAL_ADC_PollForConversion(&hadc1, 20U) == HAL_OK) {
            sum += HAL_ADC_GetValue(&hadc1);
        }
        (void)HAL_ADC_Stop(&hadc1);
    }

    uint32_t raw = sum / samples;
    uint32_t mv = (raw * 3300U) / 4095U;
    int32_t temp = (((1430 - (int32_t)mv) * 1000) / 43) + 2500;

    if (adc_mv != NULL) {
        *adc_mv = (uint16_t)mv;
    }
    if (temp_c_x100 != NULL) {
        *temp_c_x100 = (int16_t)temp;
    }
}

static bool bsp_key0_is_pressed(void) {
    /* KEY0 (PE4) is pulled up internally; pressed == LOW */
    return HAL_GPIO_ReadPin(BSP_KEY0_PORT, BSP_KEY0_PIN) == GPIO_PIN_RESET;
}

static const bsp_ops_t s_stm32_ops = {
    .get_tick_ms = bsp_get_tick_ms,
    .uart_write = bsp_uart_write,
    .uart_read = bsp_uart_read,
    .gpio_set = bsp_gpio_set,
    .gpio_get_mask = bsp_gpio_get_mask,
    .read_sensor = bsp_read_sensor,
    .key0_is_pressed = bsp_key0_is_pressed
};

void bsp_stm32_init(void) {
    (void)rb_init(&s_uart_rx_rb, s_uart_rx_storage, sizeof(s_uart_rx_storage));
    s_gpio_mask = 0U;
    apply_gpio_outputs();

    /* Self-calibrate ADC1 on STM32F1 for better temperature accuracy */
    (void)HAL_ADCEx_Calibration_Start(&hadc1);

    /*
     * Arm USART1 single-byte interrupt reception.
     * 标准库对照: USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);
     */
    (void)HAL_UART_Receive_IT(&huart1, &s_uart_rx_byte, 1U);
}

const bsp_ops_t *bsp_stm32_get_ops(void) {
    return &s_stm32_ops;
}

/* HAL UART RX complete ISR callback: push byte into SPSC ring buffer and re-arm */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
    if (huart->Instance == USART1) {
        (void)rb_push_byte(&s_uart_rx_rb, s_uart_rx_byte);
        (void)HAL_UART_Receive_IT(&huart1, &s_uart_rx_byte, 1U);
    }
}

/* Recover automatically from UART Overrun/Noise/Framing errors so RX never stalls */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart) {
    if (huart->Instance == USART1) {
        __HAL_UART_CLEAR_OREFLAG(huart);
        __HAL_UART_CLEAR_NEFLAG(huart);
        __HAL_UART_CLEAR_FEFLAG(huart);
        (void)HAL_UART_Receive_IT(&huart1, &s_uart_rx_byte, 1U);
    }
}

#endif /* STM32F103xE */
