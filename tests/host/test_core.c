/*
 * Lightweight Host Self-Test (Pure C99, zero external libraries).
 *
 * Build & run:
 *   gcc -std=c99 -Wall -Wextra -Werror \
 *       -Ishared/include -Ihal/common -Ihal/mcu1 -Ihal/mcu2 \
 *       tests/host/test_core.c shared/src/ring_buffer.c shared/src/spi_proto.c \
 *       shared/src/ble_cmd_parser.c shared/src/master_session.c \
 *       shared/src/laundry_ctrl.c shared/src/slave_handler.c \
 *       -o build/test_core && ./build/test_core
 */
#include <assert.h>
#include <stdbool.h>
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

/* Minimal fake HAL for host-side testing of master_session */
static uint32_t s_fake_ms = 1000U;
static uint8_t  s_last_tx[64];
static size_t   s_last_tx_len = 0U;
static int      s_write_count = 0;
static bool     s_xfer_done = false;
static bool     s_slave_rdy = false;
static uint8_t  s_rx_buf[SPI_PROTO_FIXED_READ_LEN];
static size_t   s_rx_head = 0U;
static size_t   s_rx_len = 0U;
static char     s_last_log[160];
static char     s_last_notify[64];

static void fake_hal_reset(void)
{
    s_fake_ms        = 1000U;
    s_last_tx_len    = 0U;
    s_write_count    = 0;
    s_xfer_done      = false;
    s_slave_rdy      = false;
    s_rx_head        = 0U;
    s_rx_len         = 0U;
    s_last_log[0]    = '\0';
    s_last_notify[0] = '\0';
}

static void fake_queue_slave_frame(const spi_frame_t *f)
{
    memset(s_rx_buf, SPI_PROTO_DUMMY_BYTE, sizeof(s_rx_buf));
    size_t n = spi_proto_encode(f, s_rx_buf, sizeof(s_rx_buf));
    assert((n > 0U) && (n <= sizeof(s_rx_buf)));
    s_rx_head = 0U;
    s_rx_len  = sizeof(s_rx_buf);
}

uint32_t hal_time_get_ms(void) { return s_fake_ms; }
void hal_console_log(const char *line) { snprintf(s_last_log, sizeof(s_last_log), "%s", line); }
void hal_ble_notify_status(const char *text) { snprintf(s_last_notify, sizeof(s_last_notify), "%s", text); }
void hal_spi_master_cs_low(void) {}
void hal_spi_master_cs_high(void) {}
bool hal_spi_master_is_slave_rdy(void) { return s_slave_rdy; }
void hal_spi_master_reset_rx_buf(void) { s_rx_head = 0U; }

hal_spi_status_t hal_spi_master_start_write(const uint8_t *tx_buf, size_t len)
{
    assert(len <= sizeof(s_last_tx));
    memcpy(s_last_tx, tx_buf, len);
    s_last_tx_len = len;
    s_write_count++;
    s_xfer_done = true;
    return HAL_SPI_OK;
}

hal_spi_status_t hal_spi_master_start_read(size_t fixed_len)
{
    assert(fixed_len == SPI_PROTO_FIXED_READ_LEN);
    s_xfer_done = true;
    return HAL_SPI_OK;
}

bool hal_spi_master_poll_done(void)
{
    bool d = s_xfer_done;
    s_xfer_done = false;
    return d;
}

bool hal_spi_master_pop_rx_byte(uint8_t *out_byte)
{
    if (s_rx_head >= s_rx_len) {
        return false;
    }
    *out_byte = s_rx_buf[s_rx_head++];
    return true;
}

static void step_until_settle(master_session_t *ms)
{
    for (int i = 0; i < 8; i++) {
        master_state_t prev = ms->state;
        master_session_step(ms);
        if (ms->state == prev) {
            break;
        }
    }
}

static void test_spi_proto(void)
{
    const uint8_t vec[] = "123456789";
    assert(spi_proto_crc16(vec, 9U) == 0x29B1U);

    spi_frame_t tx = { .ver = SPI_PROTO_VERSION, .type = SPI_FRAME_REQ, .seq = 7U, .cmd = CMD_BOOK, .len = 1U, .payload = { 2U } };
    spi_frame_t rx;
    spi_parser_t parser;
    uint8_t wire[SPI_PROTO_MAX_FRAME_SIZE];
    size_t n = spi_proto_encode(&tx, wire, sizeof(wire));
    assert(n == (SPI_PROTO_MIN_FRAME_SIZE + 1U));

    spi_parser_init(&parser);
    assert(spi_parser_feed_byte(&parser, 0x00U, &rx) == PROTO_PARSE_IN_PROGRESS);
    assert(spi_parser_feed_byte(&parser, 0xFFU, &rx) == PROTO_PARSE_IN_PROGRESS);

    spi_parse_result_t res = PROTO_PARSE_IN_PROGRESS;
    for (size_t i = 0U; i < n; i++) {
        res = spi_parser_feed_byte(&parser, wire[i], &rx);
    }
    assert((res == PROTO_PARSE_FRAME_OK) && (rx.seq == 7U) && (rx.cmd == CMD_BOOK) && (rx.payload[0] == 2U));

    wire[n - 1U] ^= 0x01U;
    spi_parser_reset(&parser);
    for (size_t i = 0U; i < n; i++) {
        res = spi_parser_feed_byte(&parser, wire[i], &rx);
    }
    assert(res == PROTO_PARSE_ERR_BAD_CRC);
    printf("[PASS] spi_proto (CRC-16, roundtrip, noise resync, bad CRC)\n");
}

static void test_ble_parser_laundry(void)
{
    ble_parsed_cmd_t cmd;

    const uint8_t raw_book[] = { ' ', 'b', 'o', 'o', 'k', ' ', '2', '\r', '\n' };
    assert(ble_cmd_parse(raw_book, sizeof(raw_book), &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_BOOK) && (cmd.payload_len == 1U) && (cmd.payload[0] == 2U));

    assert(ble_cmd_parse((const uint8_t *)"BOOK 3", 6U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"BOOK 0", 6U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);
    assert(ble_cmd_parse((const uint8_t *)"BOOK -1", 7U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);

    assert(ble_cmd_parse((const uint8_t *)"CANCEL 2", 8U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_CANCEL) && (cmd.payload[0] == 2U));

    assert(ble_cmd_parse((const uint8_t *)"START 1", 7U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_START) && (cmd.payload[0] == 1U) && (cmd.payload[1] == 0U));

    assert(ble_cmd_parse((const uint8_t *)"START 2 25", 10U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_START) && (cmd.payload[0] == 2U) && (cmd.payload[1] == 25U));
    assert(ble_cmd_parse((const uint8_t *)"START 2 2", 9U, &cmd) == BLE_PARSE_ERR_OUT_OF_RANGE);

    assert(ble_cmd_parse((const uint8_t *)"EXT 2", 5U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_EXTEND) && (cmd.payload[0] == 2U) && (cmd.payload[1] == 10U));

    assert(ble_cmd_parse((const uint8_t *)"RESET 1", 7U, &cmd) == BLE_PARSE_OK);
    assert((cmd.cmd == CMD_RESET) && (cmd.payload[0] == 1U));

    assert(ble_cmd_parse((const uint8_t *)"STAT", 4U, &cmd) == BLE_PARSE_OK);
    assert(cmd.cmd == CMD_GET_STAT);

    assert(ble_cmd_parse((const uint8_t *)"TEST IDEMP", 10U, &cmd) == BLE_PARSE_OK);
    assert((cmd.test_kind == BLE_TEST_IDEMP) && (cmd.cmd == CMD_BOOK) && (cmd.payload[0] == 1U));
    assert(ble_cmd_parse((const uint8_t *)"TEST IDEMP 2", 12U, &cmd) == BLE_PARSE_OK);
    assert((cmd.test_kind == BLE_TEST_IDEMP) && (cmd.payload[0] == 2U));
    assert(ble_cmd_parse((const uint8_t *)"TEST BURST 15", 13U, &cmd) == BLE_PARSE_OK);
    assert((cmd.test_kind == BLE_TEST_BURST) && (cmd.test_param == 15U));

    printf("[PASS] ble_cmd_parser V3.1 (2-machine laundry + 6 TEST commands)\n");
}

static void test_master_session_laundry(void)
{
    master_session_t ms;
    fake_hal_reset();
    assert(master_session_init(&ms) == MASTER_OK);

    /* TEST CRC: NACK(ERR_CRC) must trigger retry with restored CRC and same SEQ=0 */
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST CRC", 8U) == MASTER_OK);
    step_until_settle(&ms);
    assert((ms.state == MASTER_ST_WAIT_SLAVE_RDY) && (s_write_count == 1));

    spi_frame_t nack_crc = { .ver = SPI_PROTO_VERSION, .type = SPI_FRAME_NACK, .seq = 0U, .cmd = CMD_PING, .len = 1U, .payload = { SPI_NACK_CRC } };
    fake_queue_slave_frame(&nack_crc);
    s_slave_rdy = true;
    master_session_step(&ms);
    s_slave_rdy = false;
    step_until_settle(&ms);
    assert((s_write_count == 2) && (ms.state == MASTER_ST_WAIT_SLAVE_RDY));

    spi_frame_t ack_ping = { .ver = SPI_PROTO_VERSION, .type = SPI_FRAME_ACK, .seq = 0U, .cmd = CMD_PING, .len = 1U, .payload = { SPI_PROTO_PING_MAGIC } };
    fake_queue_slave_frame(&ack_ping);
    s_slave_rdy = true;
    step_until_settle(&ms);
    assert((ms.state == MASTER_ST_IDLE) && (strcmp(s_last_notify, "OK PING") == 0));

    /* BOOK on busy washer -> NACK(ERR_BUSY) must NOT retry */
    s_slave_rdy = false;
    s_write_count = 0;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"BOOK 2", 6U) == MASTER_OK);
    step_until_settle(&ms);
    spi_frame_t nack_busy = { .ver = SPI_PROTO_VERSION, .type = SPI_FRAME_NACK, .seq = 1U, .cmd = CMD_BOOK, .len = 1U, .payload = { SPI_NACK_BUSY } };
    fake_queue_slave_frame(&nack_busy);
    s_slave_rdy = true;
    step_until_settle(&ms);
    assert((ms.state == MASTER_ST_IDLE) && (s_write_count == 1) && (strcmp(s_last_notify, "NACK ERR_BUSY") == 0));

    /* TEST IDEMP 1: sends BOOK 1 twice with same SEQ=2 */
    s_slave_rdy = false;
    s_write_count = 0;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST IDEMP 1", 12U) == MASTER_OK);
    step_until_settle(&ms);
    assert((s_write_count == 1) && (s_last_tx[2] == 2U) && (s_last_tx[3] == CMD_BOOK));

    spi_frame_t ack_book = { .ver = SPI_PROTO_VERSION, .type = SPI_FRAME_ACK, .seq = 2U, .cmd = CMD_BOOK, .len = 3U, .payload = { 1U, LAUNDRY_ST_BOOKED, 30U } };
    fake_queue_slave_frame(&ack_book);
    s_slave_rdy = true;
    master_session_step(&ms);
    s_slave_rdy = false;
    step_until_settle(&ms);
    assert((s_write_count == 2) && (s_last_tx[2] == 2U));

    fake_queue_slave_frame(&ack_book);
    s_slave_rdy = true;
    step_until_settle(&ms);
    assert((ms.state == MASTER_ST_IDLE) && (strcmp(s_last_notify, "IDEMP OK M1 BOOKED") == 0));

    /* STAT with 2 machines */
    s_slave_rdy = false;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"STAT", 4U) == MASTER_OK);
    step_until_settle(&ms);
    spi_frame_t ack_stat = { .ver = SPI_PROTO_VERSION, .type = SPI_FRAME_ACK, .seq = 3U, .cmd = CMD_GET_STAT, .len = 6U,
                             .payload = { LAUNDRY_ST_BOOKED, 25U, LAUNDRY_ST_WASHING, 12U, 10U, 1U } };
    fake_queue_slave_frame(&ack_stat);
    s_slave_rdy = true;
    step_until_settle(&ms);
    assert((ms.state == MASTER_ST_IDLE) && (strcmp(s_last_notify, "M1:BOOKED(25) M2:WASH(12)") == 0));

    printf("[PASS] master_session V3.1 (CRC retry, ERR_BUSY no-retry, TEST IDEMP, 2-machine STAT)\n");
}

/* End-to-end integration test: Dev 1 master_session <-> Dev 2 slave_handler + laundry_ctrl */
static void run_e2e_cmd(master_session_t *ms, slave_handler_t *sh, const char *ble_text)
{
    int prev_writes = s_write_count;
    assert(master_session_enqueue_ble_raw(ms, (const uint8_t *)ble_text, strlen(ble_text)) == MASTER_OK);

    for (int round = 0; round < 32; round++) {
        step_until_settle(ms);
        if (ms->state == MASTER_ST_IDLE) {
            return;
        }
        if ((ms->state == MASTER_ST_WAIT_SLAVE_RDY) && (s_write_count > prev_writes)) {
            prev_writes = s_write_count;
            uint8_t ready = 0U;
            for (size_t i = 0U; i < s_last_tx_len; i++) {
                if (slave_handler_feed(sh, s_last_tx[i]) != 0U) {
                    ready = 1U;
                }
            }
            slave_handler_abort(sh);
            assert(ready == 1U);
            memcpy(s_rx_buf, slave_handler_resp(sh), SLAVE_RESP_LEN);
            s_rx_head   = 0U;
            s_rx_len    = SLAVE_RESP_LEN;
            s_slave_rdy = true;
            master_session_step(ms);
            s_slave_rdy = false;
        }
    }
    assert(ms->state == MASTER_ST_IDLE);
}

static void test_dev1_dev2_integration(void)
{
    uint8_t rb_buf[16];
    RING_BUFFER rb;
    uint8_t popped = 0U;
    assert(ring_buffer_init(&rb, rb_buf, sizeof(rb_buf)) == 1U);
    assert(ring_buffer_push(&rb, 0xA5U) == 1U);
    assert((ring_buffer_pop(&rb, &popped) == 1U) && (popped == 0xA5U));

    master_session_t ms;
    laundry_ctrl_t   lc;
    slave_handler_t  sh;
    fake_hal_reset();
    assert(master_session_init(&ms) == MASTER_OK);
    laundry_ctrl_init(&lc, s_fake_ms);
    slave_handler_init(&sh, &lc);

    run_e2e_cmd(&ms, &sh, "PING");
    assert(strcmp(s_last_notify, "OK PING") == 0);

    run_e2e_cmd(&ms, &sh, "BOOK 1");
    assert((strcmp(s_last_notify, "M1 BOOKED 30s") == 0) && (lc.machines[0].state == LAUNDRY_ST_BOOKED));

    run_e2e_cmd(&ms, &sh, "BOOK 1");
    assert(strcmp(s_last_notify, "NACK ERR_BUSY") == 0);

    run_e2e_cmd(&ms, &sh, "START 1 10");
    assert((strcmp(s_last_notify, "M1 WASH 10s") == 0) && (lc.machines[0].state == LAUNDRY_ST_WASHING));

    run_e2e_cmd(&ms, &sh, "EXT 1");
    assert((strcmp(s_last_notify, "M1 WASH 20s") == 0) && (lc.machines[0].rem_sec == 20U));

    run_e2e_cmd(&ms, &sh, "TEST IDEMP 2");
    assert((strcmp(s_last_notify, "IDEMP OK M2 BOOKED") == 0) && (lc.machines[1].state == LAUNDRY_ST_BOOKED));

    run_e2e_cmd(&ms, &sh, "STAT");
    assert(strcmp(s_last_notify, "M1:WASH(20) M2:BOOKED(30)") == 0);

    run_e2e_cmd(&ms, &sh, "TEST CRC");
    assert(strcmp(s_last_notify, "OK PING") == 0);

    run_e2e_cmd(&ms, &sh, "TEST NOISE");
    assert(strcmp(s_last_notify, "OK PING") == 0);

    run_e2e_cmd(&ms, &sh, "TEST VER");
    assert(strcmp(s_last_notify, "NACK ERR_UNSUPPORTED_VER") == 0);

    run_e2e_cmd(&ms, &sh, "TEST CMD");
    assert(strcmp(s_last_notify, "NACK ERR_UNKNOWN_CMD") == 0);

    run_e2e_cmd(&ms, &sh, "TEST BURST 10");
    assert(strncmp(s_last_notify, "BURST 10/10", 11U) == 0);

    run_e2e_cmd(&ms, &sh, "RESET 1");
    assert((strcmp(s_last_notify, "M1 IDLE 0s") == 0) && (lc.machines[0].state == LAUNDRY_ST_IDLE));

    printf("[PASS] Dev 1 <-> Dev 2 End-to-End Integration (ring_buffer + spi_proto + master_session + slave_handler + laundry_ctrl)\n");
}

int main(void)
{
    test_spi_proto();
    test_ble_parser_laundry();
    test_master_session_laundry();
    test_dev1_dev2_integration();
    printf("All Dev 1 + Dev 2 Laundry V3.1 integration self-tests PASSED!\n");
    return 0;
}
