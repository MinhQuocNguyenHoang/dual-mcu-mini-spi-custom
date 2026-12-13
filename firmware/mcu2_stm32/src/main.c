#include <stddef.h>
#include <stdint.h>
#include "stm32f1xx.h"
#include "bsp_rcc_systick.h"
#include "hal_time.h"
#include "bsp_spi_slave.h"
#include "bsp_laundry_io.h"
#include "spi_proto.h"
#include "laundry_ctrl.h"
#include "slave_handler.h"
#include "bsp_oled.h"
/* Đặt = 0 để chạy thực tế với nút nhấn, LED RGB và ESP32-WROOM-32.
 * Đặt = 1 chỉ khi chạy lại bài test loopback SPI2 Master <-> SPI1 Slave. */
#define ENABLE_SPI2_MASTER_TEST 0
#define PIN(n) (1UL << (n))
#define IO_BTN_SCAN_MS 10
#define IO_BTN_DEBOUNCE_TICKS 5   /* 5 x 10 ms = 50 ms on dinh lien tuc */
#define IO_BTN_LOCKOUT_MS 450     /* Khoa nhan nham 450 ms sau moi lan doi trang thai */
#define IO_BLINK_TICK_MS 500
laundry_ctrl_t g_laundry_ctx;
slave_handler_t g_slave_handler;
#if (ENABLE_SPI2_MASTER_TEST == 0)
static spi_laundry_state_t s_prev_state[LAUNDRY_MACHINE_COUNT];
static uint32_t s_btn_lockout_start[LAUNDRY_MACHINE_COUNT];
static uint8_t s_btn_lockout_active[LAUNDRY_MACHINE_COUNT];

static void app_io_tick(uint32_t now_ms)
{
    uint8_t i;

    /* Phat hien chuyen trang thai (timer/BLE/button) de bat cua so chong nhay coc 450 ms */
    for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        if (g_laundry_ctx.machines[i].state != s_prev_state[i])
        {
            s_prev_state[i] = g_laundry_ctx.machines[i].state;
            s_btn_lockout_start[i] = now_ms;
            s_btn_lockout_active[i] = 1;
            g_laundry_ctx.machines[i].btn_stable_cnt = 0;
        }
        if ((s_btn_lockout_active[i] != 0) &&
            ((uint32_t)(now_ms - s_btn_lockout_start[i]) >= IO_BTN_LOCKOUT_MS))
        {
            s_btn_lockout_active[i] = 0;
        }
    }

    /* Quet nut nhan chong doi moi 10 ms (xac nhan sau 5 mau lien tiep = 50 ms) */
    if ((uint32_t)(now_ms - g_laundry_ctx.last_btn_ms) >= IO_BTN_SCAN_MS)
    {
        g_laundry_ctx.last_btn_ms = now_ms;
        for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            uint8_t raw_pressed = hal_laundry_read_button(i);
            uint8_t prev_pressed = g_laundry_ctx.machines[i].btn_pressed;
            if (raw_pressed != prev_pressed)
            {
                g_laundry_ctx.machines[i].btn_stable_cnt++;
                if (g_laundry_ctx.machines[i].btn_stable_cnt >= IO_BTN_DEBOUNCE_TICKS)
                {
                    g_laundry_ctx.machines[i].btn_pressed = raw_pressed;
                    g_laundry_ctx.machines[i].btn_stable_cnt = 0;
                    if ((raw_pressed != 0) && (s_btn_lockout_active[i] == 0))
                    {
                        uint8_t id = (uint8_t)(i + 1);
                        if (g_laundry_ctx.machines[i].state == LAUNDRY_ST_IDLE)
                        {
                            (void)laundry_ctrl_book(&g_laundry_ctx, id);
                        }
                        else if (g_laundry_ctx.machines[i].state == LAUNDRY_ST_BOOKED)
                        {
                            (void)laundry_ctrl_start(&g_laundry_ctx, id, 0);
                        }
                        else if (g_laundry_ctx.machines[i].state == LAUNDRY_ST_DONE)
                        {
                            (void)laundry_ctrl_reset(&g_laundry_ctx, id);
                        }
                        s_prev_state[i] = g_laundry_ctx.machines[i].state;
                        s_btn_lockout_start[i] = now_ms;
                        s_btn_lockout_active[i] = 1;
                    }
                }
            }
            else
            {
                g_laundry_ctx.machines[i].btn_stable_cnt = 0;
            }
        }
    }
    /*Nháy LED heartbeat PB2 trên STM32 mỗi 500 ms*/
    if ((uint32_t)(now_ms - g_laundry_ctx.last_blink_ms) >= IO_BLINK_TICK_MS)
    {
        g_laundry_ctx.last_blink_ms = now_ms;
        g_laundry_ctx.blink_on = (g_laundry_ctx.blink_on == 0) ? 1 : 0;
        hal_laundry_set_heartbeat(g_laundry_ctx.blink_on);
    }

    /*Đồng bộ màu 3 cụm LED RGB theo trạng thái hiện tại */
    for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        switch (g_laundry_ctx.machines[i].state)
        {
        case LAUNDRY_ST_IDLE:
            hal_laundry_set_rgb(i, 0, 1, 0); /* Xanh lá */
            break;
        case LAUNDRY_ST_BOOKED:
            hal_laundry_set_rgb(i, 1, 0, 0); /* Đỏ */
            break;
        case LAUNDRY_ST_WASHING:
            hal_laundry_set_rgb(i, 0, 0, 1); /* Xanh dương */
            break;
        case LAUNDRY_ST_DONE:
            hal_laundry_set_rgb(i, 0, g_laundry_ctx.blink_on, 0); /* Chớp xanh lá */
            break;
        default:
            hal_laundry_set_rgb(i, 0, 0, 0);
            break;
        }
    }
}
#endif
static void app_poll_once(void)
{
    uint8_t rx_byte;
    uint8_t tx_loaded = 0;
    uint32_t now_ms;
    while (bsp_spi_slave_rx_pop(&rx_byte) != 0)
    {
        if (slave_handler_feed(&g_slave_handler, rx_byte) != 0)
        {
            bsp_spi_slave_tx_load(slave_handler_resp(&g_slave_handler), SLAVE_RESP_LEN);
            tx_loaded = 1;
        }
    }
    if (bsp_spi_slave_frame_done() != 0)
    {
        if (tx_loaded == 0)
        {
            bsp_slave_rdy_set(0);
        }
        slave_handler_abort(&g_slave_handler);
    }
    now_ms = hal_time_get_ms();
    laundry_ctrl_tick(&g_laundry_ctx, now_ms);
#if (ENABLE_SPI2_MASTER_TEST == 0)
    app_io_tick(now_ms);
    if ((g_laundry_ctx.oled_dirty != 0) ||
        ((uint32_t)(now_ms - g_laundry_ctx.last_oled_ms) >= 250))
    {
        hal_oled_view_t view;
        uint8_t i;
        g_laundry_ctx.last_oled_ms = now_ms;
        g_laundry_ctx.oled_dirty = 0;
        for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            view.state[i] = (uint8_t)g_laundry_ctx.machines[i].state;
            view.rem_sec[i] = g_laundry_ctx.machines[i].rem_sec;
        }
        view.rx_ok_cnt = g_slave_handler.rx_ok;
        view.rx_err_cnt = g_slave_handler.rx_err;
        hal_oled_render_laundry(&view);
    }
#endif
}
int main(void)
{
    bsp_clock_init();
    bsp_systick_init();
#if (ENABLE_SPI2_MASTER_TEST == 0)
    bsp_laundry_io_init();
    bsp_oled_init();
#endif
    laundry_ctrl_init(&g_laundry_ctx, hal_time_get_ms());
    slave_handler_init(&g_slave_handler, &g_laundry_ctx);
    bsp_spi_slave_init();
    while (1)
    {
        app_poll_once();
    }
}