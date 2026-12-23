#ifndef SPI_PROTO_H
#define SPI_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SPI binary frame format: [SOF][VER_TYPE][SEQ][CMD][LEN][PAYLOAD...][CRC_HI][CRC_LO] */
#define SPI_PROTO_SOF              (0xA5U)
#define SPI_PROTO_DUMMY_BYTE       (0xFFU)
#define SPI_PROTO_VERSION          (0x01U)
#define SPI_PROTO_MAX_PAYLOAD      (32U)
#define SPI_PROTO_MAX_ACK_PAYLOAD  (9U)   /* ACK/NACK max 5B hdr + 9B payload + 2B CRC = 16B */
#define SPI_PROTO_HEADER_SIZE      (5U)
#define SPI_PROTO_CRC_SIZE         (2U)
#define SPI_PROTO_MIN_FRAME_SIZE   (7U)
#define SPI_PROTO_MAX_FRAME_SIZE   (39U)
#define SPI_PROTO_FIXED_READ_LEN   (16U)  /* Fixed transfer length for Read phase */
#define SPI_PROTO_PING_MAGIC       (0x55U)

/* Lower 4 bits of VER_TYPE */
typedef enum {
    SPI_FRAME_REQ  = 0x01U,
    SPI_FRAME_ACK  = 0x02U,
    SPI_FRAME_NACK = 0x03U
} spi_frame_type_t;

/* Smart Shared Laundry V3.0 command opcodes */
typedef enum {
    CMD_PING     = 0x01U,
    CMD_GET_STAT = 0x02U,
    CMD_BOOK     = 0x03U,
    CMD_CANCEL   = 0x04U,
    CMD_START    = 0x05U,
    CMD_EXTEND   = 0x06U,
    CMD_RESET    = 0x07U,
    CMD_SET_MODE = 0x08U,
    CMD_ECHO     = 0x09U
} spi_cmd_t;

typedef enum {
    SPI_NACK_NONE            = 0x00U,
    SPI_NACK_CRC             = 0x01U,
    SPI_NACK_UNSUPPORTED_VER = 0x02U,
    SPI_NACK_UNKNOWN_CMD     = 0x03U,
    SPI_NACK_INVALID_LEN     = 0x04U,
    SPI_NACK_OUT_OF_RANGE    = 0x05U,
    SPI_NACK_BUSY            = 0x06U, /* Target washing machine is not available */
    SPI_NACK_EXEC_FAILED     = 0x07U  /* Invalid state transition for this command */
} spi_nack_err_t;

/* Per-machine FSM state reported over SPI */
typedef enum {
    LAUNDRY_ST_IDLE    = 0U,
    LAUNDRY_ST_BOOKED  = 1U,
    LAUNDRY_ST_WASHING = 2U,
    LAUNDRY_ST_DONE    = 3U
} spi_laundry_state_t;

typedef enum {
    PROTO_PARSE_IN_PROGRESS = 0,
    PROTO_PARSE_FRAME_OK,
    PROTO_PARSE_ERR_BAD_VER,
    PROTO_PARSE_ERR_BAD_LEN,
    PROTO_PARSE_ERR_BAD_CRC,
    PROTO_PARSE_ERR_INVALID_ARG
} spi_parse_result_t;

typedef struct {
    uint8_t ver;
    uint8_t type;
    uint8_t seq;
    uint8_t cmd;
    uint8_t len;
    uint8_t payload[SPI_PROTO_MAX_PAYLOAD];
} spi_frame_t;

typedef enum {
    PARSER_ST_WAIT_SOF = 0,
    PARSER_ST_VER_TYPE,
    PARSER_ST_SEQ,
    PARSER_ST_CMD,
    PARSER_ST_LEN,
    PARSER_ST_PAYLOAD,
    PARSER_ST_CRC_HI,
    PARSER_ST_CRC_LO
} spi_parser_state_t;

typedef struct {
    spi_parser_state_t state;
    spi_frame_t        frame;
    uint8_t            payload_idx;
    uint16_t           rx_crc;
    uint16_t           calc_crc; /* Running CRC updated as bytes arrive */
} spi_parser_t;

uint16_t           spi_proto_crc16(const uint8_t *buf, size_t len);
size_t             spi_proto_encode(const spi_frame_t *frame, uint8_t *out_buf, size_t out_cap);
void               spi_parser_init(spi_parser_t *parser);
void               spi_parser_reset(spi_parser_t *parser);
spi_parse_result_t spi_parser_feed_byte(spi_parser_t *parser, uint8_t byte, spi_frame_t *out_frame);
const char        *spi_cmd_str(spi_cmd_t cmd);
const char        *spi_nack_err_str(spi_nack_err_t err);
const char        *spi_laundry_state_str(uint8_t st);

#ifdef __cplusplus
}
#endif

#endif /* SPI_PROTO_H */
