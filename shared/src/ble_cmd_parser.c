#include "ble_cmd_parser.h"

#include <string.h>

static bool is_ws(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\r') || (c == '\n');
}

static char to_upper(char c)
{
    if ((c >= 'a') && (c <= 'z')) {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static const char *skip_ws(const char *s)
{
    while ((*s != '\0') && is_ws(*s)) {
        s++;
    }
    return s;
}

/* Parse one integer token and advance *cursor; negative numbers return OUT_OF_RANGE */
static ble_parse_status_t parse_uint_token(const char **cursor,
                                           uint32_t min_val,
                                           uint32_t max_val,
                                           uint32_t *out_val)
{
    const char *s = skip_ws(*cursor);
    if (*s == '\0') {
        return BLE_PARSE_ERR_SYNTAX;
    }

    if (*s == '-') {
        s++;
        bool digits = false;
        while ((*s >= '0') && (*s <= '9')) {
            digits = true;
            s++;
        }
        if (digits && ((*s == '\0') || is_ws(*s))) {
            *cursor = s;
            return BLE_PARSE_ERR_OUT_OF_RANGE;
        }
        return BLE_PARSE_ERR_SYNTAX;
    }

    uint32_t val = 0U;
    bool digits = false;
    while ((*s != '\0') && !is_ws(*s)) {
        if ((*s < '0') || (*s > '9')) {
            return BLE_PARSE_ERR_SYNTAX;
        }
        digits = true;
        if (val <= 100000U) {
            val = (val * 10U) + (uint32_t)(*s - '0');
        }
        s++;
    }

    if (!digits) {
        return BLE_PARSE_ERR_SYNTAX;
    }
    *cursor = s;

    if ((val < min_val) || (val > max_val)) {
        return BLE_PARSE_ERR_OUT_OF_RANGE;
    }

    *out_val = val;
    return BLE_PARSE_OK;
}

/* Parse a single machine id (1..3) with no trailing junk */
static ble_parse_status_t parse_single_machine_cmd(const char *arg,
                                                   spi_cmd_t cmd,
                                                   ble_parsed_cmd_t *out_cmd)
{
    uint32_t id = 0U;
    ble_parse_status_t st = parse_uint_token(&arg, BLE_MACHINE_ID_MIN, BLE_MACHINE_ID_MAX, &id);
    if (st != BLE_PARSE_OK) {
        return st;
    }
    if (*skip_ws(arg) != '\0') {
        return BLE_PARSE_ERR_SYNTAX;
    }

    out_cmd->cmd         = cmd;
    out_cmd->payload_len = 1U;
    out_cmd->payload[0]  = (uint8_t)id;
    return BLE_PARSE_OK;
}

/* Handle "START <1..3>" (default 15s -> dur=0) or "START <1..3> <5..240>" */
static ble_parse_status_t parse_start_arg(const char *arg, ble_parsed_cmd_t *out_cmd)
{
    uint32_t id = 0U;
    ble_parse_status_t st = parse_uint_token(&arg, BLE_MACHINE_ID_MIN, BLE_MACHINE_ID_MAX, &id);
    if (st != BLE_PARSE_OK) {
        return st;
    }

    uint32_t dur_sec = 0U;
    arg = skip_ws(arg);
    if (*arg != '\0') {
        st = parse_uint_token(&arg, BLE_WASH_DUR_MIN_SEC, BLE_WASH_DUR_MAX_SEC, &dur_sec);
        if (st != BLE_PARSE_OK) {
            return st;
        }
        if (*skip_ws(arg) != '\0') {
            return BLE_PARSE_ERR_SYNTAX;
        }
    }

    out_cmd->cmd         = CMD_START;
    out_cmd->payload_len = 2U;
    out_cmd->payload[0]  = (uint8_t)id;
    out_cmd->payload[1]  = (uint8_t)dur_sec;
    return BLE_PARSE_OK;
}

/* Handle "EXT <1..3>" (adds +10s to an active wash cycle) */
static ble_parse_status_t parse_ext_arg(const char *arg, ble_parsed_cmd_t *out_cmd)
{
    uint32_t id = 0U;
    ble_parse_status_t st = parse_uint_token(&arg, BLE_MACHINE_ID_MIN, BLE_MACHINE_ID_MAX, &id);
    if (st != BLE_PARSE_OK) {
        return st;
    }
    if (*skip_ws(arg) != '\0') {
        return BLE_PARSE_ERR_SYNTAX;
    }

    out_cmd->cmd         = CMD_EXTEND;
    out_cmd->payload_len = 2U;
    out_cmd->payload[0]  = (uint8_t)id;
    out_cmd->payload[1]  = (uint8_t)BLE_EXTEND_STEP_SEC;
    return BLE_PARSE_OK;
}

/* Handle "MODE RDY [0..200]" or "MODE NORDY [0..200]" */
static ble_parse_status_t parse_mode_arg(const char *arg, ble_parsed_cmd_t *out_cmd)
{
    uint8_t use_rdy = 1U;
    uint32_t delay_ms = 0U;
    const char *p = NULL;

    arg = skip_ws(arg);

    if ((strncmp(arg, "RDY", 3U) == 0) && ((arg[3] == '\0') || is_ws(arg[3]))) {
        use_rdy  = 1U;
        delay_ms = 0U;
        p        = &arg[3];
    } else if ((strncmp(arg, "NORDY", 5U) == 0) && ((arg[5] == '\0') || is_ws(arg[5]))) {
        use_rdy  = 0U;
        delay_ms = BLE_MODE_NORDY_DEFAULT_MS;
        p        = &arg[5];
    } else {
        return BLE_PARSE_ERR_SYNTAX;
    }

    p = skip_ws(p);
    if (*p != '\0') {
        ble_parse_status_t st = parse_uint_token(&p, 0U, BLE_MODE_DELAY_MAX_MS, &delay_ms);
        if (st != BLE_PARSE_OK) {
            return st;
        }
        if (*skip_ws(p) != '\0') {
            return BLE_PARSE_ERR_SYNTAX;
        }
    }

    out_cmd->cmd         = CMD_SET_MODE;
    out_cmd->payload_len = 2U;
    out_cmd->payload[0]  = use_rdy;
    out_cmd->payload[1]  = (uint8_t)delay_ms;
    return BLE_PARSE_OK;
}

/* Handle "TEST CRC|IDEMP [1..2]|NOISE|VER|CMD|BURST [1..50]" */
static ble_parse_status_t parse_test_arg(const char *arg, ble_parsed_cmd_t *out_cmd)
{
    arg = skip_ws(arg);

    if (strcmp(arg, "CRC") == 0) {
        out_cmd->cmd       = CMD_PING;
        out_cmd->test_kind = BLE_TEST_CRC;
        return BLE_PARSE_OK;
    }
    if (strcmp(arg, "IDEMP") == 0) {
        out_cmd->cmd         = CMD_BOOK;
        out_cmd->payload_len = 1U;
        out_cmd->payload[0]  = 1U;
        out_cmd->test_kind   = BLE_TEST_IDEMP;
        return BLE_PARSE_OK;
    }
    if ((strncmp(arg, "IDEMP", 5U) == 0) && is_ws(arg[5])) {
        const char *p = &arg[6];
        uint32_t id = 0U;
        ble_parse_status_t st = parse_uint_token(&p, BLE_MACHINE_ID_MIN, BLE_MACHINE_ID_MAX, &id);
        if (st != BLE_PARSE_OK) {
            return st;
        }
        if (*skip_ws(p) != '\0') {
            return BLE_PARSE_ERR_SYNTAX;
        }
        out_cmd->cmd         = CMD_BOOK;
        out_cmd->payload_len = 1U;
        out_cmd->payload[0]  = (uint8_t)id;
        out_cmd->test_kind   = BLE_TEST_IDEMP;
        return BLE_PARSE_OK;
    }
    if (strcmp(arg, "NOISE") == 0) {
        out_cmd->cmd       = CMD_PING;
        out_cmd->test_kind = BLE_TEST_NOISE;
        return BLE_PARSE_OK;
    }
    if (strcmp(arg, "VER") == 0) {
        out_cmd->cmd       = CMD_PING;
        out_cmd->test_kind = BLE_TEST_VER;
        return BLE_PARSE_OK;
    }
    if (strcmp(arg, "CMD") == 0) {
        out_cmd->cmd       = CMD_PING;
        out_cmd->test_kind = BLE_TEST_CMD;
        return BLE_PARSE_OK;
    }
    if (strcmp(arg, "BURST") == 0) {
        out_cmd->cmd        = CMD_PING;
        out_cmd->test_kind  = BLE_TEST_BURST;
        out_cmd->test_param = BLE_BURST_DEFAULT_CNT;
        return BLE_PARSE_OK;
    }
    if ((strncmp(arg, "BURST", 5U) == 0) && is_ws(arg[5])) {
        const char *p = &arg[6];
        uint32_t cnt = 0U;
        ble_parse_status_t st = parse_uint_token(&p, BLE_BURST_MIN_CNT, BLE_BURST_MAX_CNT, &cnt);
        if (st != BLE_PARSE_OK) {
            return st;
        }
        if (*skip_ws(p) != '\0') {
            return BLE_PARSE_ERR_SYNTAX;
        }
        out_cmd->cmd        = CMD_PING;
        out_cmd->test_kind  = BLE_TEST_BURST;
        out_cmd->test_param = (uint8_t)cnt;
        return BLE_PARSE_OK;
    }
    if (strcmp(arg, "FLOOD") == 0) {
        out_cmd->cmd        = CMD_ECHO;
        out_cmd->test_kind  = BLE_TEST_FLOOD;
        out_cmd->test_param = BLE_FLOOD_DEFAULT_CNT;
        return BLE_PARSE_OK;
    }
    if ((strncmp(arg, "FLOOD", 5U) == 0) && is_ws(arg[5])) {
        const char *p = &arg[6];
        uint32_t cnt = 0U;
        ble_parse_status_t st = parse_uint_token(&p, BLE_FLOOD_MIN_CNT, BLE_FLOOD_MAX_CNT, &cnt);
        if (st != BLE_PARSE_OK) {
            return st;
        }
        if (*skip_ws(p) != '\0') {
            return BLE_PARSE_ERR_SYNTAX;
        }
        out_cmd->cmd        = CMD_ECHO;
        out_cmd->test_kind  = BLE_TEST_FLOOD;
        out_cmd->test_param = (uint8_t)cnt;
        return BLE_PARSE_OK;
    }

    return BLE_PARSE_ERR_SYNTAX;
}

/*
 * Parse raw UTF-8 command bytes from BLE GATT write.
 * Input buffer is not guaranteed to be NUL-terminated, so copy to a local
 * buffer and trim whitespace before matching.
 */
ble_parse_status_t ble_cmd_parse(const uint8_t *data, size_t len, ble_parsed_cmd_t *out_cmd)
{
    char buf[BLE_CMD_MAX_LEN + 1U];

    if (out_cmd == NULL) {
        return BLE_PARSE_ERR_INVALID_ARG;
    }
    memset(out_cmd, 0, sizeof(*out_cmd));

    if (data == NULL) {
        return BLE_PARSE_ERR_INVALID_ARG;
    }
    if (len == 0U) {
        return BLE_PARSE_ERR_EMPTY;
    }
    if (len > BLE_CMD_MAX_LEN) {
        return BLE_PARSE_ERR_TOO_LONG;
    }

    for (size_t i = 0U; i < len; i++) {
        if (data[i] == 0U) {
            return BLE_PARSE_ERR_SYNTAX;
        }
        buf[i] = (char)data[i];
    }
    buf[len] = '\0';

    /* Trim leading and trailing whitespace / CR / LF */
    size_t start = 0U;
    while ((start < len) && is_ws(buf[start])) {
        start++;
    }
    if (start >= len) {
        return BLE_PARSE_ERR_EMPTY;
    }

    size_t end = len;
    while ((end > start) && is_ws(buf[end - 1U])) {
        end--;
    }
    buf[end] = '\0';

    for (size_t i = start; i < end; i++) {
        buf[i] = to_upper(buf[i]);
    }

    const char *s = &buf[start];
    size_t slen = end - start;

    if (strcmp(s, "PING") == 0) {
        out_cmd->cmd = CMD_PING;
        return BLE_PARSE_OK;
    }
    if (strcmp(s, "STAT") == 0) {
        out_cmd->cmd = CMD_GET_STAT;
        return BLE_PARSE_OK;
    }
    if ((slen >= 5U) && (strncmp(s, "BOOK", 4U) == 0) && is_ws(s[4])) {
        return parse_single_machine_cmd(&s[5], CMD_BOOK, out_cmd);
    }
    if ((slen >= 7U) && (strncmp(s, "CANCEL", 6U) == 0) && is_ws(s[6])) {
        return parse_single_machine_cmd(&s[7], CMD_CANCEL, out_cmd);
    }
    if ((slen >= 6U) && (strncmp(s, "START", 5U) == 0) && is_ws(s[5])) {
        return parse_start_arg(&s[6], out_cmd);
    }
    if ((slen >= 4U) && (strncmp(s, "EXT", 3U) == 0) && is_ws(s[3])) {
        return parse_ext_arg(&s[4], out_cmd);
    }
    if ((slen >= 6U) && (strncmp(s, "RESET", 5U) == 0) && is_ws(s[5])) {
        return parse_single_machine_cmd(&s[6], CMD_RESET, out_cmd);
    }
    if ((slen >= 5U) && (strncmp(s, "TEST", 4U) == 0) && is_ws(s[4])) {
        return parse_test_arg(&s[5], out_cmd);
    }
    if ((slen >= 5U) && (strncmp(s, "MODE", 4U) == 0) && is_ws(s[4])) {
        return parse_mode_arg(&s[5], out_cmd);
    }

    return BLE_PARSE_ERR_SYNTAX;
}

const char *ble_parse_status_str(ble_parse_status_t status)
{
    switch (status) {
        case BLE_PARSE_OK:               return "OK";
        case BLE_PARSE_ERR_EMPTY:        return "ERR_EMPTY";
        case BLE_PARSE_ERR_TOO_LONG:     return "ERR_TOO_LONG";
        case BLE_PARSE_ERR_SYNTAX:       return "ERR_SYNTAX";
        case BLE_PARSE_ERR_OUT_OF_RANGE: return "ERR_OUT_OF_RANGE";
        case BLE_PARSE_ERR_INVALID_ARG:  return "ERR_INVALID_ARG";
        default:                         return "ERR_UNKNOWN";
    }
}
