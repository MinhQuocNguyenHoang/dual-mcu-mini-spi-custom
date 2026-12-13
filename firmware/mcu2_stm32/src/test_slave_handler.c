#include <stddef.h>
#include <stdint.h>
#include "stm32f1xx.h"
#include "bsp_rcc_systick.h"
#include "hal_time.h"
#include "bsp_spi_slave.h"
#include "spi_proto.h"
#include "laundry_ctrl.h"
#include "slave_handler.h"

#define ENABLE_SPI2_MASTER_TEST 1
#define PIN(n)                  (1UL << (n))

laundry_ctrl_t  g_laundry_ctx;
slave_handler_t g_slave_handler;

static void app_poll_once(void)
{
    uint8_t rx_byte;
    uint8_t tx_loaded = 0;

    while (bsp_spi_slave_rx_pop(&rx_byte) != 0)
    {
        if (slave_handler_feed(&g_slave_handler, rx_byte) != 0)
        {
            bsp_spi_slave_tx_load(slave_handler_resp(&g_slave_handler), SLAVE_RESP_LEN);
            tx_loaded = 1;
        }
    }

    if (bsp_spi_slave_frame_done() != 0)
    {
        if (tx_loaded == 0)
        {
            bsp_slave_rdy_set(0);
        }
        slave_handler_abort(&g_slave_handler);
    }

    laundry_ctrl_tick(&g_laundry_ctx, hal_time_get_ms());
}

#if (ENABLE_SPI2_MASTER_TEST == 1)

volatile uint8_t proto_test_done  = 0;
volatile uint8_t proto_test_pass  = 0;
volatile uint8_t proto_test_step  = 0;
volatile uint8_t proto_test_error = 0;
volatile uint8_t last_rx_frame[SPI_PROTO_FIXED_READ_LEN];

static void spi2_master_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPBEN;
    RCC->APB1ENR |= RCC_APB1ENR_SPI2EN;

    /* PB12: CS (Output PP), PB13: SCK (AF PP), PB14: MISO (Input floating), PB15: MOSI (AF PP) */
    GPIOB->CRH &= ~((0xFUL << 16) | (0xFUL << 20) | (0xFUL << 24) | (0xFUL << 28));
    GPIOB->CRH |=  ((0x3UL << 16) | (0xBUL << 20) | (0x4UL << 24) | (0xBUL << 28));

    /* PB1: Master RDY input pull-down */
    GPIOB->CRL &= ~(0xFUL << 4);
    GPIOB->CRL |=  (0x8UL << 4);
    GPIOB->BRR  =  PIN(1);

    GPIOB->BSRR = PIN(12);

    SPI2->CR1 = 0;
    SPI2->CR2 = 0;
    SPI2->CR1 = SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI | SPI_CR1_BR_2 | SPI_CR1_BR_0;
    SPI2->CR1 |= SPI_CR1_SPE;
}

static void spi2_cs_low(void)
{
    GPIOB->BRR = PIN(12);
    __NOP();
    __NOP();
}

static void spi2_cs_high(void)
{
    __NOP();
    __NOP();
    GPIOB->BSRR = PIN(12);
}

static uint8_t spi2_transfer(uint8_t tx_data, uint8_t *rx_data)
{
    uint32_t timeout = 1000000;
    while ((SPI2->SR & SPI_SR_TXE) == 0)
    {
        if (timeout-- == 0) return 0;
    }
    *(__IO uint8_t *)&SPI2->DR = tx_data;

    timeout = 1000000;
    while ((SPI2->SR & SPI_SR_RXNE) == 0)
    {
        if (timeout-- == 0) return 0;
    }
    *rx_data = *(__IO uint8_t *)&SPI2->DR;
    return 1;
}

static uint8_t spi2_wait_not_busy(void)
{
    uint32_t timeout = 1000000;
    while ((SPI2->SR & SPI_SR_BSY) != 0)
    {
        if (timeout-- == 0) return 0;
    }
    return 1;
}

static uint8_t master_transact_raw(const uint8_t *tx_raw, size_t tx_len, uint8_t *rx_raw)
{
    size_t   i;
    uint8_t  dummy;
    uint32_t timeout;

    /* Pha Write */
    spi2_cs_low();
    for (i = 0; i < tx_len; i++)
    {
        if (spi2_transfer(tx_raw[i], &dummy) == 0)
        {
            spi2_cs_high();
            return 2;
        }
    }
    if (spi2_wait_not_busy() == 0)
    {
        spi2_cs_high();
        return 2;
    }
    spi2_cs_high();

    /* Chờ Slave xử lý xong và kéo RDY lên HIGH */
    timeout = 1000000;
    while ((GPIOB->IDR & PIN(1)) == 0)
    {
        app_poll_once();
        if (timeout-- == 0)
        {
            return 3;
        }
    }

    /* Pha Read: đọc đủ 16 byte */
    spi2_cs_low();
    for (i = 0; i < SPI_PROTO_FIXED_READ_LEN; i++)
    {
        if (spi2_transfer(SPI_PROTO_DUMMY_BYTE, &rx_raw[i]) == 0)
        {
            spi2_cs_high();
            return 4;
        }
        last_rx_frame[i] = rx_raw[i];
    }
    if (spi2_wait_not_busy() == 0)
    {
        spi2_cs_high();
        return 4;
    }
    spi2_cs_high();

    /* Hạ RDY xuống LOW sau khi giao dịch kết thúc */
    app_poll_once();
    return 0;
}

static uint8_t master_send_cmd(uint8_t seq, uint8_t cmd, const uint8_t *payload, uint8_t len, uint8_t *rx_raw)
{
    spi_frame_t req;
    uint8_t     tx_raw[SPI_PROTO_MAX_FRAME_SIZE];
    uint8_t     i;
    size_t      tx_len;

    req.ver  = SPI_PROTO_VERSION;
    req.type = SPI_FRAME_REQ;
    req.seq  = seq;
    req.cmd  = cmd;
    req.len  = len;
    for (i = 0; i < len; i++)
    {
        req.payload[i] = payload[i];
    }

    tx_len = spi_proto_encode(&req, tx_raw, sizeof(tx_raw));
    if (tx_len == 0)
    {
        return 1;
    }
    return master_transact_raw(tx_raw, tx_len, rx_raw);
}

static void run_full_proto_test(void)
{
    uint8_t rx[SPI_PROTO_FIXED_READ_LEN];
    uint8_t p[2];
    uint8_t err;
    uint8_t ack_hdr  = (uint8_t)((SPI_PROTO_VERSION << 4) | SPI_FRAME_ACK);
    uint8_t nack_hdr = (uint8_t)((SPI_PROTO_VERSION << 4) | SPI_FRAME_NACK);

    proto_test_done  = 0;
    proto_test_pass  = 0;
    proto_test_error = 0;

    /* Bước 1: CMD_PING (SEQ=1) -> ACK [0x55] */
    proto_test_step = 1;
    err = master_send_cmd(1, CMD_PING, NULL, 0, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[3] != CMD_PING) || (rx[4] != 1) || (rx[5] != SPI_PROTO_PING_MAGIC))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 2: CMD_GET_STAT (SEQ=2) -> ACK 8 byte (3 máy đều IDLE = 0) */
    proto_test_step = 2;
    err = master_send_cmd(2, CMD_GET_STAT, NULL, 0, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[3] != CMD_GET_STAT) || (rx[4] != 8) || (rx[5] != LAUNDRY_ST_IDLE))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 3: CMD_BOOK máy 1 (SEQ=3) -> ACK [1, BOOKED, 30] */
    proto_test_step = 3;
    p[0] = 1;
    err = master_send_cmd(3, CMD_BOOK, p, 1, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[5] != 1) || (rx[6] != LAUNDRY_ST_BOOKED) || (rx[7] != 30))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 4: Retry trùng SEQ=3 -> Phải trả về cache ACK chứ KHÔNG báo BUSY */
    proto_test_step = 4;
    err = master_send_cmd(3, CMD_BOOK, p, 1, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[6] != LAUNDRY_ST_BOOKED))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 5: CMD_BOOK máy 1 với SEQ=4 mới -> Phải trả về NACK_BUSY (0x06) */
    proto_test_step = 5;
    err = master_send_cmd(4, CMD_BOOK, p, 1, rx);
    if ((err != 0) || (rx[1] != nack_hdr) || (rx[5] != SPI_NACK_BUSY))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 6: CMD_CANCEL máy 1 (SEQ=5) -> ACK [1, IDLE, 0] */
    proto_test_step = 6;
    err = master_send_cmd(5, CMD_CANCEL, p, 1, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[6] != LAUNDRY_ST_IDLE) || (rx[7] != 0))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 7: CMD_START máy 1 trong 20 giây (SEQ=6) -> ACK [1, WASHING, 20] */
    proto_test_step = 7;
    p[0] = 1;
    p[1] = 20;
    err = master_send_cmd(6, CMD_START, p, 2, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[6] != LAUNDRY_ST_WASHING) || (rx[7] != 20))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 8: CMD_EXTEND máy 1 thêm 10 giây (SEQ=7) -> ACK [1, WASHING, 30] */
    proto_test_step = 8;
    p[0] = 1;
    p[1] = 10;
    err = master_send_cmd(7, CMD_EXTEND, p, 2, rx);
    if ((err != 0) || (rx[1] != ack_hdr) || (rx[6] != LAUNDRY_ST_WASHING) || (rx[7] != 30))
    {
        proto_test_error = (err != 0) ? err : 5;
        proto_test_done  = 1;
        return;
    }

    /* Bước 9: Gửi khung sai CRC (SEQ=8) -> NACK_CRC (0x01), sau đó CMD_RESET (SEQ=9) -> IDLE */
    proto_test_step = 9;
    {
        spi_frame_t bad_req;
        uint8_t     bad_raw[SPI_PROTO_MAX_FRAME_SIZE];
        size_t      bad_len;

        bad_req.ver        = SPI_PROTO_VERSION;
        bad_req.type       = SPI_FRAME_REQ;
        bad_req.seq        = 8;
        bad_req.cmd        = CMD_RESET;
        bad_req.len        = 1;
        bad_req.payload[0] = 1;

        bad_len = spi_proto_encode(&bad_req, bad_raw, sizeof(bad_raw));
        bad_raw[bad_len - 1] ^= 0xFF;

        err = master_transact_raw(bad_raw, bad_len, rx);
        if ((err != 0) || (rx[1] != nack_hdr) || (rx[5] != SPI_NACK_CRC))
        {
            proto_test_error = (err != 0) ? err : 5;
            proto_test_done  = 1;
            return;
        }

        p[0] = 1;
        err = master_send_cmd(9, CMD_RESET, p, 1, rx);
        if ((err != 0) || (rx[1] != ack_hdr) || (rx[6] != LAUNDRY_ST_IDLE))
        {
            proto_test_error = (err != 0) ? err : 5;
            proto_test_done  = 1;
            return;
        }
    }

    proto_test_pass = 1;
    proto_test_done = 1;
}
#endif

int main(void)
{
    bsp_clock_init();
    bsp_systick_init();

    laundry_ctrl_init(&g_laundry_ctx, hal_time_get_ms());
    slave_handler_init(&g_slave_handler, &g_laundry_ctx);

    bsp_spi_slave_init();

#if (ENABLE_SPI2_MASTER_TEST == 1)
    spi2_master_init();
    run_full_proto_test();
#endif

    while (1)
    {
        app_poll_once();
    }
}