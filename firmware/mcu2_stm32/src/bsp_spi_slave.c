#include "bsp_spi_slave.h"
#include "ring_buffer.h"
#include "stm32f1xx.h"
#define SPI_RX_BUF_SIZE 128 /*lũy thừa của 2, >= 128*/
static uint8_t rx_storage[SPI_RX_BUF_SIZE];
static RING_BUFFER rx_rb;
static volatile uint32_t spi_rx_overflow_count;
static uint8_t tx_frame[BSP_SPI_FRAME_LEN]; /*khung phản hồi + đệm 0xFF*/
static volatile uint8_t tx_idx; /*byte tiếp theo sẽ nạp vào DR*/
static volatile uint8_t byte_idx; /*vị trí byte trong giao dịch hiện tại*/
static volatile uint8_t read_phase; /*1 nếu byte đầu của master là 0xFF*/
static volatile uint8_t frame_done; /*EXTI4 đặt, main xóa*/
static void gpio_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN | RCC_APB2ENR_AFIOEN;
    GPIOA->CRL &= ~(GPIO_CRL_MODE4 | GPIO_CRL_CNF4 | GPIO_CRL_MODE5 | GPIO_CRL_CNF5 |
                    GPIO_CRL_MODE6 | GPIO_CRL_CNF6 | GPIO_CRL_MODE7 | GPIO_CRL_CNF7);
    GPIOA->CRL |= GPIO_CRL_CNF4_1; /*PA4 (CS): input pull-up/pull-down*/
    GPIOA->BSRR = GPIO_BSRR_BS4; /*ODR4 = 1 => chọn pull-up*/
    GPIOA->CRL |= GPIO_CRL_CNF5_0; /*PA5 (SCK): input floating*/
    GPIOA->CRL |= GPIO_CRL_CNF6_1 | GPIO_CRL_MODE6; /*PA6 (MISO): alternate function push-pull 50 MHz*/
    GPIOA->CRL |= GPIO_CRL_CNF7_0; /*PA7 (MOSI): input floating*/
    GPIOB->BSRR = GPIO_BSRR_BR0; /*PB0 (SLAVE_RDY): ghi LOW trước khi thành output*/
    GPIOB->CRL &= ~(GPIO_CRL_MODE0 | GPIO_CRL_CNF0);
    GPIOB->CRL |= GPIO_CRL_MODE0_1; /*output push-pull 2 MHz*/
}
void bsp_slave_rdy_set(uint8_t high)
{
    if (high)
    {
        GPIOB->BSRR = GPIO_BSRR_BS0;
    }
    else
    {
        GPIOB->BSRR = GPIO_BSRR_BR0;
    }
}
static void spi1_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
    SPI1->CR1 = 0; /*slave, CPOL=0, CPHA=0, 8-bit, MSB first, NSS phần cứng*/
    SPI1->CR2 = SPI_CR2_RXNEIE | SPI_CR2_ERRIE; /*TXEIE chỉ bật khi có khung để gửi*/
    NVIC_SetPriority(SPI1_IRQn, 1);
    NVIC_EnableIRQ(SPI1_IRQn);
    SPI1->DR = 0xFF; /* Tránh đẩy byte rác 0x00 nếu Master đọc sớm trước khi có TX frame */
    SPI1->CR1 |= SPI_CR1_SPE; /*bật SPI sau cùng*/
}
static void exti4_init(void)
{
    AFIO->EXTICR[1] &= ~AFIO_EXTICR2_EXTI4;
    AFIO->EXTICR[1] |= AFIO_EXTICR2_EXTI4_PA; /*EXTI4 lấy từ PA4*/
    EXTI->PR = EXTI_PR_PR4; /*xóa cờ cũ (nếu có)*/
    EXTI->RTSR |= EXTI_RTSR_TR4; /*cạnh lên: CS nhả về HIGH*/
    EXTI->IMR |= EXTI_IMR_MR4;
    NVIC_SetPriority(EXTI4_IRQn, 1); /*cùng mức với SPI1 để không chen ngang nhau*/
    NVIC_EnableIRQ(EXTI4_IRQn);
}
void bsp_spi_slave_init(void)
{
    if (!ring_buffer_init(&rx_rb, rx_storage, SPI_RX_BUF_SIZE))
    {
        while (1)
        {   
        }
    }
    tx_idx = BSP_SPI_FRAME_LEN;
    byte_idx = 0;
    read_phase = 0;
    frame_done = 0;
    spi_rx_overflow_count = 0;
    gpio_init();
    spi1_init();
    exti4_init();
}
uint8_t bsp_spi_slave_rx_pop(uint8_t *byte)
{
    return ring_buffer_pop(&rx_rb, byte) ? 1 : 0;
}
uint8_t bsp_spi_slave_frame_done(void)
{
    uint8_t done;
    __disable_irq();
    done = frame_done;
    frame_done = 0;
    __enable_irq();
    return done;
}
void bsp_spi_slave_tx_load(const uint8_t *data, uint8_t len)
{
    uint8_t i;
    if (data == NULL)
    {
        return;
    }
    if (len > BSP_SPI_FRAME_LEN)
    {
        len = BSP_SPI_FRAME_LEN;
    }
    for (i = 0; i < BSP_SPI_FRAME_LEN; i++)
    {
        tx_frame[i] = (i < len) ? data[i] : 0xFF; /*đệm 0xFF cho đủ 16 byte*/
    }
    __disable_irq();
    SPI1->CR2 &= ~SPI_CR2_TXEIE;
    SPI1->DR = tx_frame[0]; /*preload byte đầu trước khi master clock*/
    tx_idx = 1;
    SPI1->CR2 |= SPI_CR2_TXEIE;
    __enable_irq();
    bsp_slave_rdy_set(1); /*báo master sang pha Read*/
}
uint32_t bsp_spi_slave_rx_overflow(void)
{
    return spi_rx_overflow_count;
}
void bsp_spi_slave_rx_overflow_reset(void)
{
    __disable_irq();
    spi_rx_overflow_count = 0;
    __enable_irq();
}
static void rx_byte(uint8_t data)
{
    if (byte_idx == 0)
    {
        read_phase = (data == 0xFF) ? 1 : 0; /*byte đầu 0xFF = pha Read, còn lại = pha Write*/
        if (!read_phase)
        {
            /* Bat dau pha Write moi -> huy khung phan hoi cu & ha SLAVE_RDY ngay de tranh ket PB0=HIGH */
            SPI1->CR2 &= ~SPI_CR2_TXEIE;
            tx_idx = BSP_SPI_FRAME_LEN;
            if (SPI1->SR & SPI_SR_TXE)
            {
                SPI1->DR = 0xFF;
            }
            bsp_slave_rdy_set(0);
        }
    }
    if (byte_idx < 255)
    {
        byte_idx++;
    }
    if (!read_phase)
    {
        if (ring_buffer_push(&rx_rb, data) == 0U)
        {
            spi_rx_overflow_count++;
        }
    }
}
void SPI1_IRQHandler(void)
{
    uint32_t sr = SPI1->SR;
    if (sr & SPI_SR_OVR)
    {
        (void)SPI1->DR; /*xóa OVR: đọc DR rồi đọc SR*/
        (void)SPI1->SR;
        sr = SPI1->SR;
    }
    if (sr & SPI_SR_RXNE)
    {
        rx_byte((uint8_t)SPI1->DR);
    }
    if ((sr & SPI_SR_TXE) && (SPI1->CR2 & SPI_CR2_TXEIE))
    {
        if (tx_idx < BSP_SPI_FRAME_LEN)
        {
            SPI1->DR = tx_frame[tx_idx];
            tx_idx++;
        }
        else
        {
            SPI1->CR2 &= ~SPI_CR2_TXEIE; /*đã nạp đủ 16 byte*/
        }
    }
}
void EXTI4_IRQHandler(void)
{
    EXTI->PR = EXTI_PR_PR4; /*xóa cờ ngắt*/
    if (SPI1->SR & SPI_SR_RXNE)
    {
        rx_byte((uint8_t)SPI1->DR); /*còn byte cuối chưa kịp đọc*/
    }
    if (read_phase)
    {
        SPI1->CR2 &= ~SPI_CR2_TXEIE; /*xong pha Read*/
        tx_idx = BSP_SPI_FRAME_LEN;
        if (SPI1->SR & SPI_SR_TXE)
        {
            SPI1->DR = 0xFF; /* Dat lai byte rong de phat hien doc som khi khong dung SLAVE_RDY */
        }
        bsp_slave_rdy_set(0);
    }
    byte_idx = 0;
    read_phase = 0;
    frame_done = 1;
}