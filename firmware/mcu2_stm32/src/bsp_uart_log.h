#ifndef BSP_UART_LOG_H
#define BSP_UART_LOG_H
#include "hal_uart_log.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Khoi tao USART1 TX tren PA9 (115200 bps, 8N1) cho PC Console 2 */
void bsp_uart_log_init(void);
uint8_t bsp_uart_log_send_char(uint8_t data);
void bsp_uart_log_send_string(const char *str);
uint8_t bsp_uart_log_read_char(uint8_t *p_data);
#ifdef __cplusplus
}
#endif
#endif /* BSP_UART_LOG_H */
