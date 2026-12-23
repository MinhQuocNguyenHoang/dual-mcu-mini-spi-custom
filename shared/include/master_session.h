#ifndef MASTER_SESSION_H
#define MASTER_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ble_cmd_parser.h"
#include "spi_proto.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* SPI Master session timing and static queue settings */
#define MASTER_CMD_QUEUE_DEPTH (4U)
#define MASTER_SLAVE_RDY_TIMEOUT_MS (300U)
#define MASTER_NORDY_FIXED_WAIT_MS (20U) /* Fixed inter-phase delay when SLAVE_RDY is disabled */
#define MASTER_SPI_XFER_TIMEOUT_MS (50U)
#define MASTER_MAX_RETRIES (2U) /* Up to 3 total attempts (1 initial + 2 retries) */
#define MASTER_TX_BUF_SIZE (SPI_PROTO_MAX_FRAME_SIZE + 4U)

    /* 2-phase SPI Master transaction FSM states */
    typedef enum
    {
        MASTER_ST_IDLE = 0,
        MASTER_ST_WAIT_TX_DONE,
        MASTER_ST_WAIT_SLAVE_RDY,
        MASTER_ST_WAIT_RX_DONE
    } master_state_t;

    typedef enum
    {
        MASTER_OK = 0,
        MASTER_ERR_INVALID_ARG,
        MASTER_ERR_QUEUE_FULL,
        MASTER_ERR_PARSE_FAILED
    } master_status_t;

    typedef struct
    {
        master_state_t state;
        uint8_t next_seq;
        uint8_t active_seq;
        uint8_t retry_count;
        uint32_t phase_start_ms;
        uint32_t tx_start_ms;
        ble_parsed_cmd_t active_cmd;
        uint8_t tx_buf[MASTER_TX_BUF_SIZE];
        size_t tx_len;
        ble_parsed_cmd_t cmd_queue[MASTER_CMD_QUEUE_DEPTH];
        uint8_t q_head;
        uint8_t q_tail;
        uint8_t q_count;
        spi_parser_t parser;

        /* Runtime SLAVE_RDY A/B demonstration mode (default: enabled, 0 ms delay) */
        bool use_slave_rdy;
        uint8_t slave_delay_ms;

        /* State used by local TEST fault-injection commands */
        bool crc_corrupted;
        bool idemp_second_pass;
        uint8_t burst_total;
        uint8_t burst_done;
        uint8_t burst_ok;
        uint8_t burst_fail;
        uint32_t burst_rtt_min;
        uint32_t burst_rtt_max;
        uint32_t burst_rtt_sum;
        uint8_t flood_last_ovf;
    } master_session_t;

    master_status_t master_session_init(master_session_t *ctx);
    master_status_t master_session_enqueue_ble_raw(master_session_t *ctx, const uint8_t *data, size_t len);
    void master_session_step(master_session_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* MASTER_SESSION_H */
