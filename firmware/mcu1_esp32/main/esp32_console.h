#ifndef ESP32_CONSOLE_H
#define ESP32_CONSOLE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*esp32_console_cmd_cb_t)(const uint8_t *data, size_t len);

void esp32_console_init(void);
void esp32_console_start_rx(esp32_console_cmd_cb_t on_cmd_cb);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_CONSOLE_H */
