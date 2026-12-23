/*
 * Pure C99 Core Unit & Integration Test Suite (0 external dependencies).
 * Covers all 6 shared modules on main:
 *   ring_buffer, spi_proto, ble_cmd_parser, laundry_ctrl, slave_handler, master_session
 *
 * Build & Run:
 *   gcc -std=c99 -Wall -Wextra -Werror -Wshadow -Wconversion \
 *       -Ishared/include -Ihal/common -Ihal/mcu1 -Ihal/mcu2 \
 *       tests/host/test_core.c \
 *       shared/src/ring_buffer.c shared/src/spi_proto.c shared/src/ble_cmd_parser.c \
 *       shared/src/master_session.c shared/src/slave_handler.c shared/src/laundry_ctrl.c \
 *       -o build/test_core && ./build/test_core
 */
#include <assert.h>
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

/* ---------------- Minimal Virtual SPI Bus Stub for master_session ---------------- */

static uint32_t       s_now_ms = 1000U;
static laundry_ctrl_t s_bus_laundry;
static slave_handler_t s_bus_slave;
static uint8_t        s_mosi[64];
static size_t         s_mosi_len = 0U;
static uint8_t        s_miso[SPI_PROTO_FIXED_READ_LEN];
static uint8_t        s_rx_buf[SPI_PROTO_FIXED_READ_LEN];
static uint8_t        s_pending_miso[SPI_PROTO_FIXED_READ_LEN];
static size_t         s_miso_idx = 0U;
static bool           s_in_write = false;
static bool           s_in_read  = false;
static bool           s_done     = false;
static bool           s_rdy      = false;
static bool           s_resp_pending = false;
static uint32_t       s_resp_ready_ms = 0U;
static bool           s_miso_ok  = true;
static char           s_last_notify[64];

static void bus_flush_delayed_slave(void)
{
    if (s_resp_pending && ((int32_t)(s_now_ms - s_resp_ready_ms) >= 0)) {
        if (s_miso_ok) {
            memcpy(s_miso, s_pending_miso, SLAVE_RESP_LEN);
        }
        s_rdy          = true;
        s_resp_pending = false;
    }
}

uint32_t hal_time_get_ms(void) { return s_now_ms; }
void hal_console_log(const char *line) { (void)line; }

void hal_ble_notify_status(const char *text)
{
    snprintf(s_last_notify, sizeof(s_last_notify), "%s", (text != NULL) ? text : "");
}

void hal_spi_master_cs_low(void) {}

void hal_spi_master_cs_high(void)
{
    if (s_in_write) {
        bool produced = false;
        uint8_t rcmd = 0U;

        s_in_write = false;
        s_rdy = false;
        s_resp_pending = false;
        memset(s_miso, SPI_PROTO_DUMMY_BYTE, sizeof(s_miso));
        memset(s_pending_miso, SPI_PROTO_DUMMY_BYTE, sizeof(s_pending_miso));

        for (size_t i = 0U; i < s_mosi_len; i++) {
            if (slave_handler_feed(&s_bus_slave, s_mosi[i]) != 0U) {
                const uint8_t *resp = slave_handler_resp(&s_bus_slave);
                rcmd = resp[3];
                memcpy(s_pending_miso, resp, SLAVE_RESP_LEN);
                produced = true;
            }
        }
        slave_handler_abort(&s_bus_slave);

        if (produced && (rcmd != (uint8_t)CMD_SET_MODE) && (s_bus_laundry.spi_busy_delay_ms > 0U)) {
            /* Simulate busy STM32: SPI1->DR still holds 0xFF and PB0 stays LOW until delay elapses */
            s_resp_pending  = true;
            s_resp_ready_ms = s_now_ms + (uint32_t)s_bus_laundry.spi_busy_delay_ms;
        } else {
            if (produced && s_miso_ok) {
                memcpy(s_miso, s_pending_miso, SLAVE_RESP_LEN);
            }
            s_rdy = true;
        }
    }
    if (s_in_read) {
        s_in_read = false;
        s_rdy     = false;
        memset(s_miso, SPI_PROTO_DUMMY_BYTE, sizeof(s_miso));
    }
}

bool hal_spi_master_is_slave_rdy(void)
{
    bus_flush_delayed_slave();
    return s_rdy;
}
void hal_spi_master_reset_rx_buf(void) { s_miso_idx = 0U; }

hal_spi_status_t hal_spi_master_start_write(const uint8_t *tx_buf, size_t len)
{
    assert((tx_buf != NULL) && (len > 0U) && (len <= sizeof(s_mosi)));
    memcpy(s_mosi, tx_buf, len);
    s_mosi_len = len;
    s_in_write = true;
    s_done     = true;
    return HAL_SPI_OK;
}

hal_spi_status_t hal_spi_master_start_read(size_t fixed_len)
{
    assert(fixed_len == SPI_PROTO_FIXED_READ_LEN);
    bus_flush_delayed_slave();
    memcpy(s_rx_buf, s_miso, sizeof(s_rx_buf));
    s_in_read = true;
    s_done    = true;
    return HAL_SPI_OK;
}

bool hal_spi_master_poll_done(void)
{
    bool d = s_done;
    s_done = false;
    return d;
}

bool hal_spi_master_pop_rx_byte(uint8_t *out_byte)
{
    if ((out_byte == NULL) || (s_miso_idx >= sizeof(s_rx_buf))) {
        return false;
    }
    *out_byte = s_rx_buf[s_miso_idx++];
    return true;
}

/* ---------------- Test Cases ---------------- */

static void test_ring_buffer(void)
{
    RING_BUFFER rb;
    uint8_t storage[8];
    uint8_t out = 0U;

    assert(ring_buffer_init(NULL, storage, 8U) == 0U);
    assert(ring_buffer_init(&rb, NULL, 8U) == 0U);
    assert(ring_buffer_init(&rb, storage, 0U) == 0U);
    assert(ring_buffer_init(&rb, storage, 1U) == 0U);
    assert(ring_buffer_init(&rb, storage, 6U) == 0U);
    assert(ring_buffer_init(&rb, storage, 8U) == 1U);
    assert(ring_buffer_is_empty(&rb) == 1U);
    assert(ring_buffer_pop(&rb, &out) == 0U);

    /* Usable capacity is size - 1 = 7 */
    for (uint8_t i = 0U; i < 7U; i++) {
        assert(ring_buffer_push(&rb, (uint8_t)(0xA0U + i)) == 1U);
    }
    assert(ring_buffer_is_full(&rb) == 1U);
    assert(ring_buffer_push(&rb, 0xFFU) == 0U);

    for (uint8_t i = 0U; i < 7U; i++) {
        assert(ring_buffer_pop(&rb, &out) == 1U);
        assert(out == (uint8_t)(0xA0U + i));
    }
    assert(ring_buffer_is_empty(&rb) == 1U);

    /* Wrap-around stress test across many cycles */
    for (uint16_t step = 0U; step < 200U; step++) {
        uint8_t v = (uint8_t)(step & 0xFFU);
        assert(ring_buffer_push(&rb, v) == 1U);
        assert(ring_buffer_pop(&rb, &out) == 1U);
        assert(out == v);
    }
    assert(ring_buffer_is_empty(&rb) == 1U);
}

static void test_spi_proto(void)
{
    const uint8_t std_vec[] = "123456789";
    assert(spi_proto_crc16(std_vec, 9U) == 0x29B1U);

    spi_frame_t in_f;
    memset(&in_f, 0, sizeof(in_f));
    in_f.ver        = SPI_PROTO_VERSION;
    in_f.type       = (uint8_t)SPI_FRAME_REQ;
    in_f.seq        = 0x2AU;
    in_f.cmd        = (uint8_t)CMD_START;
    in_f.len        = 2U;
    in_f.payload[0] = 2U;
    in_f.payload[1] = 30U;

    uint8_t wire[SPI_PROTO_MAX_FRAME_SIZE];
    size_t flen = spi_proto_encode(&in_f, wire, sizeof(wire));
    assert(flen == 9U);

    spi_parser_t parser;
    spi_frame_t out_f;
    spi_parser_init(&parser);

    /* Leading noise 0x00/0xFF must be ignored before SOF */
    assert(spi_parser_feed_byte(&parser, 0x00U, &out_f) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 0xFFU, &out_f) == PROTO_PARSE_IN_PROGRESS);

    spi_parse_result_t res = PROTO_PARSE_IN_PROGRESS;
    for (size_t i = 0U; i < flen; i++) {
        res = spi_parser_feed_byte(&parser, wire[i], &out_f);
    }
    assert(res == PROTO_PARSE_FRAME_OK);
    assert((out_f.seq == 0x2AU) && (out_f.cmd == CMD_START) && (out_f.len == 2U));
    assert((out_f.payload[0] == 2U) && (out_f.payload[1] == 30U));

    /* Corrupt CRC */
    wire[flen - 1U] ^= 0x01U;
    for (size_t i = 0U; i < flen; i++) {
        res = spi_parser_feed_byte(&parser, wire[i], &out_f);
    }
    assert(res == PROTO_PARSE_ERR_BAD_CRC);

    /* Bad version */
    assert(spi_parser_feed_byte(&parser, SPI_PROTO_SOF, &out_f) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 0x21U, &out_f) == PROTO_PARSE_ERR_BAD_VER);

    /* Bad length (> 32) */
    assert(spi_parser_feed_byte(&parser, SPI_PROTO_SOF, &out_f) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 0x11U, &out_f) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 0x00U, &out_f) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 0x01U, &out_f) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 33U, &out_f) == PROTO_PARSE_ERR_BAD_LEN);
}

static void test_ble_cmd_parser(void)
{
    ble_parsed_cmd_t cmd;

    /* Non-NUL-terminated buffer with leading/trailing whitespace */
    const uint8_t raw_start[15] = { ' ', 's', 't', 'a', 'r', 't', ' ', '2', ' ', '4', '5', '\r', '\n', ' ', ' ' };
    assert(ble_cmd_parse(raw_start, sizeof(raw_start), &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_START) && (cmd.payload_len == 2U));
    assert((cmd.payload[0] == 2U) && (cmd.payload[1] == 45U));

    /* Boundary checks */
    assert(ble_cmd_parse((const uint8_t *)"   ", 3U, &cmd) == BLE_PARSE_ERR_EMPTY);
    const char *too_long = "START 1 120 EXTRA_BYTES_OVER_32_LEN";
    assert(ble_cmd_parse((const uint8_t *)too_long, strlen(too_long), &cmd) == BLE_PARSE_ERR_TOO_LONG);
    const uint8_t nul_inside[] = { 'P', 'I', '\0', 'G' };
    assert(ble_cmd_parse(nul_inside, sizeof(nul_inside), &cmd) == BLE_PARSE_ERR_SYNTAX);

    assert(ble_cmd_parse((const uint8_t *)"BOOK 0", 6U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"BOOK 3", 6U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"START 1 4", 9U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"START 1 241", 11U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"TEST MODE ON", 12U, &cmd) == BLE_PARSE_ERR_SYNTAX);

    assert(ble_cmd_parse((const uint8_t *)"TEST BURST", 10U, &cmd) == BLE_PARSE_OK);
    assert((cmd.test_kind == BLE_TEST_BURST) && (cmd.test_param == BLE_BURST_DEFAULT_CNT));
    assert(ble_cmd_parse((const uint8_t *)"TEST BURST 51", 13U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);

    /* TEST FLOOD */
    assert(ble_cmd_parse((const uint8_t *)"TEST FLOOD", 10U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_ECHO) && (cmd.test_kind == BLE_TEST_FLOOD) && (cmd.test_param == BLE_FLOOD_DEFAULT_CNT));
    assert(ble_cmd_parse((const uint8_t *)"TEST FLOOD 10", 13U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_ECHO) && (cmd.test_kind == BLE_TEST_FLOOD) && (cmd.test_param == 10U));
    assert(ble_cmd_parse((const uint8_t *)"TEST FLOOD 51", 13U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);

    /* MODE RDY / MODE NORDY commands */
    assert(ble_cmd_parse((const uint8_t *)"MODE RDY", 8U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_SET_MODE) && (cmd.payload_len == 2U) && (cmd.payload[0] == 1U) && (cmd.payload[1] == 0U));
    assert(ble_cmd_parse((const uint8_t *)"mode rdy 50", 11U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_SET_MODE) && (cmd.payload[0] == 1U) && (cmd.payload[1] == 50U));
    assert(ble_cmd_parse((const uint8_t *)"MODE NORDY", 10U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_SET_MODE) && (cmd.payload[0] == 0U) && (cmd.payload[1] == BLE_MODE_NORDY_DEFAULT_MS));
    assert(ble_cmd_parse((const uint8_t *)"MODE NORDY 80", 13U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_SET_MODE) && (cmd.payload[0] == 0U) && (cmd.payload[1] == 80U));
    assert(ble_cmd_parse((const uint8_t *)"MODE RDY 201", 12U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"MODE FOO", 8U, &cmd) == BLE_PARSE_ERR_SYNTAX);
}

static void test_laundry_ctrl_and_slave(void)
{
    laundry_ctrl_t lc;
    slave_handler_t sh;
    uint32_t t = 0xFFFFFF00U; /* Also exercises 32-bit timestamp wrap-around */

    laundry_ctrl_init(&lc, t);
    slave_handler_init(&sh, &lc);

    /* 1. Book M1 (30s) -> expire back to IDLE */
    assert(laundry_ctrl_book(&lc, 1U) == SPI_NACK_NONE);
    assert((lc.machines[0].state == LAUNDRY_ST_BOOKED) && (lc.machines[0].rem_sec == 30U));
    laundry_ctrl_tick(&lc, t + 30000U);
    assert((lc.machines[0].state == LAUNDRY_ST_IDLE) && (lc.machines[0].rem_sec == 0U));

    /* 2. Start M2 default (15s), extend +10s -> 25s, countdown -> DONE */
    assert(laundry_ctrl_start(&lc, 2U, 0U) == SPI_NACK_NONE);
    assert(lc.machines[1].rem_sec == 15U);
    assert(laundry_ctrl_extend(&lc, 2U, 0U) == SPI_NACK_NONE);
    assert(lc.machines[1].rem_sec == 25U);
    assert(laundry_ctrl_extend(&lc, 2U, 220U) == SPI_NACK_OUT_OF_RANGE);
    laundry_ctrl_tick(&lc, t + 55000U);
    assert(lc.machines[1].state == LAUNDRY_ST_DONE);
    assert(laundry_ctrl_reset(&lc, 2U) == SPI_NACK_NONE);
    assert(lc.machines[1].state == LAUNDRY_ST_IDLE);

    /* 3. Slave handler SEQ=0 first packet + SEQ 255->0 wrap + aborted frame */
    spi_frame_t req;
    uint8_t wire[32];
    memset(&req, 0, sizeof(req));
    req.ver = SPI_PROTO_VERSION;
    req.type = (uint8_t)SPI_FRAME_REQ;
    req.seq = 0U;
    req.cmd = (uint8_t)CMD_BOOK;
    req.len = 1U;
    req.payload[0] = 1U;
    size_t n = spi_proto_encode(&req, wire, sizeof(wire));

    uint8_t done = 0U;
    for (size_t i = 0U; i < n; i++) {
        done = slave_handler_feed(&sh, wire[i]);
    }
    assert(done == 1U);
    assert((slave_handler_resp(&sh)[1] == 0x12U) && (sh.rx_ok == 1U));

    /* Duplicate SEQ=0 must replay ACK cache instead of ERR_BUSY */
    done = 0U;
    for (size_t i = 0U; i < n; i++) {
        done = slave_handler_feed(&sh, wire[i]);
    }
    assert(done == 1U);
    assert((slave_handler_resp(&sh)[1] == 0x12U) && (sh.rx_ok == 1U));

    /* Truncated frame aborted at CS rise increments rx_err */
    assert(slave_handler_feed(&sh, SPI_PROTO_SOF) == 0U);
    assert(slave_handler_feed(&sh, 0x11U) == 0U);
    slave_handler_abort(&sh);
    assert(sh.rx_err == 1U);
    assert(sh.state == SLAVE_ST_WAIT_SOF);

    /* Oversized LEN (>32) resets silently without producing a response */
    assert(slave_handler_feed(&sh, SPI_PROTO_SOF) == 0U);
    assert(slave_handler_feed(&sh, 0x11U) == 0U);
    assert(slave_handler_feed(&sh, 0x05U) == 0U);
    assert(slave_handler_feed(&sh, 0x01U) == 0U);
    assert(slave_handler_feed(&sh, 33U) == 0U);
    assert((sh.state == SLAVE_ST_WAIT_SOF) && (sh.rx_err == 2U));

    /* SEQ wrap-around 255 -> 0 */
    req.seq = 255U;
    req.cmd = (uint8_t)CMD_PING;
    req.len = 0U;
    n = spi_proto_encode(&req, wire, sizeof(wire));
    for (size_t i = 0U; i < n; i++) {
        done = slave_handler_feed(&sh, wire[i]);
    }
    assert((done == 1U) && (slave_handler_resp(&sh)[2] == 255U));
}

static void run_master_to_idle(master_session_t *ms)
{
    for (int i = 0; i < 600; i++) {
        bus_flush_delayed_slave();
        master_session_step(ms);
        s_now_ms += 2U;
        if ((ms->state == MASTER_ST_IDLE) && (ms->q_count == 0U)) {
            break;
        }
    }
    assert(ms->state == MASTER_ST_IDLE);
}

static void test_master_slave_integration(void)
{
    master_session_t ms;
    s_now_ms  = 1000U;
    s_miso_ok = true;
    laundry_ctrl_init(&s_bus_laundry, s_now_ms);
    slave_handler_init(&s_bus_slave, &s_bus_laundry);
    assert(master_session_init(&ms) == MASTER_OK);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST CRC", 8U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "OK PING") == 0);
    assert((s_bus_slave.rx_err == 1U) && (s_bus_slave.rx_ok == 1U));

    /* Disconnected MISO -> retries MASTER_MAX_RETRIES times, then reports ERR BAD_SOF */
    s_miso_ok = false;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"PING", 4U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "ERR BAD_SOF") == 0);

    s_miso_ok = true;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"PING", 4U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "OK PING") == 0);

    /* 2x2 A/B proof of SLAVE_RDY vs blind Fixed-Delay (20 ms):
     *   A1) MODE NORDY 0  -> SPI still works (BURST 5/5), but wastes >= 20 ms/frame
     *   B1) MODE RDY 0    -> SPI works (BURST 5/5) AND finishes immediately (< 10 ms/frame)
     *   A2) MODE NORDY 50 -> Slave busy 50 ms > 20 ms blind wait -> reads early (ERR BAD_SOF, BURST 0/5)
     *   B2) MODE RDY 50   -> Automatically adapts & waits ~50 ms -> OK PING & BURST 5/5
     *   Restore MODE RDY  -> switches back cleanly without deadlock -> OK PING
     */
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE NORDY 0", 12U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "MODE NORDY DLY=0ms") == 0);
    assert((ms.use_slave_rdy == false) && (s_bus_laundry.spi_use_rdy == 0U) && (s_bus_laundry.spi_busy_delay_ms == 0U));

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST BURST 5", 12U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strncmp(s_last_notify, "BURST 5/5", 9U) == 0);
    assert((ms.burst_ok == 5U) && ((ms.burst_rtt_sum / ms.burst_ok) >= MASTER_NORDY_FIXED_WAIT_MS));

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE RDY 0", 10U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "MODE RDY DLY=0ms") == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST BURST 5", 12U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strncmp(s_last_notify, "BURST 5/5", 9U) == 0);
    assert((ms.burst_ok == 5U) && ((ms.burst_rtt_sum / ms.burst_ok) < MASTER_NORDY_FIXED_WAIT_MS));

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE NORDY 50", 13U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "MODE NORDY DLY=50ms") == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"PING", 4U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "ERR BAD_SOF") == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST BURST 5", 12U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strncmp(s_last_notify, "BURST 0/5", 9U) == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE RDY 50", 11U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "MODE RDY DLY=50ms") == 0);
    assert((ms.use_slave_rdy == true) && (s_bus_laundry.spi_use_rdy == 1U) && (s_bus_laundry.spi_busy_delay_ms == 50U));

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"PING", 4U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "OK PING") == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST BURST 5", 12U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strncmp(s_last_notify, "BURST 5/5", 9U) == 0);

    /* Flood 10 x 31B = 310B (> 2x STM32 128B rx_rb) under 50 ms busy delay:
     *   - MODE NORDY 50 -> continuous flood fails 0/10
     *   - MODE RDY 50   -> backpressure via SLAVE_RDY -> 10/10 OK with OVF=0B
     */
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE NORDY 50", 13U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST FLOOD 10", 13U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strncmp(s_last_notify, "FLOOD 0/10 310B", 15U) == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE RDY 50", 11U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST FLOOD 10", 13U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "FLOOD 10/10 310B OVF=0B") == 0);

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"MODE RDY", 8U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "MODE RDY DLY=0ms") == 0);
    assert((ms.use_slave_rdy == true) && (s_bus_laundry.spi_use_rdy == 1U) && (s_bus_laundry.spi_busy_delay_ms == 0U));

    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"PING", 4U) == MASTER_OK);
    run_master_to_idle(&ms);
    assert(strcmp(s_last_notify, "OK PING") == 0);
}

int main(void)
{
    test_ring_buffer();
    test_spi_proto();
    test_ble_cmd_parser();
    test_laundry_ctrl_and_slave();
    test_master_slave_integration();

    printf("ALL C99 CORE UNIT & INTEGRATION TESTS PASSED!\n");
    return 0;
}
