#ifndef HAL_OLED_H
#define HAL_OLED_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SSD1306 128x64 status view for 2 washing machines (PB6/PB7, 0x3C) */
typedef struct {
    uint8_t state[2];
    uint8_t rem_sec[2];
    uint8_t rx_ok_cnt;
    uint8_t rx_err_cnt;
    uint8_t spi_use_rdy;
    uint8_t spi_busy_delay_ms;
} hal_oled_view_t;

void hal_oled_show_splash(void);
void hal_oled_render_laundry(const hal_oled_view_t *view);

#ifdef __cplusplus
}
#endif

#endif /* HAL_OLED_H */
