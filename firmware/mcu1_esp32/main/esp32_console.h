#ifndef ESP32_CONSOLE_H
#define ESP32_CONSOLE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Optional 1-wire bridge: connect STM32 PA9 (USART1_TX) -> ESP32 GPIO16 (UART2_RX)
 * to view both ESP32 and STM32 logs over ESP32's single USB cable! */
#define ESP32_STM32_BRIDGE_UART_RX_PIN (16)
#define ESP32_STM32_BRIDGE_BAUD        (115200)

typedef void (*esp32_console_cmd_cb_t)(const uint8_t *data, size_t len);

void esp32_console_init(void);
void esp32_console_start_rx(esp32_console_cmd_cb_t on_cmd_cb);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_CONSOLE_H */
