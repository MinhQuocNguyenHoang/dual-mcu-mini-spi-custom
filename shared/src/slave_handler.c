#include <stddef.h>
#include "slave_handler.h"

#define SH_VER_TYPE_REQ    ((uint8_t)((SPI_PROTO_VERSION << 4U) | SPI_FRAME_REQ))
#define SH_MAX_ACK_PAYLOAD (8) /* GET_STAT dùng 8 byte payload + 5B hdr + 2B CRC = 15B <= 16B */

/* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, kiểm tra "123456789" -> 0x29B1 */
static uint16_t crc16(const uint8_t *data, uint8_t len)
{
    uint16_t crc = 0xFFFF;
    uint8_t  i;
    uint8_t  bit;

    for (i = 0U; i < len; i++)
    {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (bit = 0; bit < 8; bit++)
        {
            if ((crc & 0x8000) != 0)
            {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            }
            else
            {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

/* Dựng khung ACK/NACK vào h->resp, đệm 0xFF cho đủ 16 byte */
static void build_resp(slave_handler_t *h, uint8_t type, uint8_t seq, uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    uint8_t  i;
    uint16_t crc;

    if (len > SH_MAX_ACK_PAYLOAD)
    {
        len = SH_MAX_ACK_PAYLOAD;
    }

    h->resp[0] = SPI_PROTO_SOF;
    h->resp[1] = (uint8_t)((SPI_PROTO_VERSION << 4) | (type & 0x0F));
    h->resp[2] = seq;
    h->resp[3] = cmd;
    h->resp[4] = len;

    for (i = 0; i < len; i++)
    {
        h->resp[5 + i] = payload[i];
    }

    crc = crc16(h->resp, (uint8_t)(5 + len));
    h->resp[5 + len] = (uint8_t)(crc >> 8);
    h->resp[6 + len] = (uint8_t)(crc & 0xFF);

    for (i = (uint8_t)(7U + len); i < SLAVE_RESP_LEN; i++)
    {
        h->resp[i] = SPI_PROTO_DUMMY_BYTE;
    }
}

static void nack(slave_handler_t *h, uint8_t seq, uint8_t cmd, spi_nack_err_t code)
{
    uint8_t err_byte = (uint8_t)code;
    build_resp(h, (uint8_t)SPI_FRAME_NACK, seq, cmd, &err_byte, 1U);
}

/* Trả lời cho các lệnh điều khiển 1 máy: lỗi thì NACK, thành công thì ACK [id, state, rem_sec] */
static void reply_machine(slave_handler_t *h, uint8_t seq, uint8_t cmd, uint8_t id, spi_nack_err_t err)
{
    uint8_t                  out[3];
    const laundry_machine_t *m;

    if (err != SPI_NACK_NONE)
    {
        nack(h, seq, cmd, err);
        return;
    }

    m      = &h->laundry->machines[id - 1U];
    out[0] = id;
    out[1] = (uint8_t)m->state;
    out[2] = m->rem_sec;
    build_resp(h, (uint8_t)SPI_FRAME_ACK, seq, cmd, out, 3U);
}

/* Thực thi 1 lệnh đã qua kiểm tra CRC và VER */
static void execute(slave_handler_t *h, uint8_t seq, uint8_t cmd, uint8_t len, const uint8_t *p)
{
    uint8_t out[SH_MAX_ACK_PAYLOAD];
    uint8_t i;
    uint8_t id;

    if (h->laundry == NULL)
    {
        nack(h, seq, cmd, SPI_NACK_EXEC_FAILED);
        return;
    }

    switch (cmd)
    {
    case CMD_PING:
        if (len != 0U)
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        out[0] = SPI_PROTO_PING_MAGIC;
        build_resp(h, (uint8_t)SPI_FRAME_ACK, seq, cmd, out, 1U);
        return;

    case CMD_GET_STAT:
        if (len != 0U)
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        for (i = 0U; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            out[2U * i]      = (uint8_t)h->laundry->machines[i].state;
            out[2U * i + 1U] = h->laundry->machines[i].rem_sec;
        }
        out[2U * LAUNDRY_MACHINE_COUNT]      = h->rx_ok;
        out[2U * LAUNDRY_MACHINE_COUNT + 1U] = h->rx_err;
        build_resp(h, (uint8_t)SPI_FRAME_ACK, seq, cmd, out, (uint8_t)(2U * LAUNDRY_MACHINE_COUNT + 2U));
        return;

    case CMD_BOOK:
    case CMD_CANCEL:
    case CMD_RESET:
        if (len != 1)
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        id = p[0];
        if ((id < 1) || (id > LAUNDRY_MACHINE_COUNT))
        {
            nack(h, seq, cmd, SPI_NACK_OUT_OF_RANGE);
            return;
        }
        if (cmd == CMD_BOOK)
        {
            reply_machine(h, seq, cmd, id, laundry_ctrl_book(h->laundry, id));
        }
        else if (cmd == CMD_CANCEL)
        {
            reply_machine(h, seq, cmd, id, laundry_ctrl_cancel(h->laundry, id));
        }
        else
        {
            reply_machine(h, seq, cmd, id, laundry_ctrl_reset(h->laundry, id));
        }
        return;

    case CMD_START:
        if (len != 2)
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        id = p[0];
        if ((id < 1) || (id > LAUNDRY_MACHINE_COUNT) ||
            ((p[1] != 0) && ((p[1] < LAUNDRY_MIN_WASH_SEC) || (p[1] > LAUNDRY_MAX_WASH_SEC))))
        {
            nack(h, seq, cmd, SPI_NACK_OUT_OF_RANGE);
            return;
        }
        reply_machine(h, seq, cmd, id, laundry_ctrl_start(h->laundry, id, p[1]));
        return;

    case CMD_EXTEND:
        if (len != 2)
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        id = p[0];
        if ((id < 1) || (id > LAUNDRY_MACHINE_COUNT) || (p[1] == 0U))
        {
            nack(h, seq, cmd, SPI_NACK_OUT_OF_RANGE);
            return;
        }
        reply_machine(h, seq, cmd, id, laundry_ctrl_extend(h->laundry, id, p[1]));
        return;

    case CMD_SET_MODE:
        if (len != 2U)
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        if ((p[0] > 1U) || (p[1] > LAUNDRY_MAX_BUSY_DELAY_MS))
        {
            nack(h, seq, cmd, SPI_NACK_OUT_OF_RANGE);
            return;
        }
        if (laundry_ctrl_set_mode(h->laundry, p[0], p[1]) != SPI_NACK_NONE)
        {
            nack(h, seq, cmd, SPI_NACK_EXEC_FAILED);
            return;
        }
        out[0] = h->laundry->spi_use_rdy;
        out[1] = h->laundry->spi_busy_delay_ms;
        build_resp(h, (uint8_t)SPI_FRAME_ACK, seq, cmd, out, 2U);
        return;

    case CMD_ECHO:
        if ((len == 0U) || (len > SPI_PROTO_MAX_PAYLOAD))
        {
            nack(h, seq, cmd, SPI_NACK_INVALID_LEN);
            return;
        }
        out[0] = len;
        out[1] = (h->laundry->rx_overflow_cnt > 255U)
                     ? 255U
                     : (uint8_t)h->laundry->rx_overflow_cnt;
        build_resp(h, (uint8_t)SPI_FRAME_ACK, seq, cmd, out, 2U);
        return;

    default:
        nack(h, seq, cmd, SPI_NACK_UNKNOWN_CMD);
        return;
    }
}

/* Khung đã ghép đủ: kiểm tra CRC, VER, trùng SEQ, rồi mới thực thi */
static void process_frame(slave_handler_t *h)
{
    const uint8_t *f      = h->frame;
    uint8_t        len    = f[4];
    uint8_t        seq    = f[2];
    uint8_t        cmd    = f[3];
    uint16_t       crc_rx = (uint16_t)(((uint16_t)f[5 + len] << 8) | f[6 + len]);
    uint8_t        i;

    if (crc16(f, (uint8_t)(5 + len)) != crc_rx)
    {
        h->rx_err++;
        if (h->laundry != NULL)
        {
            h->laundry->rx_err_cnt = h->rx_err;
        }
        nack(h, seq, cmd, SPI_NACK_CRC);
        return;
    }

    if (f[1] != SH_VER_TYPE_REQ)
    {
        h->rx_err++;
        if (h->laundry != NULL)
        {
            h->laundry->rx_err_cnt = h->rx_err;
        }
        nack(h, seq, cmd, SPI_NACK_UNSUPPORTED_VER);
        return;
    }

    if ((h->has_last_seq != 0) && (h->last_seq == seq))
    {
        for (i = 0; i < SLAVE_RESP_LEN; i++)
        {
            h->resp[i] = h->last_resp[i];
        }
        return;
    }

    h->rx_ok++;
    if (h->laundry != NULL)
    {
        h->laundry->rx_ok_cnt = h->rx_ok;
    }

    execute(h, seq, cmd, len, &f[5]);

    h->has_last_seq = 1;
    h->last_seq     = seq;
    for (i = 0; i < SLAVE_RESP_LEN; i++)
    {
        h->last_resp[i] = h->resp[i];
    }
}

void slave_handler_init(slave_handler_t *h, laundry_ctrl_t *laundry)
{
    uint8_t i;

    if (h == NULL)
    {
        return;
    }

    h->state        = SLAVE_ST_WAIT_SOF;
    h->frame_idx    = 0;
    h->payload_left = 0;
    h->has_last_seq = 0;
    h->last_seq     = 0;
    h->rx_ok        = 0;
    h->rx_err       = 0;
    h->laundry      = laundry;

    for (i = 0; i < SLAVE_RESP_LEN; i++)
    {
        h->last_resp[i] = SPI_PROTO_DUMMY_BYTE;
        h->resp[i]      = SPI_PROTO_DUMMY_BYTE;
    }
}

uint8_t slave_handler_feed(slave_handler_t *h, uint8_t byte)
{
    if (h == NULL)
    {
        return 0;
    }

    switch (h->state)
    {
    case SLAVE_ST_WAIT_SOF:
        if (byte == SPI_PROTO_SOF)
        {
            h->frame[0]  = byte;
            h->frame_idx = 1;
            h->state     = SLAVE_ST_VER_TYPE;
        }
        return 0;

    case SLAVE_ST_VER_TYPE:
        h->frame[h->frame_idx++] = byte;
        h->state                 = SLAVE_ST_SEQ;
        return 0;

    case SLAVE_ST_SEQ:
        h->frame[h->frame_idx++] = byte;
        h->state                 = SLAVE_ST_CMD;
        return 0;

    case SLAVE_ST_CMD:
        h->frame[h->frame_idx++] = byte;
        h->state                 = SLAVE_ST_LEN;
        return 0;

    case SLAVE_ST_LEN:
        h->frame[h->frame_idx++] = byte;
        if (byte > SPI_PROTO_MAX_PAYLOAD)
        {
            h->rx_err++;
            if (h->laundry != NULL)
            {
                h->laundry->rx_err_cnt = h->rx_err;
            }
            h->state = SLAVE_ST_WAIT_SOF;
            return 0;
        }
        h->payload_left = byte;
        h->state        = (byte == 0) ? SLAVE_ST_CRC_H : SLAVE_ST_PAYLOAD;
        return 0;

    case SLAVE_ST_PAYLOAD:
        h->frame[h->frame_idx++] = byte;
        h->payload_left--;
        if (h->payload_left == 0)
        {
            h->state = SLAVE_ST_CRC_H;
        }
        return 0;

    case SLAVE_ST_CRC_H:
        h->frame[h->frame_idx++] = byte;
        h->state                 = SLAVE_ST_CRC_L;
        return 0;

    case SLAVE_ST_CRC_L:
        h->frame[h->frame_idx++] = byte;
        h->state                 = SLAVE_ST_WAIT_SOF;
        process_frame(h);
        return 1;

    default:
        h->state = SLAVE_ST_WAIT_SOF;
        return 0;
    }
}

const uint8_t *slave_handler_resp(const slave_handler_t *h)
{
    if (h == NULL)
    {
        return NULL;
    }
    return h->resp;
}

void slave_handler_abort(slave_handler_t *h)
{
    if (h == NULL)
    {
        return;
    }

    if (h->state != SLAVE_ST_WAIT_SOF)
    {
        h->rx_err++;
        if (h->laundry != NULL)
        {
            h->laundry->rx_err_cnt = h->rx_err;
        }
    }
    h->state        = SLAVE_ST_WAIT_SOF;
    h->frame_idx    = 0;
    h->payload_left = 0;
}