#ifndef BSP_OLED_H
#define BSP_OLED_H
#include <stdint.h>
#include "hal_oled.h"
#ifdef __cplusplus
extern "C" {
#endif
#define OLED_SSD1306_I2C_ADDR (0x3C)
void    bsp_oled_init(void);
uint8_t bsp_oled_is_present(void);
#ifdef __cplusplus
}
#endif
#endif /* BSP_OLED_H */