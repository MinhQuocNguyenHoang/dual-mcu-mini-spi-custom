#include "master_session.h"

#include <stdio.h>
#include <string.h>

#include "hal_ble_notify.h"
#include "hal_console.h"
#include "hal_spi_master.h"
#include "hal_time.h"

#define MASTER_LOG_BUF_SIZE (256U)
#define MASTER_NOTIFY_BUF_SIZE (64U)
#define MASTER_NOISE_PREFIX_LEN (4U)

static const uint8_t s_noise_prefix[MASTER_NOISE_PREFIX_LEN] = {
    0x00U, 0xFFU, 0x12U, 0x34U};

static const char *spi_type_str(uint8_t type)
{
    switch (type)
    {
    case SPI_FRAME_REQ:
        return "REQ";
    case SPI_FRAME_ACK:
        return "ACK";
    case SPI_FRAME_NACK:
        return "NACK";
    default:
        return "UNK";
    }
}

static void format_hex_bytes(char *dst, size_t dst_cap, const uint8_t *buf, size_t len)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0U;

    if ((dst == NULL) || (dst_cap == 0U))
    {
        return;
    }

    for (size_t i = 0U; i < len; i++)
    {
        size_t need = (i > 0U) ? 3U : 2U;
        if ((pos + need + 1U) > dst_cap)
        {
            break;
        }
        if (i > 0U)
        {
            dst[pos++] = ' ';
        }
        dst[pos++] = hex[(buf[i] >> 4) & 0x0FU];
        dst[pos++] = hex[buf[i] & 0x0FU];
    }
    dst[pos] = '\0';
}

static bool is_batch_test(ble_test_kind_t kind)
{
    return (kind == BLE_TEST_BURST) || (kind == BLE_TEST_FLOOD);
}

static void log_spi_tx_frame(const master_session_t *ctx, uint32_t now_ms)
{
    char hex_buf[140];
    char log_line[MASTER_LOG_BUF_SIZE];

    if (is_batch_test(ctx->active_cmd.test_kind))
    {
        return;
    }

    format_hex_bytes(hex_buf, sizeof(hex_buf), ctx->tx_buf, ctx->tx_len);

    size_t foff = (ctx->active_cmd.test_kind == BLE_TEST_NOISE) ? MASTER_NOISE_PREFIX_LEN : 0U;
    uint8_t ver = (ctx->tx_len > (foff + 1U)) ? (uint8_t)((ctx->tx_buf[foff + 1U] >> 4) & 0x0FU) : 0U;
    uint8_t type = (ctx->tx_len > (foff + 1U)) ? (uint8_t)(ctx->tx_buf[foff + 1U] & 0x0FU) : 0U;
    uint8_t seq = (ctx->tx_len > (foff + 2U)) ? ctx->tx_buf[foff + 2U] : 0U;
    uint8_t cmd = (ctx->tx_len > (foff + 3U)) ? ctx->tx_buf[foff + 3U] : 0U;
    uint8_t plen = (ctx->tx_len > (foff + 4U)) ? ctx->tx_buf[foff + 4U] : 0U;
    uint16_t crc = (ctx->tx_len >= 2U)
                       ? (uint16_t)(((uint16_t)ctx->tx_buf[ctx->tx_len - 2U] << 8) |
                                    ctx->tx_buf[ctx->tx_len - 1U])
                       : 0U;

    const char *tag = "";
    if (ctx->crc_corrupted)
    {
        tag = " [BAD_CRC_INJECT]";
    }
    else if (ctx->active_cmd.test_kind == BLE_TEST_NOISE)
    {
        tag = " [NOISE+FRAME]";
    }
    else if (ctx->active_cmd.test_kind == BLE_TEST_VER)
    {
        tag = " [BAD_VER]";
    }
    else if (ctx->active_cmd.test_kind == BLE_TEST_CMD)
    {
        tag = " [BAD_CMD]";
    }
    else if (ctx->idemp_second_pass)
    {
        tag = " [DUP_SEQ]";
    }

    snprintf(log_line, sizeof(log_line),
             "[%lums][SPI_TX] (%uB) %s | VER=%u TYPE=%s SEQ=%u CMD=0x%02X LEN=%u CRC=0x%04X%s",
             (unsigned long)now_ms,
             (unsigned)ctx->tx_len,
             hex_buf,
             (unsigned)ver,
             spi_type_str(type),
             (unsigned)seq,
             (unsigned)cmd,
             (unsigned)plen,
             (unsigned)crc,
             tag);
    hal_console_log(log_line);
}

static void log_spi_rx_frame(const master_session_t *ctx,
                             uint32_t now_ms,
                             const uint8_t *raw,
                             size_t raw_len,
                             const spi_frame_t *resp,
                             const char *err_reason)
{
    char hex_buf[64];
    char log_line[MASTER_LOG_BUF_SIZE];

    if (is_batch_test(ctx->active_cmd.test_kind))
    {
        return;
    }

    if (err_reason != NULL)
    {
        format_hex_bytes(hex_buf, sizeof(hex_buf), raw, raw_len);
        snprintf(log_line, sizeof(log_line),
                 "[%lums][SPI_RX][%s] (%uB) %s",
                 (unsigned long)now_ms,
                 err_reason,
                 (unsigned)raw_len,
                 hex_buf);
        hal_console_log(log_line);
        return;
    }

    size_t frame_len = (size_t)SPI_PROTO_MIN_FRAME_SIZE + (size_t)resp->len;
    if (frame_len > raw_len)
    {
        frame_len = raw_len;
    }
    format_hex_bytes(hex_buf, sizeof(hex_buf), raw, frame_len);
    uint16_t crc = (frame_len >= 2U)
                       ? (uint16_t)(((uint16_t)raw[frame_len - 2U] << 8) | raw[frame_len - 1U])
                       : 0U;

    snprintf(log_line, sizeof(log_line),
             "[%lums][SPI_RX] (%uB/%uB) %s | VER=%u TYPE=%s SEQ=%u CMD=0x%02X LEN=%u CRC=0x%04X (OK)",
             (unsigned long)now_ms,
             (unsigned)frame_len,
             (unsigned)raw_len,
             hex_buf,
             (unsigned)resp->ver,
             spi_type_str(resp->type),
             (unsigned)resp->seq,
             (unsigned)resp->cmd,
             (unsigned)resp->len,
             (unsigned)crc);
    hal_console_log(log_line);
}

/* Assert CS and kick off non-blocking SPI write */
static bool kick_spi_write(master_session_t *ctx, uint32_t now_ms)
{
    log_spi_tx_frame(ctx, now_ms);
    hal_spi_master_cs_low();
    if (hal_spi_master_start_write(ctx->tx_buf, ctx->tx_len) == HAL_SPI_OK)
    {
        ctx->phase_start_ms = now_ms;
        ctx->state = MASTER_ST_WAIT_TX_DONE;
        return true;
    }

    hal_spi_master_cs_high();
    return false;
}

/* Encode active_cmd into tx_buf, applying fault injection if a TEST mode is active */
static bool build_tx_frame(master_session_t *ctx)
{
    spi_frame_t req;
    memset(&req, 0, sizeof(req));

    req.ver = (ctx->active_cmd.test_kind == BLE_TEST_VER) ? 0x02U : SPI_PROTO_VERSION;
    req.type = (uint8_t)SPI_FRAME_REQ;
    req.seq = ctx->active_seq;
    req.cmd = (ctx->active_cmd.test_kind == BLE_TEST_CMD) ? 0x7FU : (uint8_t)ctx->active_cmd.cmd;
    if (ctx->active_cmd.test_kind == BLE_TEST_FLOOD)
    {
        req.len = BLE_FLOOD_PAYLOAD_LEN;
        for (uint8_t i = 0U; i < BLE_FLOOD_PAYLOAD_LEN; i++)
        {
            req.payload[i] = (uint8_t)(0xA0U + i);
        }
    }
    else
    {
        req.len = ctx->active_cmd.payload_len;
        if (req.len > 0U)
        {
            memcpy(req.payload, ctx->active_cmd.payload, req.len);
        }
    }

    ctx->crc_corrupted = false;

    if (ctx->active_cmd.test_kind == BLE_TEST_NOISE)
    {
        /* Prepend garbage bytes to test STM32 SOF resynchronization */
        memcpy(ctx->tx_buf, s_noise_prefix, MASTER_NOISE_PREFIX_LEN);
        size_t flen = spi_proto_encode(&req,
                                       &ctx->tx_buf[MASTER_NOISE_PREFIX_LEN],
                                       sizeof(ctx->tx_buf) - MASTER_NOISE_PREFIX_LEN);
        if (flen == 0U)
        {
            return false;
        }
        ctx->tx_len = MASTER_NOISE_PREFIX_LEN + flen;
        return true;
    }

    ctx->tx_len = spi_proto_encode(&req, ctx->tx_buf, sizeof(ctx->tx_buf));
    if (ctx->tx_len == 0U)
    {
        return false;
    }

    /* Corrupt 1 CRC bit on the first attempt; retry restores it with the same SEQ */
    if (ctx->active_cmd.test_kind == BLE_TEST_CRC)
    {
        ctx->tx_buf[ctx->tx_len - 1U] ^= 0x01U;
        ctx->crc_corrupted = true;
    }

    return true;
}

/* Track stats for TEST BURST and launch next packet until the burst finishes */
static void finish_burst_packet(master_session_t *ctx, uint32_t now_ms, bool ok)
{
    char log_line[MASTER_LOG_BUF_SIZE];
    char notify_line[MASTER_NOTIFY_BUF_SIZE];

    ctx->burst_done++;
    if (ok)
    {
        uint32_t rtt = (uint32_t)(now_ms - ctx->tx_start_ms);
        ctx->burst_ok++;
        ctx->burst_rtt_sum += rtt;
        if (rtt < ctx->burst_rtt_min)
        {
            ctx->burst_rtt_min = rtt;
        }
        if (rtt > ctx->burst_rtt_max)
        {
            ctx->burst_rtt_max = rtt;
        }
    }
    else
    {
        ctx->burst_fail++;
    }

    if (ctx->burst_done < ctx->burst_total)
    {
        ctx->active_seq = ctx->next_seq++;
        ctx->retry_count = 0U;
        ctx->tx_start_ms = now_ms;

        if (build_tx_frame(ctx) && kick_spi_write(ctx, now_ms))
        {
            return;
        }
        ctx->burst_fail++;
        ctx->burst_done++;
    }

    uint32_t avg = (ctx->burst_ok > 0U) ? (ctx->burst_rtt_sum / ctx->burst_ok) : 0U;
    uint32_t min = (ctx->burst_ok > 0U) ? ctx->burst_rtt_min : 0U;

    if (ctx->active_cmd.test_kind == BLE_TEST_FLOOD)
    {
        uint32_t total_bytes = (uint32_t)ctx->burst_total *
                               ((uint32_t)SPI_PROTO_MIN_FRAME_SIZE + (uint32_t)BLE_FLOOD_PAYLOAD_LEN);
        snprintf(log_line, sizeof(log_line),
                 "[%lums][TEST_FLOOD] %u/%u OK FAIL=%u | SENT=%luB (vs 128B RB) | OVF=%uB | RTT avg=%lums | MODE=%s DLY=%ums",
                 (unsigned long)now_ms,
                 (unsigned)ctx->burst_ok,
                 (unsigned)ctx->burst_total,
                 (unsigned)ctx->burst_fail,
                 (unsigned long)total_bytes,
                 (unsigned)ctx->flood_last_ovf,
                 (unsigned long)avg,
                 ctx->use_slave_rdy ? "RDY" : "NORDY",
                 (unsigned)ctx->slave_delay_ms);
        hal_console_log(log_line);

        snprintf(notify_line, sizeof(notify_line),
                 "FLOOD %u/%u %luB OVF=%uB",
                 (unsigned)ctx->burst_ok,
                 (unsigned)ctx->burst_total,
                 (unsigned long)total_bytes,
                 (unsigned)ctx->flood_last_ovf);
        hal_ble_notify_status(notify_line);
    }
    else
    {
        snprintf(log_line, sizeof(log_line),
                 "[%lums][TEST_BURST] %u/%u OK FAIL=%u | RTT min=%lums avg=%lums max=%lums | MODE=%s DLY=%ums",
                 (unsigned long)now_ms,
                 (unsigned)ctx->burst_ok,
                 (unsigned)ctx->burst_total,
                 (unsigned)ctx->burst_fail,
                 (unsigned long)min,
                 (unsigned long)avg,
                 (unsigned long)ctx->burst_rtt_max,
                 ctx->use_slave_rdy ? "RDY" : "NORDY",
                 (unsigned)ctx->slave_delay_ms);
        hal_console_log(log_line);

        snprintf(notify_line, sizeof(notify_line),
                 "BURST %u/%u AVG=%lums",
                 (unsigned)ctx->burst_ok,
                 (unsigned)ctx->burst_total,
                 (unsigned long)avg);
        hal_ble_notify_status(notify_line);
    }

    ctx->state = MASTER_ST_IDLE;
}

/* Retry with the same SEQ up to MASTER_MAX_RETRIES times, otherwise report failure */
static void handle_retry_or_fail(master_session_t *ctx, uint32_t now_ms, const char *reason)
{
    char log_line[MASTER_LOG_BUF_SIZE];
    char notify_line[MASTER_NOTIFY_BUF_SIZE];

    /* In NO_SLAVE_RDY flood mode, push all N frames back-to-back without retrying to expose rx_rb overflow */
    bool allow_retry = !((ctx->active_cmd.test_kind == BLE_TEST_FLOOD) && (!ctx->use_slave_rdy));

    while (allow_retry && (ctx->retry_count < MASTER_MAX_RETRIES))
    {
        ctx->retry_count++;

        if (ctx->crc_corrupted)
        {
            ctx->tx_buf[ctx->tx_len - 1U] ^= 0x01U;
            ctx->crc_corrupted = false;
        }

        if (!is_batch_test(ctx->active_cmd.test_kind))
        {
            snprintf(log_line, sizeof(log_line),
                     "[%lums][RETRY]  SEQ=%u CMD=%s ATTEMPT=%u/%u REASON=%s",
                     (unsigned long)now_ms,
                     (unsigned)ctx->active_seq,
                     spi_cmd_str(ctx->active_cmd.cmd),
                     (unsigned)(ctx->retry_count + 1U),
                     (unsigned)(MASTER_MAX_RETRIES + 1U),
                     reason);
            hal_console_log(log_line);
        }

        if (kick_spi_write(ctx, now_ms))
        {
            return;
        }
        reason = "SPI_START_FAIL";
    }

    if (is_batch_test(ctx->active_cmd.test_kind))
    {
        finish_burst_packet(ctx, now_ms, false);
        return;
    }

    snprintf(log_line, sizeof(log_line),
             "[%lums][ERROR]  SEQ=%u CMD=%s REASON=%s",
             (unsigned long)now_ms,
             (unsigned)ctx->active_seq,
             spi_cmd_str(ctx->active_cmd.cmd),
             reason);
    hal_console_log(log_line);

    snprintf(notify_line, sizeof(notify_line), "ERR %s", reason);
    hal_ble_notify_status(notify_line);

    ctx->state = MASTER_ST_IDLE;
}

/* Decode a valid ACK/NACK frame, print console result, and push BLE notify */
static void handle_valid_response(master_session_t *ctx, const spi_frame_t *resp, uint32_t now_ms)
{
    char log_line[MASTER_LOG_BUF_SIZE];
    char notify_line[MASTER_NOTIFY_BUF_SIZE];
    uint32_t rtt_ms = (uint32_t)(now_ms - ctx->tx_start_ms);

    if (resp->type == (uint8_t)SPI_FRAME_NACK)
    {
        spi_nack_err_t err = (resp->len >= 1U)
                                 ? (spi_nack_err_t)resp->payload[0]
                                 : SPI_NACK_EXEC_FAILED;

        /* Only retry transient link corruption (CRC); do not retry business errors like ERR_BUSY */
        if (err == SPI_NACK_CRC)
        {
            handle_retry_or_fail(ctx, now_ms, spi_nack_err_str(err));
            return;
        }

        snprintf(log_line, sizeof(log_line),
                 "[%lums][ERROR]  SEQ=%u CMD=0x%02X STATUS=NACK REASON=%s",
                 (unsigned long)now_ms,
                 (unsigned)resp->seq,
                 (unsigned)resp->cmd,
                 spi_nack_err_str(err));
        hal_console_log(log_line);

        snprintf(notify_line, sizeof(notify_line), "NACK %s", spi_nack_err_str(err));
        hal_ble_notify_status(notify_line);
        ctx->state = MASTER_ST_IDLE;
        return;
    }

    if (ctx->active_cmd.test_kind == BLE_TEST_FLOOD)
    {
        if (resp->len >= 2U)
        {
            ctx->flood_last_ovf = resp->payload[1];
        }
        finish_burst_packet(ctx, now_ms, true);
        return;
    }

    if (ctx->active_cmd.test_kind == BLE_TEST_BURST)
    {
        finish_burst_packet(ctx, now_ms, true);
        return;
    }

    switch ((spi_cmd_t)resp->cmd)
    {
    case CMD_PING:
    {
        uint8_t magic = (resp->len >= 1U) ? resp->payload[0] : 0U;
        snprintf(log_line, sizeof(log_line),
                 "[%lums][RESULT] SEQ=%u CMD=PING STATUS=ACK MAGIC=0x%02X RTT=%lums",
                 (unsigned long)now_ms,
                 (unsigned)resp->seq,
                 (unsigned)magic,
                 (unsigned long)rtt_ms);
        hal_console_log(log_line);
        hal_ble_notify_status("OK PING");
        break;
    }

    case CMD_GET_STAT:
    {
        uint8_t s1 = (resp->len >= 1U) ? resp->payload[0] : 0U;
        uint8_t t1 = (resp->len >= 2U) ? resp->payload[1] : 0U;
        uint8_t s2 = (resp->len >= 3U) ? resp->payload[2] : 0U;
        uint8_t t2 = (resp->len >= 4U) ? resp->payload[3] : 0U;
        uint8_t rx_ok = (resp->len >= 5U) ? resp->payload[4] : 0U;
        uint8_t rx_err = (resp->len >= 6U) ? resp->payload[5] : 0U;

        snprintf(log_line, sizeof(log_line),
                 "[%lums][STAT]   SEQ=%u M1=%s(%us) M2=%s(%us) OK=%u ERR=%u RTT=%lums",
                 (unsigned long)now_ms,
                 (unsigned)resp->seq,
                 spi_laundry_state_str(s1), (unsigned)t1,
                 spi_laundry_state_str(s2), (unsigned)t2,
                 (unsigned)rx_ok,
                 (unsigned)rx_err,
                 (unsigned long)rtt_ms);
        hal_console_log(log_line);

        snprintf(notify_line, sizeof(notify_line),
                 "M1:%s(%u) M2:%s(%u)",
                 spi_laundry_state_str(s1), (unsigned)t1,
                 spi_laundry_state_str(s2), (unsigned)t2);
        hal_ble_notify_status(notify_line);
        break;
    }

    case CMD_BOOK:
    case CMD_CANCEL:
    case CMD_START:
    case CMD_EXTEND:
    case CMD_RESET:
    {
        uint8_t id = (resp->len >= 1U) ? resp->payload[0] : 0U;
        uint8_t st = (resp->len >= 2U) ? resp->payload[1] : 0U;
        uint8_t sec = (resp->len >= 3U) ? resp->payload[2] : 0U;

        /* For TEST IDEMP, resend the exact same BOOK frame to confirm slave replays cached ACK */
        if (ctx->active_cmd.test_kind == BLE_TEST_IDEMP)
        {
            if (!ctx->idemp_second_pass)
            {
                snprintf(log_line, sizeof(log_line),
                         "[%lums][TEST_IDEMP] pass 1/2 SEQ=%u M%u=%s(%us) -> resending duplicate SEQ",
                         (unsigned long)now_ms,
                         (unsigned)resp->seq,
                         (unsigned)id,
                         spi_laundry_state_str(st),
                         (unsigned)sec);
                hal_console_log(log_line);

                ctx->idemp_second_pass = true;
                ctx->retry_count = 0U;
                ctx->tx_start_ms = now_ms;
                if (!kick_spi_write(ctx, now_ms))
                {
                    handle_retry_or_fail(ctx, now_ms, "SPI_START_FAIL");
                }
                return;
            }

            snprintf(log_line, sizeof(log_line),
                     "[%lums][TEST_IDEMP] pass 2/2 SEQ=%u M%u=%s(%us) (cached ACK verified) RTT=%lums",
                     (unsigned long)now_ms,
                     (unsigned)resp->seq,
                     (unsigned)id,
                     spi_laundry_state_str(st),
                     (unsigned)sec,
                     (unsigned long)rtt_ms);
            hal_console_log(log_line);

            snprintf(notify_line, sizeof(notify_line), "IDEMP OK M%u %s",
                     (unsigned)id, spi_laundry_state_str(st));
            hal_ble_notify_status(notify_line);
            break;
        }

        snprintf(log_line, sizeof(log_line),
                 "[%lums][RESULT] SEQ=%u CMD=%s STATUS=ACK M%u=%s(%us) RTT=%lums",
                 (unsigned long)now_ms,
                 (unsigned)resp->seq,
                 spi_cmd_str((spi_cmd_t)resp->cmd),
                 (unsigned)id,
                 spi_laundry_state_str(st),
                 (unsigned)sec,
                 (unsigned long)rtt_ms);
        hal_console_log(log_line);

        snprintf(notify_line, sizeof(notify_line), "M%u %s %us",
                 (unsigned)id, spi_laundry_state_str(st), (unsigned)sec);
        hal_ble_notify_status(notify_line);
        break;
    }

    case CMD_SET_MODE:
    {
        uint8_t use_rdy = (resp->len >= 1U) ? resp->payload[0] : 1U;
        uint8_t delay_ms = (resp->len >= 2U) ? resp->payload[1] : 0U;

        ctx->use_slave_rdy = (use_rdy != 0U);
        ctx->slave_delay_ms = delay_ms;

        snprintf(log_line, sizeof(log_line),
                 "[%lums][RESULT] SEQ=%u CMD=MODE STATUS=ACK SLAVE_RDY=%s SLAVE_BUSY=%ums RTT=%lums",
                 (unsigned long)now_ms,
                 (unsigned)resp->seq,
                 ctx->use_slave_rdy ? "ON" : "OFF",
                 (unsigned)ctx->slave_delay_ms,
                 (unsigned long)rtt_ms);
        hal_console_log(log_line);

        snprintf(notify_line, sizeof(notify_line), "MODE %s DLY=%ums",
                 ctx->use_slave_rdy ? "RDY" : "NORDY",
                 (unsigned)ctx->slave_delay_ms);
        hal_ble_notify_status(notify_line);
        break;
    }

    default:
        snprintf(log_line, sizeof(log_line),
                 "[%lums][RESULT] SEQ=%u CMD=0x%02X STATUS=ACK RTT=%lums",
                 (unsigned long)now_ms,
                 (unsigned)resp->seq,
                 (unsigned)resp->cmd,
                 (unsigned long)rtt_ms);
        hal_console_log(log_line);
        break;
    }

    ctx->state = MASTER_ST_IDLE;
}

/* Dequeue next pending command and start the Write phase */
static void start_next_request(master_session_t *ctx, uint32_t now_ms)
{
    char log_line[MASTER_LOG_BUF_SIZE];

    ctx->active_cmd = ctx->cmd_queue[ctx->q_tail];
    ctx->q_tail = (uint8_t)((ctx->q_tail + 1U) % MASTER_CMD_QUEUE_DEPTH);
    ctx->q_count--;

    ctx->active_seq = ctx->next_seq++;
    ctx->retry_count = 0U;
    ctx->tx_start_ms = now_ms;
    ctx->idemp_second_pass = false;

    if (is_batch_test(ctx->active_cmd.test_kind))
    {
        ctx->burst_total = ctx->active_cmd.test_param;
        ctx->burst_done = 0U;
        ctx->burst_ok = 0U;
        ctx->burst_fail = 0U;
        ctx->burst_rtt_min = 0xFFFFFFFFU;
        ctx->burst_rtt_max = 0U;
        ctx->burst_rtt_sum = 0U;
        ctx->flood_last_ovf = 0U;

        if (ctx->active_cmd.test_kind == BLE_TEST_FLOOD)
        {
            uint32_t total_bytes = (uint32_t)ctx->burst_total *
                                   ((uint32_t)SPI_PROTO_MIN_FRAME_SIZE + (uint32_t)BLE_FLOOD_PAYLOAD_LEN);
            snprintf(log_line, sizeof(log_line),
                     "[%lums][TEST_FLOOD] streaming %u x 31B = %luB (STM32 rx_rb=128B) | MODE=%s DLY=%ums",
                     (unsigned long)now_ms,
                     (unsigned)ctx->burst_total,
                     (unsigned long)total_bytes,
                     ctx->use_slave_rdy ? "RDY" : "NORDY",
                     (unsigned)ctx->slave_delay_ms);
        }
        else
        {
            snprintf(log_line, sizeof(log_line),
                     "[%lums][TEST_BURST] starting %u frames...",
                     (unsigned long)now_ms,
                     (unsigned)ctx->burst_total);
        }
        hal_console_log(log_line);
    }

    if (!build_tx_frame(ctx))
    {
        snprintf(log_line, sizeof(log_line),
                 "[%lums][ERROR]  SEQ=%u CMD=%s REASON=ENCODE_FAILED",
                 (unsigned long)now_ms,
                 (unsigned)ctx->active_seq,
                 spi_cmd_str(ctx->active_cmd.cmd));
        hal_console_log(log_line);
        ctx->state = MASTER_ST_IDLE;
        return;
    }

    if (!is_batch_test(ctx->active_cmd.test_kind))
    {
        snprintf(log_line, sizeof(log_line),
                 "[%lums][TX_REQ] SEQ=%u CMD=%s LEN=%u%s",
                 (unsigned long)now_ms,
                 (unsigned)ctx->active_seq,
                 spi_cmd_str(ctx->active_cmd.cmd),
                 (unsigned)ctx->active_cmd.payload_len,
                 (ctx->active_cmd.test_kind != BLE_TEST_NONE) ? " [TEST]" : "");
        hal_console_log(log_line);
    }

    if (!kick_spi_write(ctx, now_ms))
    {
        handle_retry_or_fail(ctx, now_ms, "SPI_START_FAIL");
    }
}

master_status_t master_session_init(master_session_t *ctx)
{
    if (ctx == NULL)
    {
        return MASTER_ERR_INVALID_ARG;
    }

    memset(ctx, 0, sizeof(*ctx));
    ctx->state = MASTER_ST_IDLE;
    ctx->use_slave_rdy = true;
    ctx->slave_delay_ms = 0U;
    spi_parser_init(&ctx->parser);
    return MASTER_OK;
}

/* Parse incoming BLE command and push it into the static FIFO queue */
master_status_t master_session_enqueue_ble_raw(master_session_t *ctx, const uint8_t *data, size_t len)
{
    ble_parsed_cmd_t parsed;
    char log_line[MASTER_LOG_BUF_SIZE];

    if (ctx == NULL)
    {
        return MASTER_ERR_INVALID_ARG;
    }

    uint32_t now_ms = hal_time_get_ms();
    ble_parse_status_t pst = ble_cmd_parse(data, len, &parsed);
    if (pst != BLE_PARSE_OK)
    {
        snprintf(log_line, sizeof(log_line),
                 "[%lums][ERROR]  BLE_PARSE REASON=%s",
                 (unsigned long)now_ms,
                 ble_parse_status_str(pst));
        hal_console_log(log_line);
        hal_ble_notify_status(ble_parse_status_str(pst));
        return MASTER_ERR_PARSE_FAILED;
    }

    if (ctx->q_count >= MASTER_CMD_QUEUE_DEPTH)
    {
        snprintf(log_line, sizeof(log_line),
                 "[%lums][WARN]   BUSY (queue full, max=%u)",
                 (unsigned long)now_ms,
                 (unsigned)MASTER_CMD_QUEUE_DEPTH);
        hal_console_log(log_line);
        hal_ble_notify_status("WARN BUSY");
        return MASTER_ERR_QUEUE_FULL;
    }

    ctx->cmd_queue[ctx->q_head] = parsed;
    ctx->q_head = (uint8_t)((ctx->q_head + 1U) % MASTER_CMD_QUEUE_DEPTH);
    ctx->q_count++;
    return MASTER_OK;
}

/* Run one step of the 2-phase SPI Master FSM (IDLE -> TX -> SLAVE_RDY -> RX) */
void master_session_step(master_session_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }

    uint32_t now_ms = hal_time_get_ms();

    switch (ctx->state)
    {
    case MASTER_ST_IDLE:
        if (ctx->q_count > 0U)
        {
            start_next_request(ctx, now_ms);
        }
        break;

    case MASTER_ST_WAIT_TX_DONE:
        if (hal_spi_master_poll_done())
        {
            hal_spi_master_cs_high();
            ctx->phase_start_ms = now_ms;
            ctx->state = MASTER_ST_WAIT_SLAVE_RDY;
        }
        else if ((uint32_t)(now_ms - ctx->phase_start_ms) >= MASTER_SPI_XFER_TIMEOUT_MS)
        {
            hal_spi_master_cs_high();
            handle_retry_or_fail(ctx, now_ms, "TX_TIMEOUT");
        }
        break;

    case MASTER_ST_WAIT_SLAVE_RDY:
    {
        /* CMD_SET_MODE always uses SLAVE_RDY so switching modes never deadlocks */
        bool use_rdy_now = ctx->use_slave_rdy || (ctx->active_cmd.cmd == CMD_SET_MODE);
        uint32_t waited_ms = (uint32_t)(now_ms - ctx->phase_start_ms);

        if (use_rdy_now)
        {
            if (hal_spi_master_is_slave_rdy())
            {
                if (!is_batch_test(ctx->active_cmd.test_kind))
                {
                    char rdy_log[128];
                    snprintf(rdy_log, sizeof(rdy_log),
                             "[%lums][SLAVE_RDY] HIGH (wait=%lums) -> Phase 2 Read (%uB)",
                             (unsigned long)now_ms,
                             (unsigned long)waited_ms,
                             (unsigned)SPI_PROTO_FIXED_READ_LEN);
                    hal_console_log(rdy_log);
                }
                hal_spi_master_reset_rx_buf();
                hal_spi_master_cs_low();
                if (hal_spi_master_start_read(SPI_PROTO_FIXED_READ_LEN) == HAL_SPI_OK)
                {
                    ctx->phase_start_ms = now_ms;
                    ctx->state = MASTER_ST_WAIT_RX_DONE;
                }
                else
                {
                    hal_spi_master_cs_high();
                    handle_retry_or_fail(ctx, now_ms, "READ_START_FAIL");
                }
            }
            else if (waited_ms >= MASTER_SLAVE_RDY_TIMEOUT_MS)
            {
                handle_retry_or_fail(ctx, now_ms, "TIMEOUT");
            }
        }
        else
        {
            /* NO SLAVE_RDY mode:
             *  - Normal/BURST: fixed blind delay (20 ms) before Phase 2 Read
             *  - TEST FLOOD: 0 ms wait (continuous flood exceeding STM32 128B rx_rb to prove overwrite/overflow) */
            uint32_t blind_wait_ms = (ctx->active_cmd.test_kind == BLE_TEST_FLOOD)
                                         ? 0U
                                         : MASTER_NORDY_FIXED_WAIT_MS;
            if (waited_ms >= blind_wait_ms)
            {
                if (!is_batch_test(ctx->active_cmd.test_kind))
                {
                    char bypass_log[128];
                    snprintf(bypass_log, sizeof(bypass_log),
                             "[%lums][NO_SLAVE_RDY] Fixed wait %lums done (ignore PB0) -> Phase 2 Read (%uB)",
                             (unsigned long)now_ms,
                             (unsigned long)waited_ms,
                             (unsigned)SPI_PROTO_FIXED_READ_LEN);
                    hal_console_log(bypass_log);
                }
                hal_spi_master_reset_rx_buf();
                hal_spi_master_cs_low();
                if (hal_spi_master_start_read(SPI_PROTO_FIXED_READ_LEN) == HAL_SPI_OK)
                {
                    ctx->phase_start_ms = now_ms;
                    ctx->state = MASTER_ST_WAIT_RX_DONE;
                }
                else
                {
                    hal_spi_master_cs_high();
                    handle_retry_or_fail(ctx, now_ms, "READ_START_FAIL");
                }
            }
        }
        break;
    }

    case MASTER_ST_WAIT_RX_DONE:
        if (hal_spi_master_poll_done())
        {
            uint8_t b = 0U;
            uint8_t rx_raw[SPI_PROTO_FIXED_READ_LEN];
            size_t rx_raw_len = 0U;
            spi_frame_t resp;
            spi_parse_result_t res = PROTO_PARSE_IN_PROGRESS;

            hal_spi_master_cs_high();
            spi_parser_reset(&ctx->parser);

            while ((rx_raw_len < sizeof(rx_raw)) && hal_spi_master_pop_rx_byte(&b))
            {
                rx_raw[rx_raw_len++] = b;
            }

            /* First byte in Read phase must be SOF (0xA5); 0xFF/0x00 usually means disconnected MISO */
            if ((rx_raw_len == 0U) || (rx_raw[0] != SPI_PROTO_SOF))
            {
                log_spi_rx_frame(ctx, now_ms, rx_raw, rx_raw_len, NULL, "BAD_SOF");
                handle_retry_or_fail(ctx, now_ms, "BAD_SOF");
                break;
            }

            for (size_t i = 0U; (i < rx_raw_len) && (res == PROTO_PARSE_IN_PROGRESS); i++)
            {
                res = spi_parser_feed_byte(&ctx->parser, rx_raw[i], &resp);
            }

            if ((res == PROTO_PARSE_FRAME_OK) &&
                ((resp.type == (uint8_t)SPI_FRAME_ACK) || (resp.type == (uint8_t)SPI_FRAME_NACK)) &&
                (resp.seq == ctx->active_seq))
            {
                log_spi_rx_frame(ctx, now_ms, rx_raw, rx_raw_len, &resp, NULL);
                handle_valid_response(ctx, &resp, now_ms);
            }
            else
            {
                log_spi_rx_frame(ctx, now_ms, rx_raw, rx_raw_len, NULL, "BAD_FRAME");
                handle_retry_or_fail(ctx, now_ms, "BAD_FRAME");
            }
        }
        else if ((uint32_t)(now_ms - ctx->phase_start_ms) >= MASTER_SPI_XFER_TIMEOUT_MS)
        {
            hal_spi_master_cs_high();
            handle_retry_or_fail(ctx, now_ms, "RX_TIMEOUT");
        }
        break;

    default:
        ctx->state = MASTER_ST_IDLE;
        break;
    }
}
