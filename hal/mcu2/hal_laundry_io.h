#ifndef HAL_LAUNDRY_IO_H
#define HAL_LAUNDRY_IO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HAL_LAUNDRY_MACHINE_COUNT (3)

/* Set RGB LED output for machine index 0..2 (1 = color channel ON, 0 = OFF) */
void hal_laundry_set_rgb(uint8_t machine_idx, uint8_t r, uint8_t g, uint8_t b);

/* Read physical button level for machine index 0..2 (1 = pressed / active low, 0 = released) */
uint8_t hal_laundry_read_button(uint8_t machine_idx);

/* Optional heartbeat LED on WeAct Blue Pill PB2 (1 = ON, 0 = OFF) */
void hal_laundry_set_heartbeat(uint8_t on);

#ifdef __cplusplus
}
#endif

#endif /* HAL_LAUNDRY_IO_H */