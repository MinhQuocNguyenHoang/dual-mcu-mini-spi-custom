/*
 * C Bridge for Python Golden-Model & Dual-MCU Wire-Trace Test Runner.
 * Links all 6 real shared C99 modules from main:
 *   - MCU1 (ESP32): spi_proto.c, ble_cmd_parser.c, master_session.c
 *   - MCU2 (STM32): ring_buffer.c, slave_handler.c, laundry_ctrl.c
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ble_cmd_parser.h"
#include "hal_ble_notify.h"
#include "hal_console.h"
#include "hal_spi_master.h"
#include "hal_time.h"
#include "laundry_ctrl.h"
#include "master_session.h"
#include "ring_buffer.h"
#include "slave_handler.h"
#include "spi_proto.h"

#define MAX_LOG_LINES   (256U)
#define MAX_LINE_LEN    (256U)
#define MAX_TX_BUF_LEN  (64U)
#define SIM_RB_SIZE     (128U)

static master_session_t s_ms;
static laundry_ctrl_t   s_laundry;
static slave_handler_t  s_slave;
static RING_BUFFER      s_slave_rx_rb;
static uint8_t          s_slave_rx_storage[SIM_RB_SIZE];

static uint32_t s_now_ms = 1000U;

/* Virtual SPI bus state */
static bool    s_cs_is_low         = false;
static bool    s_in_write_xfer     = false;
static bool    s_in_read_xfer      = false;
static bool    s_xfer_done_pending = false;
static bool    s_tx_ready_for_bus  = false;
static bool    s_slave_rdy         = false;

static uint8_t s_mosi_buf[MAX_TX_BUF_LEN];
static size_t  s_mosi_len = 0U;

static uint8_t s_miso_buf[SPI_PROTO_FIXED_READ_LEN];
static size_t  s_miso_head = 0U;
static size_t  s_miso_len  = 0U;

/* Captured logs & notifications */
static char   s_logs[MAX_LOG_LINES][MAX_LINE_LEN];
static size_t s_log_count = 0U;

static char   s_notifies[MAX_LOG_LINES][MAX_LINE_LEN];
static size_t s_notify_count = 0U;

/* ---------------- HAL Implementations ---------------- */

uint32_t hal_time_get_ms(void)
{
    return s_now_ms;
}

void hal_console_log(const char *line)
{
    if ((line != NULL) && (s_log_count < MAX_LOG_LINES)) {
        snprintf(s_logs[s_log_count], MAX_LINE_LEN, "%s", line);
        s_log_count++;
    }
}

void hal_ble_notify_status(const char *text)
{
    if ((text != NULL) && (s_notify_count < MAX_LOG_LINES)) {
        snprintf(s_notifies[s_notify_count], MAX_LINE_LEN, "%s", text);
        s_notify_count++;
    }
}

void hal_spi_master_cs_low(void)
{
    s_cs_is_low = true;
}

void hal_spi_master_cs_high(void)
{
    if (s_cs_is_low) {
        if (s_in_write_xfer) {
            s_in_write_xfer    = false;
            s_tx_ready_for_bus = true;
        }
        if (s_in_read_xfer) {
            s_in_read_xfer = false;
            s_slave_rdy    = false;
        }
    }
    s_cs_is_low = false;
}

bool hal_spi_master_is_slave_rdy(void)
{
    return s_slave_rdy;
}

void hal_spi_master_reset_rx_buf(void)
{
    s_miso_head = 0U;
}

hal_spi_status_t hal_spi_master_start_write(const uint8_t *tx_buf, size_t len)
{
    if ((tx_buf == NULL) || (len == 0U) || (len > MAX_TX_BUF_LEN)) {
        return HAL_SPI_ERR_INVALID_ARG;
    }
    memcpy(s_mosi_buf, tx_buf, len);
    s_mosi_len          = len;
    s_in_write_xfer     = true;
    s_xfer_done_pending = true;
    return HAL_SPI_OK;
}

hal_spi_status_t hal_spi_master_start_read(size_t fixed_len)
{
    if (fixed_len != SPI_PROTO_FIXED_READ_LEN) {
        return HAL_SPI_ERR_INVALID_ARG;
    }
    s_in_read_xfer      = true;
    s_xfer_done_pending = true;
    return HAL_SPI_OK;
}

bool hal_spi_master_poll_done(void)
{
    bool d = s_xfer_done_pending;
    s_xfer_done_pending = false;
    return d;
}

bool hal_spi_master_pop_rx_byte(uint8_t *out_byte)
{
    if ((out_byte == NULL) || (s_miso_head >= s_miso_len)) {
        return false;
    }
    *out_byte = s_miso_buf[s_miso_head++];
    return true;
}

/* ---------------- Exported Bridge API for Python ctypes ---------------- */

void bridge_init(uint32_t start_ms)
{
    s_now_ms            = start_ms;
    s_cs_is_low         = false;
    s_in_write_xfer     = false;
    s_in_read_xfer      = false;
    s_xfer_done_pending = false;
    s_tx_ready_for_bus  = false;
    s_slave_rdy         = false;
    s_mosi_len          = 0U;
    s_miso_head         = 0U;
    s_miso_len          = 0U;
    s_log_count         = 0U;
    s_notify_count      = 0U;

    master_session_init(&s_ms);
    laundry_ctrl_init(&s_laundry, s_now_ms);
    slave_handler_init(&s_slave, &s_laundry);
    ring_buffer_init(&s_slave_rx_rb, s_slave_rx_storage, SIM_RB_SIZE);
}

void bridge_clear_captures(void)
{
    s_log_count    = 0U;
    s_notify_count = 0U;
}

void bridge_advance_ms(uint32_t delta_ms)
{
    s_now_ms += delta_ms;
    laundry_ctrl_tick(&s_laundry, s_now_ms);
}

uint32_t bridge_get_ms(void)
{
    return s_now_ms;
}

int bridge_enqueue_ble(const uint8_t *data, size_t len)
{
    return (int)master_session_enqueue_ble_raw(&s_ms, data, len);
}

void bridge_step(void)
{
    master_session_step(&s_ms);
}

int bridge_get_master_state(void)
{
    return (int)s_ms.state;
}

uint8_t bridge_get_next_seq(void)
{
    return s_ms.next_seq;
}

bool bridge_has_pending_mosi(void)
{
    return s_tx_ready_for_bus;
}

size_t bridge_pop_mosi(uint8_t *out_buf, size_t max_len)
{
    if (!s_tx_ready_for_bus || (out_buf == NULL)) {
        return 0U;
    }
    size_t n = (s_mosi_len < max_len) ? s_mosi_len : max_len;
    memcpy(out_buf, s_mosi_buf, n);
    s_tx_ready_for_bus = false;
    return n;
}

/* Feed MOSI bytes through real C ring_buffer -> real C slave_handler -> return 16B MISO */
size_t bridge_c_slave_process_mosi(const uint8_t *mosi, size_t len, uint8_t *out_miso_16b)
{
    uint8_t b = 0U;
    uint8_t produced = 0U;

    if ((out_miso_16b == NULL) || ((mosi == NULL) && (len > 0U))) {
        return 0U;
    }

    memset(out_miso_16b, SPI_PROTO_DUMMY_BYTE, SLAVE_RESP_LEN);
    for (size_t i = 0U; i < len; i++) {
        (void)ring_buffer_push(&s_slave_rx_rb, mosi[i]);
    }
    while (ring_buffer_pop(&s_slave_rx_rb, &b) != 0U) {
        if (slave_handler_feed(&s_slave, b) != 0U) {
            memcpy(out_miso_16b, slave_handler_resp(&s_slave), SLAVE_RESP_LEN);
            produced = 1U;
        }
    }
    /* Match STM32 main.c EXTI4 rising CS cleanup */
    slave_handler_abort(&s_slave);
    return (produced != 0U) ? SLAVE_RESP_LEN : 0U;
}

/* Match STM32 main.c physical button press logic */
void bridge_c_slave_press_button(uint8_t machine_id)
{
    if ((machine_id < 1U) || (machine_id > LAUNDRY_MACHINE_COUNT)) {
        return;
    }
    laundry_machine_t *m = &s_laundry.machines[machine_id - 1U];
    if (m->state == LAUNDRY_ST_IDLE) {
        (void)laundry_ctrl_book(&s_laundry, machine_id);
    } else if (m->state == LAUNDRY_ST_BOOKED) {
        (void)laundry_ctrl_start(&s_laundry, machine_id, 0U);
    } else if (m->state == LAUNDRY_ST_DONE) {
        (void)laundry_ctrl_reset(&s_laundry, machine_id);
    }
}

void bridge_provide_miso_and_rdy(const uint8_t *miso_16b, size_t len, bool assert_rdy)
{
    memset(s_miso_buf, SPI_PROTO_DUMMY_BYTE, sizeof(s_miso_buf));
    if ((miso_16b != NULL) && (len > 0U)) {
        size_t n = (len < sizeof(s_miso_buf)) ? len : sizeof(s_miso_buf);
        memcpy(s_miso_buf, miso_16b, n);
    }
    s_miso_head = 0U;
    s_miso_len  = sizeof(s_miso_buf);
    s_slave_rdy = assert_rdy;
}

size_t bridge_get_log_count(void)
{
    return s_log_count;
}

const char *bridge_get_log(size_t idx)
{
    if (idx >= s_log_count) {
        return "";
    }
    return s_logs[idx];
}

size_t bridge_get_notify_count(void)
{
    return s_notify_count;
}

const char *bridge_get_notify(size_t idx)
{
    if (idx >= s_notify_count) {
        return "";
    }
    return s_notifies[idx];
}

uint16_t bridge_c_crc16(const uint8_t *buf, size_t len)
{
    return spi_proto_crc16(buf, len);
}
