#ifndef BSP_LAUNDRY_IO_H
#define BSP_LAUNDRY_IO_H

#include "hal_laundry_io.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Set to 1 if using Common Anode RGB LEDs; 0 for Common Cathode */
#define BSP_RGB_ACTIVE_LOW 1

    /*
     * Blue Pill GPIO mapping (2 washers, avoiding JTAG/USB/BOOT1 pins):
     *   Washer 1: PB12(R), PB13(G), PB14(B), PA8(BTN)
     *   Washer 2: PB5(R), PB8(G), PB9(B), PB15(BTN)
     */
    void bsp_laundry_io_init(void);

    /* Quet luan phien 0.5 ms/kenh cho LED RGB dung chung tro chan 3.3V */
    void bsp_laundry_rgb_mux_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_LAUNDRY_IO_H */
