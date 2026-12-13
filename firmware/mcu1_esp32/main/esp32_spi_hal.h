#ifndef ESP32_SPI_HAL_H
#define ESP32_SPI_HAL_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/* VSPI pins for ESP32-WROOM-32 DevKit v1 */
#define ESP32_SPI_PIN_SCK       (18)
#define ESP32_SPI_PIN_MOSI      (23)
#define ESP32_SPI_PIN_MISO      (19)
#define ESP32_SPI_PIN_CS        (5)
#define ESP32_PIN_SLAVE_RDY     (17)

#define ESP32_SPI_CLOCK_HZ      (250000)
#define ESP32_SPI_CS_SETUP_US   (60U)   /* Hold CS low >= 50 us before first SCK edge */
#define ESP32_SPI_RB_CAPACITY   (128U)  /* Power-of-2 static ring buffer size */

bool esp32_spi_hal_init(TaskHandle_t master_task,
                        uint32_t evt_spi_done_bit,
                        uint32_t evt_slave_rdy_bit);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_SPI_HAL_H */
