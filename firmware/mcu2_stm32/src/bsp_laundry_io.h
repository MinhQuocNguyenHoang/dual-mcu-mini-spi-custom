#ifndef BSP_LAUNDRY_IO_H
#define BSP_LAUNDRY_IO_H

#include "hal_laundry_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set to 1 if using Common Anode RGB LEDs; 0 for Common Cathode */
#define BSP_RGB_ACTIVE_LOW 1

/*
 * Blue Pill GPIO mapping (3 washers, avoiding JTAG/USB/BOOT1 pins):
 *   Washer 1: PA0(R), PA1(G), PA2(B), PA3(BTN)
 *   Washer 2: PB12(R), PB13(G), PB14(B), PB15(BTN)
 *   Washer 3: PB1(R), PB10(G), PB11(B), PB8(BTN)
 */
void bsp_laundry_io_init(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_LAUNDRY_IO_H */
