#ifndef BSP_I2C_BUS_H
#define BSP_I2C_BUS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Software I2C Open-Drain on PB6 (SCL) & PB7 (SDA) for OLED SSD1306 (0x3C)
 * Trả về: 1 nếu thành công (ACK), 0 nếu lỗi / NACK */
void    bsp_i2c_init(void);
uint8_t bsp_i2c_write(uint8_t addr7, const uint8_t *data, size_t len);
uint8_t bsp_i2c_read(uint8_t addr7, uint8_t *out_data, size_t len);
#ifdef __cplusplus
}
#endif
#endif /* BSP_I2C_BUS_H */