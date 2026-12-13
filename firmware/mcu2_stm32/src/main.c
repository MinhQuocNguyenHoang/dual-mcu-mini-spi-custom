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
#include "bsp_uart_log.h"
/* Đặt = 0 để chạy thực tế với nút nhấn, LED RGB và ESP32-WROOM-32.
 * Đặt = 1 chỉ khi chạy lại bài test loopback SPI2 Master <-> SPI1 Slave. */
#define ENABLE_SPI2_MASTER_TEST 0
#define PIN(n)                  (1UL << (n))
#define IO_BTN_SCAN_MS          20
#define IO_BTN_DEBOUNCE_TICKS   3
#define IO_BLINK_TICK_MS        500
laundry_ctrl_t  g_laundry_ctx;
slave_handler_t g_slave_handler;

/* Lightweight zero-heap UART log builder (no printf/snprintf needed on bare-metal) */
typedef struct
{
    char    buf[176];
    uint8_t len;
} log_buf_t;

static void lb_reset(log_buf_t *lb)
{
    lb->len    = 0U;
    lb->buf[0] = '\0';
}

static void lb_putc(log_buf_t *lb, char c)
{
    if (lb->len < (sizeof(lb->buf) - 1U))
    {
        lb->buf[lb->len++] = c;
        lb->buf[lb->len]   = '\0';
    }
}

static void lb_puts(log_buf_t *lb, const char *s)
{
    if (s == NULL)
    {
        return;
    }
    while (*s != '\0')
    {
        lb_putc(lb, *s++);
    }
}

static void lb_put_u32(log_buf_t *lb, uint32_t v)
{
    char    tmp[12];
    uint8_t n = 0U;
    if (v == 0U)
    {
        lb_putc(lb, '0');
        return;
    }
    while (v > 0U)
    {
        tmp[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (n > 0U)
    {
        lb_putc(lb, tmp[--n]);
    }
}

static void lb_put_hex8(log_buf_t *lb, uint8_t b)
{
    static const char hex[] = "0123456789ABCDEF";
    lb_putc(lb, hex[(b >> 4) & 0x0FU]);
    lb_putc(lb, hex[b & 0x0FU]);
}

static void lb_put_hex16(log_buf_t *lb, uint16_t w)
{
    lb_put_hex8(lb, (uint8_t)(w >> 8));
    lb_put_hex8(lb, (uint8_t)(w & 0xFFU));
}

static void lb_put_ts(log_buf_t *lb, uint32_t now_ms, const char *tag)
{
    lb_reset(lb);
    lb_putc(lb, '[');
    lb_put_u32(lb, now_ms);
    lb_puts(lb, "ms][");
    lb_puts(lb, tag);
    lb_puts(lb, "] ");
}

static void stm32_log_spi_transaction(uint32_t now_ms,
                                      uint8_t noise_bytes,
                                      uint8_t was_idemp_dup)
{
    log_buf_t      lb;
    const uint8_t *req      = g_slave_handler.frame;
    uint8_t        req_len  = g_slave_handler.frame_idx;
    const uint8_t *resp     = g_slave_handler.resp;
    uint8_t        ver      = (uint8_t)((req[1] >> 4) & 0x0FU);
    uint8_t        seq      = req[2];
    uint8_t        cmd      = req[3];
    uint8_t        plen     = req[4];
    uint16_t       rx_crc   = (uint16_t)(((uint16_t)req[5U + plen] << 8) | req[6U + plen]);
    uint16_t       calc_crc = spi_proto_crc16(req, (size_t)(5U + plen));
    uint8_t        i;

    /* Line 1: Raw RX frame received from SPI1 RX RingBuffer on STM32 */
    lb_put_ts(&lb, now_ms, "SPI_RX_HEX");
    lb_putc(&lb, '(');
    lb_put_u32(&lb, req_len);
    lb_puts(&lb, "B): ");
    for (i = 0U; (i < req_len) && (i < SLAVE_REQ_MAX_LEN); i++)
    {
        if (i > 0U)
        {
            lb_putc(&lb, ' ');
        }
        lb_put_hex8(&lb, req[i]);
    }
    hal_uart_log(lb.buf);

    /* Line 2: STM32 Slave protocol decode + CRC-16 verification + FSM result */
    lb_put_ts(&lb, now_ms, "SPI_SLAVE");
    if (noise_bytes > 0U)
    {
        lb_puts(&lb, "RESYNC(+");
        lb_put_u32(&lb, noise_bytes);
        lb_puts(&lb, "B) ");
    }
    lb_puts(&lb, "SOF=0xA5 VER=");
    lb_put_u32(&lb, ver);
    lb_puts(&lb, " SEQ=");
    lb_put_u32(&lb, seq);
    lb_puts(&lb, " CMD=");
    lb_puts(&lb, spi_cmd_str((spi_cmd_t)cmd));
    lb_puts(&lb, " LEN=");
    lb_put_u32(&lb, plen);
    lb_puts(&lb, " CRC_RX=0x");
    lb_put_hex16(&lb, rx_crc);
    lb_puts(&lb, " CALC=0x");
    lb_put_hex16(&lb, calc_crc);
    lb_puts(&lb, (rx_crc == calc_crc) ? " [CRC_OK]" : " [BAD_CRC!]");
    hal_uart_log(lb.buf);

    /* Line 3: Idempotency / ACK / NACK + 16-byte MISO frame preloaded into SPI1->DR */
    if (was_idemp_dup != 0U)
    {
        lb_put_ts(&lb, now_ms, "IDEMP");
        lb_puts(&lb, "DUP SEQ=");
        lb_put_u32(&lb, seq);
        lb_puts(&lb, " -> REPLAY CACHED RESPONSE (no re-execution)");
        hal_uart_log(lb.buf);
    }
    else if ((resp[1] & 0x0FU) == (uint8_t)SPI_FRAME_NACK)
    {
        lb_put_ts(&lb, now_ms, "FSM_OUT");
        lb_puts(&lb, "TX_NACK(");
        lb_puts(&lb, spi_nack_err_str((spi_nack_err_t)resp[5]));
        lb_puts(&lb, ") | OK=");
        lb_put_u32(&lb, g_slave_handler.rx_ok);
        lb_puts(&lb, " ERR=");
        lb_put_u32(&lb, g_slave_handler.rx_err);
        hal_uart_log(lb.buf);
    }
    else
    {
        lb_put_ts(&lb, now_ms, "FSM_OUT");
        lb_puts(&lb, "TX_ACK | M1=");
        lb_puts(&lb, spi_laundry_state_str((uint8_t)g_laundry_ctx.machines[0].state));
        lb_putc(&lb, '(');
        lb_put_u32(&lb, g_laundry_ctx.machines[0].rem_sec);
        lb_puts(&lb, "s) M2=");
        lb_puts(&lb, spi_laundry_state_str((uint8_t)g_laundry_ctx.machines[1].state));
        lb_putc(&lb, '(');
        lb_put_u32(&lb, g_laundry_ctx.machines[1].rem_sec);
        lb_puts(&lb, "s) | OK=");
        lb_put_u32(&lb, g_slave_handler.rx_ok);
        lb_puts(&lb, " ERR=");
        lb_put_u32(&lb, g_slave_handler.rx_err);
        hal_uart_log(lb.buf);
    }

    lb_put_ts(&lb, now_ms, "SPI_TX_HEX");
    lb_puts(&lb, "(16B): ");
    for (i = 0U; i < SLAVE_RESP_LEN; i++)
    {
        if (i > 0U)
        {
            lb_putc(&lb, ' ');
        }
        lb_put_hex8(&lb, resp[i]);
    }
    hal_uart_log(lb.buf);
}
#if (ENABLE_SPI2_MASTER_TEST == 0)
static void app_io_tick(uint32_t now_ms)
{
    uint8_t i;
    /*Quét nút nhấn chống dội mỗi 20 ms (xác nhận sau 3 mẫu = 60 ms)*/
    if ((uint32_t)(now_ms - g_laundry_ctx.last_btn_ms) >= IO_BTN_SCAN_MS)
    {
        g_laundry_ctx.last_btn_ms = now_ms;
        for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            uint8_t raw_pressed  = hal_laundry_read_button(i);
            uint8_t prev_pressed = g_laundry_ctx.machines[i].btn_pressed;
            if (raw_pressed != prev_pressed)
            {
                g_laundry_ctx.machines[i].btn_stable_cnt++;
                if (g_laundry_ctx.machines[i].btn_stable_cnt >= IO_BTN_DEBOUNCE_TICKS)
                {
                    g_laundry_ctx.machines[i].btn_pressed    = raw_pressed;
                    g_laundry_ctx.machines[i].btn_stable_cnt = 0;
                    if (raw_pressed != 0)
                    {
                        log_buf_t lb;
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
                        lb_put_ts(&lb, now_ms, "BTN");
                        lb_putc(&lb, 'M');
                        lb_put_u32(&lb, id);
                        lb_puts(&lb, " pressed -> ");
                        lb_puts(&lb, spi_laundry_state_str((uint8_t)g_laundry_ctx.machines[i].state));
                        lb_putc(&lb, '(');
                        lb_put_u32(&lb, g_laundry_ctx.machines[i].rem_sec);
                        lb_puts(&lb, "s)");
                        hal_uart_log(lb.buf);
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
        g_laundry_ctx.blink_on      = (g_laundry_ctx.blink_on == 0) ? 1 : 0;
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
            hal_laundry_set_rgb(i, 1, 1, 0); /* Vàng */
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
    static uint8_t s_noise_cnt = 0U;
    uint8_t        rx_byte;
    uint8_t        tx_loaded = 0;
    uint32_t       now_ms;
    uint8_t        prev_st[LAUNDRY_MACHINE_COUNT];
    uint8_t        i;

    while (bsp_spi_slave_rx_pop(&rx_byte) != 0)
    {
        uint8_t prev_ok   = g_slave_handler.rx_ok;
        uint8_t prev_err  = g_slave_handler.rx_err;
        uint8_t prev_has  = g_slave_handler.has_last_seq;
        uint8_t prev_last = g_slave_handler.last_seq;

        if ((g_slave_handler.state == SLAVE_ST_WAIT_SOF) && (rx_byte != SPI_PROTO_SOF))
        {
            if (s_noise_cnt < 250U)
            {
                s_noise_cnt++;
            }
        }

        if (slave_handler_feed(&g_slave_handler, rx_byte) != 0)
        {
            uint8_t noise_seen = s_noise_cnt;
            uint8_t is_dup = ((prev_has != 0U) &&
                              (g_slave_handler.frame[2] == prev_last) &&
                              (g_slave_handler.rx_ok == prev_ok) &&
                              (g_slave_handler.rx_err == prev_err)) ? 1U : 0U;
            s_noise_cnt = 0U;

            /* Load SPI response & assert SLAVE_RDY immediately before UART logging */
            bsp_spi_slave_tx_load(slave_handler_resp(&g_slave_handler), SLAVE_RESP_LEN);
            tx_loaded = 1;
            stm32_log_spi_transaction(hal_time_get_ms(), noise_seen, is_dup);
        }
    }
    if (bsp_spi_slave_frame_done() != 0)
    {
        if (tx_loaded == 0)
        {
            bsp_slave_rdy_set(0);
        }
        s_noise_cnt = 0U;
        slave_handler_abort(&g_slave_handler);
    }
    now_ms = hal_time_get_ms();
    for (i = 0U; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        prev_st[i] = (uint8_t)g_laundry_ctx.machines[i].state;
    }
    laundry_ctrl_tick(&g_laundry_ctx, now_ms);
    for (i = 0U; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        uint8_t cur_st = (uint8_t)g_laundry_ctx.machines[i].state;
        if (cur_st != prev_st[i])
        {
            log_buf_t lb;
            lb_put_ts(&lb, now_ms, "TIMER");
            lb_putc(&lb, 'M');
            lb_put_u32(&lb, (uint32_t)(i + 1U));
            lb_putc(&lb, ' ');
            lb_puts(&lb, spi_laundry_state_str(prev_st[i]));
            lb_puts(&lb, " -> ");
            lb_puts(&lb, spi_laundry_state_str(cur_st));
            hal_uart_log(lb.buf);
        }
    }
#if (ENABLE_SPI2_MASTER_TEST == 0)
    app_io_tick(now_ms);
    if ((g_laundry_ctx.oled_dirty != 0) ||
        ((uint32_t)(now_ms - g_laundry_ctx.last_oled_ms) >= 250))
    {
        hal_oled_view_t view;
        uint8_t         i;
        g_laundry_ctx.last_oled_ms = now_ms;
        g_laundry_ctx.oled_dirty   = 0;
        for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            view.state[i]   = (uint8_t)g_laundry_ctx.machines[i].state;
            view.rem_sec[i] = g_laundry_ctx.machines[i].rem_sec;
        }
        view.rx_ok_cnt  = g_slave_handler.rx_ok;
        view.rx_err_cnt = g_slave_handler.rx_err;
        hal_oled_render_laundry(&view);
    }
#endif
}
int main(void)
{
    bsp_clock_init();
    bsp_systick_init();
    bsp_uart_log_init();
#if (ENABLE_SPI2_MASTER_TEST == 0)
    bsp_laundry_io_init();
    bsp_oled_init();
#endif
    laundry_ctrl_init(&g_laundry_ctx, hal_time_get_ms());
    slave_handler_init(&g_slave_handler, &g_laundry_ctx);
    bsp_spi_slave_init();
    hal_uart_log("[0ms][STM32] Boot 72MHz | SPI1 Slave IRQ + RingBuffer | 2 Washers Ready (M1=IDLE, M2=IDLE)");
    while (1)
    {
        app_poll_once();
    }
}