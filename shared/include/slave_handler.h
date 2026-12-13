#ifndef SLAVE_HANDLER_H
#define SLAVE_HANDLER_H
#include <stdint.h>
#include "laundry_ctrl.h"
#ifdef __cplusplus
extern "C" {
#endif
#define SLAVE_REQ_MAX_LEN 39 /* 5 byte header + 32 byte payload + 2 byte CRC */
#define SLAVE_RESP_LEN    16 /* FIXED_READ_LEN: mọi ACK/NACK đệm 0xFF cho đủ 16 byte */
typedef enum
{
    SLAVE_ST_WAIT_SOF = 0, /* chờ 0xA5, byte rác bị bỏ qua (resync) */
    SLAVE_ST_VER_TYPE,
    SLAVE_ST_SEQ,
    SLAVE_ST_CMD,
    SLAVE_ST_LEN,
    SLAVE_ST_PAYLOAD,
    SLAVE_ST_CRC_H,
    SLAVE_ST_CRC_L
} slave_parse_state_t;
typedef struct
{
    slave_parse_state_t state;
    uint8_t             frame[SLAVE_REQ_MAX_LEN]; /* khung REQ đang ghép */
    uint8_t             frame_idx;                /* số byte đã ghép */
    uint8_t             payload_left;             /* số byte payload còn phải nhận */
    uint8_t             has_last_seq;             /* 0 cho tới khi xử lý xong khung hợp lệ đầu tiên */
    uint8_t             last_seq;                 /* SEQ của khung hợp lệ gần nhất */
    uint8_t             last_resp[SLAVE_RESP_LEN];/* bản sao phản hồi gần nhất, trả lại khi master gửi trùng SEQ */
    uint8_t             resp[SLAVE_RESP_LEN];     /* phản hồi đang chờ master đọc */
    uint8_t             rx_ok;                    /* số khung hợp lệ đã xử lý (trả về trong lệnh GET_STAT) */
    uint8_t             rx_err;                   /* số khung lỗi CRC/VER/LEN hoặc bị cắt dở */
    laundry_ctrl_t     *laundry;                  /* con trỏ tới context bộ điều khiển 3 máy giặt */
} slave_handler_t;
void           slave_handler_init(slave_handler_t *h, laundry_ctrl_t *laundry);
uint8_t        slave_handler_feed(slave_handler_t *h, uint8_t byte);
const uint8_t *slave_handler_resp(const slave_handler_t *h);
void           slave_handler_abort(slave_handler_t *h);
#ifdef __cplusplus
}
#endif
#endif /* SLAVE_HANDLER_H */