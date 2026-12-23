#ifndef BLE_CMD_PARSER_H
#define BLE_CMD_PARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "spi_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Laundry command bounds (2 washers) */
#define BLE_CMD_MAX_LEN         (32U)
#define BLE_MACHINE_ID_MIN      (1U)
#define BLE_MACHINE_ID_MAX      (2U)
#define BLE_WASH_DUR_MIN_SEC    (5U)
#define BLE_WASH_DUR_MAX_SEC    (240U)
#define BLE_EXTEND_STEP_SEC     (10U)
#define BLE_BURST_DEFAULT_CNT      (20U)
#define BLE_BURST_MIN_CNT          (1U)
#define BLE_BURST_MAX_CNT          (50U)
#define BLE_FLOOD_DEFAULT_CNT      (25U)
#define BLE_FLOOD_MIN_CNT          (1U)
#define BLE_FLOOD_MAX_CNT          (50U)
#define BLE_FLOOD_PAYLOAD_LEN      (24U) /* 5B hdr + 24B payload + 2B CRC = 31B/frame (25x31=775B >> 128B rx_rb) */
#define BLE_MODE_DELAY_MAX_MS      (200U)
#define BLE_MODE_NORDY_DEFAULT_MS  (0U)

typedef enum {
    BLE_PARSE_OK = 0,
    BLE_PARSE_ERR_EMPTY,
    BLE_PARSE_ERR_TOO_LONG,
    BLE_PARSE_ERR_SYNTAX,
    BLE_PARSE_ERR_OUT_OF_RANGE,
    BLE_PARSE_ERR_INVALID_ARG
} ble_parse_status_t;

/* Local fault-injection test modes triggered via "TEST ..." over BLE */
typedef enum {
    BLE_TEST_NONE = 0,
    BLE_TEST_CRC,
    BLE_TEST_IDEMP,
    BLE_TEST_NOISE,
    BLE_TEST_VER,
    BLE_TEST_CMD,
    BLE_TEST_BURST,
    BLE_TEST_FLOOD
} ble_test_kind_t;

typedef struct {
    spi_cmd_t       cmd;
    uint8_t         payload_len;
    uint8_t         payload[4];
    ble_test_kind_t test_kind;
    uint8_t         test_param; /* Packet count when test_kind == BLE_TEST_BURST */
} ble_parsed_cmd_t;

ble_parse_status_t ble_cmd_parse(const uint8_t *data, size_t len, ble_parsed_cmd_t *out_cmd);
const char        *ble_parse_status_str(ble_parse_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* BLE_CMD_PARSER_H */
