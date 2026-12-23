#include "spi_proto.h"

#include <string.h>

/* CRC-16/CCITT-FALSE parameters (standard check: "123456789" -> 0x29B1) */
#define SPI_CRC16_POLY (0x1021U)
#define SPI_CRC16_INIT (0xFFFFU)

/* Bitwise CRC update; slower than a 256-entry LUT but saves 512B flash on STM32 */
static uint16_t crc16_update_byte(uint16_t crc, uint8_t data)
{
    crc = (uint16_t)(crc ^ ((uint16_t)data << 8));

    for (uint8_t i = 0U; i < 8U; i++) {
        if ((crc & 0x8000U) != 0U) {
            crc = (uint16_t)(((uint32_t)crc << 1U) ^ SPI_CRC16_POLY);
        } else {
            crc = (uint16_t)((uint32_t)crc << 1U);
        }
    }

    return crc;
}

uint16_t spi_proto_crc16(const uint8_t *buf, size_t len)
{
    uint16_t crc = SPI_CRC16_INIT;

    if ((buf == NULL) || (len == 0U)) {
        return SPI_CRC16_INIT;
    }

    for (size_t i = 0U; i < len; i++) {
        crc = crc16_update_byte(crc, buf[i]);
    }

    return crc;
}

/* Pack frame struct into wire buffer; returns total encoded bytes or 0 on error */
size_t spi_proto_encode(const spi_frame_t *frame, uint8_t *out_buf, size_t out_cap)
{
    if ((frame == NULL) || (out_buf == NULL) || (frame->len > SPI_PROTO_MAX_PAYLOAD)) {
        return 0U;
    }

    size_t total_len = (size_t)SPI_PROTO_MIN_FRAME_SIZE + (size_t)frame->len;
    if (out_cap < total_len) {
        return 0U;
    }

    out_buf[0] = SPI_PROTO_SOF;
    out_buf[1] = (uint8_t)(((frame->ver & 0x0FU) << 4) | (frame->type & 0x0FU));
    out_buf[2] = frame->seq;
    out_buf[3] = frame->cmd;
    out_buf[4] = frame->len;

    if (frame->len > 0U) {
        memcpy(&out_buf[SPI_PROTO_HEADER_SIZE], frame->payload, frame->len);
    }

    /* Compute CRC over header + payload and append in big-endian order */
    size_t crc_input_len = (size_t)SPI_PROTO_HEADER_SIZE + (size_t)frame->len;
    uint16_t crc = spi_proto_crc16(out_buf, crc_input_len);

    out_buf[crc_input_len]      = (uint8_t)((crc >> 8) & 0xFFU);
    out_buf[crc_input_len + 1U] = (uint8_t)(crc & 0xFFU);

    return total_len;
}

void spi_parser_init(spi_parser_t *parser)
{
    spi_parser_reset(parser);
}

void spi_parser_reset(spi_parser_t *parser)
{
    if (parser == NULL) {
        return;
    }

    memset(parser, 0, sizeof(*parser));
    parser->state    = PARSER_ST_WAIT_SOF;
    parser->calc_crc = SPI_CRC16_INIT;
}

/* Feed one byte into the frame decoder FSM (called outside ISR) */
spi_parse_result_t spi_parser_feed_byte(spi_parser_t *parser, uint8_t byte, spi_frame_t *out_frame)
{
    if ((parser == NULL) || (out_frame == NULL)) {
        return PROTO_PARSE_ERR_INVALID_ARG;
    }

    switch (parser->state) {
        case PARSER_ST_WAIT_SOF:
            /* Ignore idle line bytes (0x00/0xFF) or leading noise until SOF arrives */
            if (byte == SPI_PROTO_SOF) {
                memset(&parser->frame, 0, sizeof(parser->frame));
                parser->payload_idx = 0U;
                parser->rx_crc      = 0U;
                parser->calc_crc    = crc16_update_byte(SPI_CRC16_INIT, byte);
                parser->state       = PARSER_ST_VER_TYPE;
            }
            return PROTO_PARSE_IN_PROGRESS;

        case PARSER_ST_VER_TYPE: {
            uint8_t ver  = (uint8_t)((byte >> 4) & 0x0FU);
            uint8_t type = (uint8_t)(byte & 0x0FU);

            if ((ver != SPI_PROTO_VERSION) ||
                (type < (uint8_t)SPI_FRAME_REQ) ||
                (type > (uint8_t)SPI_FRAME_NACK)) {
                spi_parser_reset(parser);
                return PROTO_PARSE_ERR_BAD_VER;
            }

            parser->frame.ver  = ver;
            parser->frame.type = type;
            parser->calc_crc   = crc16_update_byte(parser->calc_crc, byte);
            parser->state      = PARSER_ST_SEQ;
            return PROTO_PARSE_IN_PROGRESS;
        }

        case PARSER_ST_SEQ:
            parser->frame.seq = byte;
            parser->calc_crc  = crc16_update_byte(parser->calc_crc, byte);
            parser->state     = PARSER_ST_CMD;
            return PROTO_PARSE_IN_PROGRESS;

        case PARSER_ST_CMD:
            parser->frame.cmd = byte;
            parser->calc_crc  = crc16_update_byte(parser->calc_crc, byte);
            parser->state     = PARSER_ST_LEN;
            return PROTO_PARSE_IN_PROGRESS;

        case PARSER_ST_LEN:
            /* Reject oversized lengths right away so we never overflow payload[] */
            if (byte > SPI_PROTO_MAX_PAYLOAD) {
                spi_parser_reset(parser);
                return PROTO_PARSE_ERR_BAD_LEN;
            }

            parser->frame.len   = byte;
            parser->payload_idx = 0U;
            parser->calc_crc    = crc16_update_byte(parser->calc_crc, byte);
            parser->state       = (byte == 0U) ? PARSER_ST_CRC_HI : PARSER_ST_PAYLOAD;
            return PROTO_PARSE_IN_PROGRESS;

        case PARSER_ST_PAYLOAD:
            parser->frame.payload[parser->payload_idx++] = byte;
            parser->calc_crc = crc16_update_byte(parser->calc_crc, byte);
            if (parser->payload_idx >= parser->frame.len) {
                parser->state = PARSER_ST_CRC_HI;
            }
            return PROTO_PARSE_IN_PROGRESS;

        case PARSER_ST_CRC_HI:
            parser->rx_crc = (uint16_t)((uint16_t)byte << 8);
            parser->state  = PARSER_ST_CRC_LO;
            return PROTO_PARSE_IN_PROGRESS;

        case PARSER_ST_CRC_LO: {
            uint16_t rx_crc = (uint16_t)(parser->rx_crc | byte);
            if (rx_crc == parser->calc_crc) {
                *out_frame = parser->frame;
                spi_parser_reset(parser);
                return PROTO_PARSE_FRAME_OK;
            }
            spi_parser_reset(parser);
            return PROTO_PARSE_ERR_BAD_CRC;
        }

        default:
            spi_parser_reset(parser);
            return PROTO_PARSE_IN_PROGRESS;
    }
}

const char *spi_cmd_str(spi_cmd_t cmd)
{
    switch (cmd) {
        case CMD_PING:     return "PING";
        case CMD_GET_STAT: return "STAT";
        case CMD_BOOK:     return "BOOK";
        case CMD_CANCEL:   return "CANCEL";
        case CMD_START:    return "START";
        case CMD_EXTEND:   return "EXT";
        case CMD_RESET:    return "RESET";
        case CMD_SET_MODE: return "MODE";
        case CMD_ECHO:     return "ECHO";
        default:           return "UNKNOWN_CMD";
    }
}

const char *spi_nack_err_str(spi_nack_err_t err)
{
    switch (err) {
        case SPI_NACK_NONE:            return "NONE";
        case SPI_NACK_CRC:             return "ERR_CRC";
        case SPI_NACK_UNSUPPORTED_VER: return "ERR_UNSUPPORTED_VER";
        case SPI_NACK_UNKNOWN_CMD:     return "ERR_UNKNOWN_CMD";
        case SPI_NACK_INVALID_LEN:     return "ERR_INVALID_LEN";
        case SPI_NACK_OUT_OF_RANGE:    return "ERR_OUT_OF_RANGE";
        case SPI_NACK_BUSY:            return "ERR_BUSY";
        case SPI_NACK_EXEC_FAILED:     return "ERR_EXEC_FAILED";
        default:                       return "ERR_UNKNOWN";
    }
}

const char *spi_laundry_state_str(uint8_t st)
{
    switch (st) {
        case LAUNDRY_ST_IDLE:    return "IDLE";
        case LAUNDRY_ST_BOOKED:  return "BOOKED";
        case LAUNDRY_ST_WASHING: return "WASH";
        case LAUNDRY_ST_DONE:    return "DONE";
        default:                 return "UNK";
    }
}
