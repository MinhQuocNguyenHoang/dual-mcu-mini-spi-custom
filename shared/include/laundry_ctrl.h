#ifndef LAUNDRY_CTRL_H
#define LAUNDRY_CTRL_H

#include <stdint.h>

#include "spi_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LAUNDRY_MACHINE_COUNT      (2)
#define LAUNDRY_BOOK_HOLD_SEC      (30)  /* Auto-release booking if user doesn't start */
#define LAUNDRY_DEFAULT_WASH_SEC   (15)  /* Short default wash cycle for live demo */
#define LAUNDRY_MIN_WASH_SEC       (5)
#define LAUNDRY_MAX_WASH_SEC       (240)
#define LAUNDRY_EXTEND_STEP_SEC    (10)
#define LAUNDRY_MAX_BUSY_DELAY_MS  (200U)

typedef struct {
    spi_laundry_state_t state;
    uint8_t             rem_sec;
    uint8_t             btn_stable_cnt;
    uint8_t             btn_pressed;
} laundry_machine_t;

typedef struct {
    laundry_machine_t machines[LAUNDRY_MACHINE_COUNT];
    uint8_t           rx_ok_cnt;
    uint8_t           rx_err_cnt;
    uint32_t          last_sec_ms;
    uint32_t          last_btn_ms;
    uint32_t          last_blink_ms;
    uint32_t          last_oled_ms;
    uint8_t           blink_on;
    uint8_t           oled_dirty;
    uint8_t           spi_use_rdy;
    uint8_t           spi_busy_delay_ms;
    uint32_t          rx_overflow_cnt;
} laundry_ctrl_t;

void           laundry_ctrl_init(laundry_ctrl_t *ctx, uint32_t now_ms);
void           laundry_ctrl_tick(laundry_ctrl_t *ctx, uint32_t now_ms);
spi_nack_err_t laundry_ctrl_book(laundry_ctrl_t *ctx, uint8_t machine_id);
spi_nack_err_t laundry_ctrl_cancel(laundry_ctrl_t *ctx, uint8_t machine_id);
spi_nack_err_t laundry_ctrl_start(laundry_ctrl_t *ctx, uint8_t machine_id, uint8_t dur_sec);
spi_nack_err_t laundry_ctrl_extend(laundry_ctrl_t *ctx, uint8_t machine_id, uint8_t add_sec);
spi_nack_err_t laundry_ctrl_reset(laundry_ctrl_t *ctx, uint8_t machine_id);
spi_nack_err_t laundry_ctrl_set_mode(laundry_ctrl_t *ctx, uint8_t use_rdy, uint8_t busy_delay_ms);

#ifdef __cplusplus
}
#endif

#endif /* LAUNDRY_CTRL_H */