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
#define PIN(n) (1UL << (n))
#define IO_BTN_SCAN_MS 10
#define IO_BTN_DEBOUNCE_TICKS 5   /* 5 x 10 ms = 50 ms on dinh lien tuc */
#define IO_BTN_LOCKOUT_MS 450     /* Khoa nhan nham 450 ms sau moi lan doi trang thai */
#define IO_BLINK_TICK_MS 500
#define SPI_RX_LOG_MAX 48
laundry_ctrl_t g_laundry_ctx;
slave_handler_t g_slave_handler;

/* --- Console 2 (USART1 PA9 @ 115200 bps, zero-malloc, zero-printf) --- */
static void log_u32(uint32_t v)
{
    char buf[12];
    uint8_t n = 0;
    if (v == 0U)
    {
        bsp_uart_log_send_string("0");
        return;
    }
    while (v > 0U)
    {
        buf[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (n > 0U)
    {
        char ch[2];
        ch[0] = buf[--n];
        ch[1] = '\0';
        bsp_uart_log_send_string(ch);
    }
}

static void log_hex8(uint8_t b)
{
    static const char hex[] = "0123456789ABCDEF";
    char s[3];
    s[0] = hex[(b >> 4) & 0x0FU];
    s[1] = hex[b & 0x0FU];
    s[2] = '\0';
    bsp_uart_log_send_string(s);
}

static void log_hex_buf(const uint8_t *buf, uint8_t len)
{
    uint8_t i;
    for (i = 0; i < len; i++)
    {
        if (i > 0U)
        {
            bsp_uart_log_send_string(" ");
        }
        log_hex8(buf[i]);
    }
}

static void log_prefix(uint32_t now_ms, const char *tag)
{
    bsp_uart_log_send_string("[");
    log_u32(now_ms);
    bsp_uart_log_send_string("ms][");
    bsp_uart_log_send_string(tag);
    bsp_uart_log_send_string("] ");
}

static void log_spi_transaction(uint32_t now_ms,
                                const uint8_t *rx_raw,
                                uint8_t rx_len,
                                uint8_t tx_loaded,
                                uint8_t prev_ok,
                                uint8_t prev_err,
                                uint8_t prev_has_seq)
{
    uint8_t sof_off = 0;
    while ((sof_off < rx_len) && (rx_raw[sof_off] != SPI_PROTO_SOF))
    {
        sof_off++;
    }

    log_prefix(now_ms, "SPI_RX");
    bsp_uart_log_send_string("(");
    log_u32(rx_len);
    bsp_uart_log_send_string("B) ");
    log_hex_buf(rx_raw, rx_len);
    if ((sof_off > 0U) && (sof_off < rx_len))
    {
        bsp_uart_log_send_string(" | RESYNC skipped=");
        log_u32(sof_off);
        bsp_uart_log_send_string("B");
    }
    bsp_uart_log_send_string("\r\n");

    if (tx_loaded != 0U)
    {
        const uint8_t *resp = slave_handler_resp(&g_slave_handler);
        uint8_t rtype = (uint8_t)(resp[1] & 0x0FU);
        uint8_t rseq = resp[2];
        uint8_t rcmd = resp[3];
        uint8_t rlen = resp[4];
        uint8_t flen = (uint8_t)(SPI_PROTO_MIN_FRAME_SIZE + rlen);
        if (flen > SLAVE_RESP_LEN)
        {
            flen = SLAVE_RESP_LEN;
        }

        if ((g_slave_handler.rx_ok == prev_ok) &&
            (g_slave_handler.rx_err == prev_err) &&
            (prev_has_seq != 0U))
        {
            log_prefix(now_ms, "IDEMP_CACHE");
            bsp_uart_log_send_string("DUP SEQ=");
            log_u32(rseq);
            bsp_uart_log_send_string(" REPLAY ");
        }
        else if (rtype == (uint8_t)SPI_FRAME_NACK)
        {
            log_prefix(now_ms, "TX_NACK");
            bsp_uart_log_send_string("SEQ=");
            log_u32(rseq);
            bsp_uart_log_send_string(" CMD=0x");
            log_hex8(rcmd);
            bsp_uart_log_send_string(" ERR=");
            bsp_uart_log_send_string(spi_nack_err_str((spi_nack_err_t)resp[5]));
            bsp_uart_log_send_string(" -> ");
        }
        else
        {
            log_prefix(now_ms, "TX_ACK");
            bsp_uart_log_send_string("SEQ=");
            log_u32(rseq);
            bsp_uart_log_send_string(" CMD=");
            bsp_uart_log_send_string(spi_cmd_str((spi_cmd_t)rcmd));
            bsp_uart_log_send_string(" -> ");
        }

        bsp_uart_log_send_string("(");
        log_u32(flen);
        bsp_uart_log_send_string("B) ");
        log_hex_buf(resp, flen);
        if ((g_laundry_ctx.spi_use_rdy != 0U) || (rcmd == (uint8_t)CMD_SET_MODE))
        {
            bsp_uart_log_send_string(" | RDY=HIGH | OK=");
        }
        else
        {
            bsp_uart_log_send_string(" | NO_RDY | OK=");
        }
        log_u32(g_slave_handler.rx_ok);
        bsp_uart_log_send_string(" ERR=");
        log_u32(g_slave_handler.rx_err);
        bsp_uart_log_send_string(" OVF=");
        log_u32(bsp_spi_slave_rx_overflow());
        bsp_uart_log_send_string("B\r\n");
    }
    else
    {
        log_prefix(now_ms, "SPI_ERR");
        bsp_uart_log_send_string("INCOMPLETE/BAD_LEN | OK=");
        log_u32(g_slave_handler.rx_ok);
        bsp_uart_log_send_string(" ERR=");
        log_u32(g_slave_handler.rx_err);
        bsp_uart_log_send_string(" OVF=");
        log_u32(bsp_spi_slave_rx_overflow());
        bsp_uart_log_send_string("B\r\n");
    }
}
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
                        spi_laundry_state_t before = g_laundry_ctx.machines[i].state;
                        if (before == LAUNDRY_ST_IDLE)
                        {
                            (void)laundry_ctrl_book(&g_laundry_ctx, id);
                        }
                        else if (before == LAUNDRY_ST_BOOKED)
                        {
                            (void)laundry_ctrl_start(&g_laundry_ctx, id, 0);
                        }
                        else if (before == LAUNDRY_ST_DONE)
                        {
                            (void)laundry_ctrl_reset(&g_laundry_ctx, id);
                        }
                        if (g_laundry_ctx.machines[i].state != before)
                        {
                            log_prefix(now_ms, "BTN");
                            bsp_uart_log_send_string("SW");
                            log_u32(id);
                            bsp_uart_log_send_string(" M");
                            log_u32(id);
                            bsp_uart_log_send_string(" ");
                            bsp_uart_log_send_string(spi_laundry_state_str((uint8_t)before));
                            bsp_uart_log_send_string(" -> ");
                            bsp_uart_log_send_string(spi_laundry_state_str((uint8_t)g_laundry_ctx.machines[i].state));
                            bsp_uart_log_send_string(" (");
                            log_u32(g_laundry_ctx.machines[i].rem_sec);
                            bsp_uart_log_send_string("s)\r\n");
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
    uint8_t rx_raw[SPI_RX_LOG_MAX];
    uint8_t rx_len = 0;
    uint8_t tx_loaded = 0;
    uint8_t i;
    spi_laundry_state_t before_tick[LAUNDRY_MACHINE_COUNT];
    uint32_t now_ms;

    now_ms = hal_time_get_ms();

    /* Chi xu ly khung REQ sau khi Master da nha CS len HIGH (tranh race condition dap tat SLAVE_RDY) */
    if (bsp_spi_slave_frame_done() != 0)
    {
        uint8_t prev_ok = g_slave_handler.rx_ok;
        uint8_t prev_err = g_slave_handler.rx_err;
        uint8_t prev_has_seq = g_slave_handler.has_last_seq;
        uint8_t delayed_once = 0;

        g_laundry_ctx.rx_overflow_cnt = bsp_spi_slave_rx_overflow();

        while (bsp_spi_slave_rx_pop(&rx_byte) != 0)
        {
            if (rx_len < SPI_RX_LOG_MAX)
            {
                rx_raw[rx_len++] = rx_byte;
            }
            if (slave_handler_feed(&g_slave_handler, rx_byte) != 0)
            {
                const uint8_t *resp = slave_handler_resp(&g_slave_handler);
                uint8_t rcmd = resp[3];

                if (rcmd == (uint8_t)CMD_SET_MODE)
                {
                    bsp_spi_slave_rx_overflow_reset();
                    g_laundry_ctx.rx_overflow_cnt = 0;
                }

                /* Mo phong STM32 ban xu ly/ve OLED (tru CMD_SET_MODE de chuyen mode luon sach) */
                if ((delayed_once == 0U) &&
                    (rcmd != (uint8_t)CMD_SET_MODE) &&
                    (g_laundry_ctx.spi_busy_delay_ms > 0U))
                {
                    bsp_delay_ms((uint32_t)g_laundry_ctx.spi_busy_delay_ms);
                    delayed_once = 1U;
                }

                /* Nap TX va keo SLAVE_RDY HIGH ngay lap tuc truoc khi in UART */
                bsp_spi_slave_tx_load(resp, SLAVE_RESP_LEN);
                tx_loaded = 1;
            }
        }
        slave_handler_abort(&g_slave_handler);

        if (rx_len > 0U)
        {
            log_spi_transaction(now_ms, rx_raw, rx_len, tx_loaded, prev_ok, prev_err, prev_has_seq);
        }
        /* rx_len == 0 la Pha 2 Master doc 0xFF (EXTI4 tu keo PB0=LOW trong ISR): bo log de console sach */
    }

    for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        before_tick[i] = g_laundry_ctx.machines[i].state;
    }
    laundry_ctrl_tick(&g_laundry_ctx, now_ms);
    for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        if (g_laundry_ctx.machines[i].state != before_tick[i])
        {
            if ((before_tick[i] == LAUNDRY_ST_BOOKED) &&
                (g_laundry_ctx.machines[i].state == LAUNDRY_ST_IDLE))
            {
                log_prefix(now_ms, "TIMEOUT");
                bsp_uart_log_send_string("M");
                log_u32((uint32_t)(i + 1U));
                bsp_uart_log_send_string(" BOOK EXPIRED -> IDLE\r\n");
            }
            else if ((before_tick[i] == LAUNDRY_ST_WASHING) &&
                     (g_laundry_ctx.machines[i].state == LAUNDRY_ST_DONE))
            {
                log_prefix(now_ms, "DONE");
                bsp_uart_log_send_string("M");
                log_u32((uint32_t)(i + 1U));
                bsp_uart_log_send_string(" WASHING FINISHED -> DONE\r\n");
            }
        }
    }
#if (ENABLE_SPI2_MASTER_TEST == 0)
    app_io_tick(now_ms);
    if ((g_laundry_ctx.oled_dirty != 0) ||
        ((uint32_t)(now_ms - g_laundry_ctx.last_oled_ms) >= 250))
    {
        hal_oled_view_t view;
        g_laundry_ctx.last_oled_ms = now_ms;
        g_laundry_ctx.oled_dirty = 0;
        for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            view.state[i] = (uint8_t)g_laundry_ctx.machines[i].state;
            view.rem_sec[i] = g_laundry_ctx.machines[i].rem_sec;
        }
        view.rx_ok_cnt = g_slave_handler.rx_ok;
        view.rx_err_cnt = g_slave_handler.rx_err;
        view.spi_use_rdy = g_laundry_ctx.spi_use_rdy;
        view.spi_busy_delay_ms = g_laundry_ctx.spi_busy_delay_ms;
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
    bsp_uart_log_send_string("[0ms][STM32] Boot OK | Dual-MCU Smart Laundry V3.1 (2 Washers, SPI1 Slave Mode0 250kHz)\r\n");
    while (1)
    {
        app_poll_once();
    }
}