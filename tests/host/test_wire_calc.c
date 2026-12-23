/*
 * Pure C99 Wire-Level Golden Vector & Log Trace Test.
 *
 * Mục đích:
 *   Kiểm chứng trực tiếp bằng C99 thuần các vector khung SPI đã "tính tay" sẵn
 *   (từng byte SOF, VER_TYPE, SEQ, CMD, LEN, PAYLOAD, CRC-16 Big-Endian)
 *   khi truyền dữ liệu từ BLE -> master_session -> MOSI và nhận MISO 16-byte về,
 *   đồng thời in đầy đủ log ra màn hình để đối chiếu.
 *
 * Build & Run:
 *   gcc -std=c99 -Wall -Wextra -Werror -Wshadow -Wconversion \
 *       -Ishared/include -Ihal/common -Ihal/mcu1 -Ihal/mcu2 \
 *       tests/host/test_wire_calc.c shared/src/spi_proto.c \
 *       shared/src/ble_cmd_parser.c shared/src/master_session.c \
 *       -o build/test_wire_calc && ./build/test_wire_calc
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
#include "master_session.h"
#include "spi_proto.h"

static uint32_t s_now_ms = 1000U;
static uint8_t  s_mosi_tx[64];
static size_t   s_mosi_len = 0U;
static uint8_t  s_miso_rx[SPI_PROTO_FIXED_READ_LEN];
static size_t   s_miso_idx = 0U;
static bool     s_xfer_done = false;
static bool     s_slave_rdy = false;
static bool     s_reading   = false;
static char     s_notify[64];

uint32_t hal_time_get_ms(void) { return s_now_ms; }

void hal_console_log(const char *line)
{
    printf("    [ESP32-LOG] %s\n", line);
}

void hal_ble_notify_status(const char *text)
{
    snprintf(s_notify, sizeof(s_notify), "%s", text);
    printf("    [BLE-NTFY ] \"%s\"\n", text);
}

void hal_spi_master_cs_low(void) {}

void hal_spi_master_cs_high(void)
{
    if (s_reading) {
        s_reading   = false;
        s_slave_rdy = false;
    }
}

bool hal_spi_master_is_slave_rdy(void) { return s_slave_rdy; }
void hal_spi_master_reset_rx_buf(void) { s_miso_idx = 0U; }

static void print_hex(const char *tag, const uint8_t *buf, size_t len)
{
    printf("    %-11s (%2zuB): ", tag, len);
    for (size_t i = 0U; i < len; i++) {
        printf("%02X%s", (unsigned)buf[i], (i + 1U < len) ? " " : "");
    }
    printf("\n");
}

hal_spi_status_t hal_spi_master_start_write(const uint8_t *tx_buf, size_t len)
{
    assert(len <= sizeof(s_mosi_tx));
    memcpy(s_mosi_tx, tx_buf, len);
    s_mosi_len  = len;
    s_xfer_done = true;
    print_hex("[MOSI-TX]", s_mosi_tx, s_mosi_len);
    return HAL_SPI_OK;
}

hal_spi_status_t hal_spi_master_start_read(size_t fixed_len)
{
    assert(fixed_len == SPI_PROTO_FIXED_READ_LEN);
    s_reading   = true;
    s_xfer_done = true;
    print_hex("[MISO-RX]", s_miso_rx, sizeof(s_miso_rx));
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
    if (s_miso_idx >= sizeof(s_miso_rx)) {
        return false;
    }
    *out_byte = s_miso_rx[s_miso_idx++];
    return true;
}

/* Tính tay độc lập CRC-16/CCITT-FALSE ngay trong test để kiểm tra chéo với spi_proto_crc16 */
static uint16_t hand_calc_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0U; i < len; i++) {
        crc = (uint16_t)(crc ^ ((uint16_t)data[i] << 8));
        for (uint8_t b = 0U; b < 8U; b++) {
            if ((crc & 0x8000U) != 0U) {
                crc = (uint16_t)(((uint32_t)crc << 1U) ^ 0x1021U);
            } else {
                crc = (uint16_t)((uint32_t)crc << 1U);
            }
        }
    }
    return crc;
}

static void settle_fsm(master_session_t *ms)
{
    for (int i = 0; i < 8; i++) {
        master_state_t prev = ms->state;
        master_session_step(ms);
        if (ms->state == prev) {
            break;
        }
    }
}

static void prepare_miso_frame(uint8_t type, uint8_t seq, uint8_t cmd,
                               const uint8_t *payload, uint8_t plen)
{
    memset(s_miso_rx, 0xFFU, sizeof(s_miso_rx));
    s_miso_rx[0] = 0xA5U;
    s_miso_rx[1] = (uint8_t)((0x01U << 4) | (type & 0x0FU));
    s_miso_rx[2] = seq;
    s_miso_rx[3] = cmd;
    s_miso_rx[4] = plen;
    if ((plen > 0U) && (payload != NULL)) {
        memcpy(&s_miso_rx[5], payload, plen);
    }
    uint16_t crc = hand_calc_crc16(s_miso_rx, (size_t)(5U + plen));
    s_miso_rx[5U + plen] = (uint8_t)((crc >> 8) & 0xFFU);
    s_miso_rx[6U + plen] = (uint8_t)(crc & 0xFFU);
    s_miso_idx  = 0U;
    s_slave_rdy = true;
}

static void verify_mosi_matches_hand_calc(const uint8_t *expected_hdr_payload, size_t hdr_plen)
{
    uint16_t exp_crc = hand_calc_crc16(expected_hdr_payload, hdr_plen);
    uint8_t  exp_full[48];
    memcpy(exp_full, expected_hdr_payload, hdr_plen);
    exp_full[hdr_plen]      = (uint8_t)((exp_crc >> 8) & 0xFFU);
    exp_full[hdr_plen + 1U] = (uint8_t)(exp_crc & 0xFFU);

    print_hex("[HAND-CALC]", exp_full, hdr_plen + 2U);
    assert(s_mosi_len == (hdr_plen + 2U));
    assert(memcmp(s_mosi_tx, exp_full, s_mosi_len) == 0);
    printf("    [VERIFY   ] MOSI bytes & CRC-16 (0x%04X) KHOP 100%% VOI TINH TAY!\n",
           (unsigned)exp_crc);
}

int main(void)
{
    master_session_t ms;
    assert(master_session_init(&ms) == MASTER_OK);

    printf("========================================================================\n");
    printf(" C99 WIRE-LEVEL HAND-CALCULATION & TRANSACTION LOG VERIFICATION (V3.0)\n");
    printf("========================================================================\n");

    /* Vector 1: PING (SEQ=0) -> [A5 11 00 01 00] + CRC16 */
    printf("\n[CASE 1] Truyen lenh: \"PING\" (SEQ=0)\n");
    const uint8_t exp_ping[] = { 0xA5U, 0x11U, 0x00U, 0x01U, 0x00U };
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"PING", 4U) == MASTER_OK);
    settle_fsm(&ms);
    verify_mosi_matches_hand_calc(exp_ping, sizeof(exp_ping));
    const uint8_t ack_ping_pl[] = { 0x55U };
    s_now_ms += 4U;
    prepare_miso_frame(SPI_FRAME_ACK, 0U, CMD_PING, ack_ping_pl, 1U);
    settle_fsm(&ms);
    assert(strcmp(s_notify, "OK PING") == 0);

    /* Vector 2: BOOK 1 (SEQ=1) -> [A5 11 01 03 01 01] + CRC16 */
    printf("\n[CASE 2] Truyen lenh: \"BOOK 1\" (SEQ=1)\n");
    const uint8_t exp_book1[] = { 0xA5U, 0x11U, 0x01U, 0x03U, 0x01U, 0x01U };
    s_now_ms += 10U;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"BOOK 1", 6U) == MASTER_OK);
    settle_fsm(&ms);
    verify_mosi_matches_hand_calc(exp_book1, sizeof(exp_book1));
    const uint8_t ack_book1_pl[] = { 1U, LAUNDRY_ST_BOOKED, 30U };
    s_now_ms += 5U;
    prepare_miso_frame(SPI_FRAME_ACK, 1U, CMD_BOOK, ack_book1_pl, 3U);
    settle_fsm(&ms);
    assert(strcmp(s_notify, "M1 BOOKED 30s") == 0);

    /* Vector 3: START 2 25 (SEQ=2) -> [A5 11 02 05 02 02 19] + CRC16 */
    printf("\n[CASE 3] Truyen lenh: \"START 2 25\" (SEQ=2, 25s = 0x19)\n");
    const uint8_t exp_start2[] = { 0xA5U, 0x11U, 0x02U, 0x05U, 0x02U, 0x02U, 0x19U };
    s_now_ms += 10U;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"START 2 25", 10U) == MASTER_OK);
    settle_fsm(&ms);
    verify_mosi_matches_hand_calc(exp_start2, sizeof(exp_start2));
    const uint8_t ack_start2_pl[] = { 2U, LAUNDRY_ST_WASHING, 25U };
    s_now_ms += 6U;
    prepare_miso_frame(SPI_FRAME_ACK, 2U, CMD_START, ack_start2_pl, 3U);
    settle_fsm(&ms);
    assert(strcmp(s_notify, "M2 WASH 25s") == 0);

    /* Vector 4: EXT 2 (SEQ=3) -> [A5 11 03 06 02 02 0A] + CRC16 */
    printf("\n[CASE 4] Truyen lenh: \"EXT 2\" (SEQ=3, +10s = 0x0A)\n");
    const uint8_t exp_ext2[] = { 0xA5U, 0x11U, 0x03U, 0x06U, 0x02U, 0x02U, 0x0AU };
    s_now_ms += 10U;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"EXT 2", 5U) == MASTER_OK);
    settle_fsm(&ms);
    verify_mosi_matches_hand_calc(exp_ext2, sizeof(exp_ext2));
    const uint8_t ack_ext2_pl[] = { 2U, LAUNDRY_ST_WASHING, 35U };
    s_now_ms += 5U;
    prepare_miso_frame(SPI_FRAME_ACK, 3U, CMD_EXTEND, ack_ext2_pl, 3U);
    settle_fsm(&ms);
    assert(strcmp(s_notify, "M2 WASH 35s") == 0);

    /* Vector 5: TEST CRC (SEQ=4) -> Lần 1 đảo bit0 CRC_LO, Lần 2 khôi phục CRC đúng cùng SEQ=4 */
    printf("\n[CASE 5] Truyen lenh Fault-Injection: \"TEST CRC\" (SEQ=4)\n");
    const uint8_t exp_ping4[] = { 0xA5U, 0x11U, 0x04U, 0x01U, 0x00U };
    uint16_t good_crc4 = hand_calc_crc16(exp_ping4, sizeof(exp_ping4));
    s_now_ms += 10U;
    assert(master_session_enqueue_ble_raw(&ms, (const uint8_t *)"TEST CRC", 8U) == MASTER_OK);
    settle_fsm(&ms);
    assert(s_mosi_len == 7U);
    assert(s_mosi_tx[5] == (uint8_t)((good_crc4 >> 8) & 0xFFU));
    assert(s_mosi_tx[6] == (uint8_t)((good_crc4 & 0xFFU) ^ 0x01U));
    printf("    [VERIFY   ] Lan 1 CRC bi dao 1 bit dung ky vong: 0x%02X%02X (CRC dung la 0x%04X)\n",
           (unsigned)s_mosi_tx[5], (unsigned)s_mosi_tx[6], (unsigned)good_crc4);

    const uint8_t nack_crc_pl[] = { SPI_NACK_CRC };
    s_now_ms += 3U;
    prepare_miso_frame(SPI_FRAME_NACK, 4U, CMD_PING, nack_crc_pl, 1U);
    settle_fsm(&ms);
    verify_mosi_matches_hand_calc(exp_ping4, sizeof(exp_ping4));

    s_now_ms += 4U;
    prepare_miso_frame(SPI_FRAME_ACK, 4U, CMD_PING, ack_ping_pl, 1U);
    settle_fsm(&ms);
    assert(strcmp(s_notify, "OK PING") == 0);

    printf("\n========================================================================\n");
    printf(" ALL C99 WIRE-LEVEL HAND-CALCULATION VECTORS PASSED!\n");
    printf("========================================================================\n");
    return 0;
}
