#ifndef EDGELINK_BSP_BOARD_H
#define EDGELINK_BSP_BOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Hardware abstraction callbacks injected into `app_node`.
 * Keeps STM32 application logic 100% decoupled from HAL/StdPeriph so the exact
 * same `app_node.c` compiles both on STM32F103ZET6 (Keil) and Linux PC unit tests.
 */
typedef struct {
    uint32_t (*get_tick_ms)(void);
    size_t (*uart_write)(const uint8_t *data, size_t len);
    size_t (*uart_read)(uint8_t *out, size_t max_len);
    void (*gpio_set)(uint8_t target, uint8_t action);
    uint8_t (*gpio_get_mask)(void);
    void (*read_sensor)(int16_t *temp_c_x100, uint16_t *adc_mv);
    bool (*key0_is_pressed)(void);
} bsp_ops_t;

#ifdef STM32F103xE
/**
 * Initialize STM32F103ZET6 Elite board BSP (UART1 RX ring buffer, LEDs, ADC1 calibration).
 * Call once in CubeMX main.c after MX_USART1_UART_Init() and MX_ADC1_Init().
 */
void bsp_stm32_init(void);

/**
 * Return concrete HAL BSP ops table for passing into app_node_init().
 */
const bsp_ops_t *bsp_stm32_get_ops(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_BSP_BOARD_H */
