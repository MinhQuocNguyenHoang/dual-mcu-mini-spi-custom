#include <stddef.h>
#include "laundry_ctrl.h"

#define SEC_TICK_MS (1000)

static uint8_t is_valid_machine_id(uint8_t machine_id)
{
    return ((machine_id >= 1) && (machine_id <= LAUNDRY_MACHINE_COUNT)) ? 1 : 0;
}

void laundry_ctrl_init(laundry_ctrl_t *ctx, uint32_t now_ms)
{
    uint8_t i;

    if (ctx == NULL)
    {
        return;
    }

    for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
    {
        ctx->machines[i].state          = LAUNDRY_ST_IDLE;
        ctx->machines[i].rem_sec        = 0;
        ctx->machines[i].btn_stable_cnt = 0;
        ctx->machines[i].btn_pressed    = 0;
    }

    ctx->rx_ok_cnt     = 0;
    ctx->rx_err_cnt    = 0;
    ctx->last_sec_ms   = now_ms;
    ctx->last_btn_ms   = now_ms;
    ctx->last_blink_ms = now_ms;
    ctx->last_oled_ms  = now_ms;
    ctx->blink_on          = 0;
    ctx->oled_dirty        = 1;
    ctx->spi_use_rdy       = 1;
    ctx->spi_busy_delay_ms = 0;
    ctx->rx_overflow_cnt   = 0;
}

void laundry_ctrl_tick(laundry_ctrl_t *ctx, uint32_t now_ms)
{
    uint8_t i;

    if (ctx == NULL)
    {
        return;
    }

    /* Đếm thời gian mỗi 1000 ms (chống tràn 32-bit bằng phép trừ không dấu) */
    while ((uint32_t)(now_ms - ctx->last_sec_ms) >= SEC_TICK_MS)
    {
        ctx->last_sec_ms += SEC_TICK_MS;

        for (i = 0; i < LAUNDRY_MACHINE_COUNT; i++)
        {
            laundry_machine_t *m = &ctx->machines[i];

            if (m->state == LAUNDRY_ST_BOOKED)
            {
                if (m->rem_sec > 1)
                {
                    m->rem_sec--;
                }
                else
                {
                    /* Hết 30s giữ chỗ mà người dùng chưa bắt đầu -> tự giải phóng về IDLE */
                    m->rem_sec      = 0;
                    m->state        = LAUNDRY_ST_IDLE;
                    ctx->oled_dirty = 1;
                }
            }
            else if (m->state == LAUNDRY_ST_WASHING)
            {
                if (m->rem_sec > 1)
                {
                    m->rem_sec--;
                }
                else
                {
                    /* Giặt xong -> chuyển sang DONE chờ lấy đồ / reset */
                    m->rem_sec      = 0;
                    m->state        = LAUNDRY_ST_DONE;
                    ctx->oled_dirty = 1;
                }
            }
            else
            {
                /* IDLE và DONE không đếm ngược */
            }
        }
    }
}

spi_nack_err_t laundry_ctrl_book(laundry_ctrl_t *ctx, uint8_t machine_id)
{
    laundry_machine_t *m;

    if (ctx == NULL)
    {
        return SPI_NACK_EXEC_FAILED;
    }
    if (is_valid_machine_id(machine_id) == 0)
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    m = &ctx->machines[machine_id - 1];

    /* Chỉ cho phép đặt chỗ khi máy đang rảnh hoàn toàn */
    if (m->state != LAUNDRY_ST_IDLE)
    {
        return SPI_NACK_BUSY;
    }

    m->state        = LAUNDRY_ST_BOOKED;
    m->rem_sec      = LAUNDRY_BOOK_HOLD_SEC;
    ctx->oled_dirty = 1;
    return SPI_NACK_NONE;
}

spi_nack_err_t laundry_ctrl_cancel(laundry_ctrl_t *ctx, uint8_t machine_id)
{
    laundry_machine_t *m;

    if (ctx == NULL)
    {
        return SPI_NACK_EXEC_FAILED;
    }
    if (is_valid_machine_id(machine_id) == 0)
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    m = &ctx->machines[machine_id - 1];

    /* Chỉ cho phép hủy khi máy đang ở trạng thái BOOKED */
    if (m->state != LAUNDRY_ST_BOOKED)
    {
        return SPI_NACK_EXEC_FAILED;
    }

    m->state        = LAUNDRY_ST_IDLE;
    m->rem_sec      = 0;
    ctx->oled_dirty = 1;
    return SPI_NACK_NONE;
}

spi_nack_err_t laundry_ctrl_start(laundry_ctrl_t *ctx, uint8_t machine_id, uint8_t dur_sec)
{
    laundry_machine_t *m;
    uint8_t            actual_dur;

    if (ctx == NULL)
    {
        return SPI_NACK_EXEC_FAILED;
    }
    if (is_valid_machine_id(machine_id) == 0)
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    actual_dur = (dur_sec == 0) ? LAUNDRY_DEFAULT_WASH_SEC : dur_sec;
    if ((actual_dur < LAUNDRY_MIN_WASH_SEC) || (actual_dur > LAUNDRY_MAX_WASH_SEC))
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    m = &ctx->machines[machine_id - 1];

    /* Có thể bắt đầu giặt trực tiếp từ IDLE hoặc từ trạng thái đã BOOKED */
    if ((m->state != LAUNDRY_ST_IDLE) && (m->state != LAUNDRY_ST_BOOKED))
    {
        return SPI_NACK_BUSY;
    }

    m->state        = LAUNDRY_ST_WASHING;
    m->rem_sec      = actual_dur;
    ctx->oled_dirty = 1;
    return SPI_NACK_NONE;
}

spi_nack_err_t laundry_ctrl_extend(laundry_ctrl_t *ctx, uint8_t machine_id, uint8_t add_sec)
{
    laundry_machine_t *m;
    uint8_t            step;
    uint16_t           new_rem;

    if (ctx == NULL)
    {
        return SPI_NACK_EXEC_FAILED;
    }
    if (is_valid_machine_id(machine_id) == 0)
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    m = &ctx->machines[machine_id - 1];

    /* Chỉ gia hạn được khi máy đang giặt */
    if (m->state != LAUNDRY_ST_WASHING)
    {
        return SPI_NACK_EXEC_FAILED;
    }

    step    = (add_sec == 0) ? LAUNDRY_EXTEND_STEP_SEC : add_sec;
    new_rem = (uint16_t)m->rem_sec + (uint16_t)step;
    if (new_rem > (uint16_t)LAUNDRY_MAX_WASH_SEC)
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    m->rem_sec      = (uint8_t)new_rem;
    ctx->oled_dirty = 1;
    return SPI_NACK_NONE;
}

spi_nack_err_t laundry_ctrl_reset(laundry_ctrl_t *ctx, uint8_t machine_id)
{
    laundry_machine_t *m;

    if (ctx == NULL)
    {
        return SPI_NACK_EXEC_FAILED;
    }
    if (is_valid_machine_id(machine_id) == 0)
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    m = &ctx->machines[machine_id - 1];

    /* Đưa máy về IDLE từ bất kỳ trạng thái nào (đặc biệt sau DONE hoặc dừng khẩn) */
    m->state        = LAUNDRY_ST_IDLE;
    m->rem_sec      = 0;
    ctx->oled_dirty = 1;
    return SPI_NACK_NONE;
}

spi_nack_err_t laundry_ctrl_set_mode(laundry_ctrl_t *ctx, uint8_t use_rdy, uint8_t busy_delay_ms)
{
    if (ctx == NULL)
    {
        return SPI_NACK_EXEC_FAILED;
    }
    if ((use_rdy > 1U) || (busy_delay_ms > LAUNDRY_MAX_BUSY_DELAY_MS))
    {
        return SPI_NACK_OUT_OF_RANGE;
    }

    ctx->spi_use_rdy       = use_rdy;
    ctx->spi_busy_delay_ms = busy_delay_ms;
    ctx->oled_dirty        = 1;
    return SPI_NACK_NONE;
}