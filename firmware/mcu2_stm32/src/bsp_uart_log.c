#include "bsp_uart_log.h"
#include "stm32f103xb.h"
#include "ring_buffer.h"
#include <stddef.h>
#define UART_TX_BUFFER_SIZE 1024
#define UART_RX_BUFFER_SIZE 128
static uint8_t uart_tx_buffer[UART_TX_BUFFER_SIZE]; /*chứa dữ liệu đang chờ truyền*/
static uint8_t uart_rx_buffer[UART_RX_BUFFER_SIZE]; /*chứa dữ liệu đang chờ đọc*/
static RING_BUFFER uart_tx_ring_buffer; /*quản lý buffer*/
static RING_BUFFER uart_rx_ring_buffer; /*quản lý buffer*/
volatile uint32_t uart_rx_overflow_count = 0;
volatile uint32_t uart_rx_received_count = 0;
void bsp_uart_log_init(void)
{
    /*Khởi tạo ring buffer*/
    ring_buffer_init(&uart_tx_ring_buffer, uart_tx_buffer, UART_TX_BUFFER_SIZE);
    ring_buffer_init(&uart_rx_ring_buffer, uart_rx_buffer, UART_RX_BUFFER_SIZE);
    /*Bật clock cho GPIOA và USART1*/
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_USART1EN;
    /*Cấu hình PA9 (TX) là Alternate function (AF) output Push-Pull*/
    GPIOA->CRH &= ~(GPIO_CRH_MODE9 | GPIO_CRH_CNF9); /*xóa cấu hình cũ của PA9*/
    GPIOA->CRH |= GPIO_CRH_MODE9 | GPIO_CRH_CNF9_1; /*output 50 MHz, AF push-pull*/
    /* Cấu hình PA10 (RX) là Input Pull-up */
    GPIOA->CRH &= ~(GPIO_CRH_MODE10 | GPIO_CRH_CNF10); /*xóa cấu hình cũ của PA10*/
    GPIOA->CRH |= GPIO_CRH_CNF10_1; /*input, pull-up*/
    GPIOA->BSRR = GPIO_BSRR_BS10; /*kéo PA10 lên mức cao (pull-up)*/
    /*Cấu hình baudrate là 115200*/
    /*Baudrate = fCK / (16 * USARTDIV)*/
    uint32_t fCK = 72000000; /*72 MHz*/
    uint32_t baudrate = 115200;
    uint32_t div = 16 * baudrate;
    uint32_t integer = fCK / div;
    uint32_t remainder = fCK % div;
    uint32_t fraction  = (remainder * 16 + (div / 2)) / div;
    /*Nếu fraction làm tròn thành 16 (tràn 4 bit), cộng 1 vào integer và đưa fraction về 0*/
    if (fraction >= 16U)
    {
        integer += 1;
        fraction  = 0;
    }
    /*Ghi giá trị vào thanh ghi BRR của USART1*/
    USART1->BRR = (integer << 4) | (fraction & 0x0F);
    /*Cấu hình USART1 8 bit dữ liệu, không Parity, 1 Stop bit*/
    USART1->CR2 = 0; /*1 Stop bit*/
    USART1->CR1 &= ~(USART_CR1_M | USART_CR1_PCE); /*8 bit dữ liệu*/
    /*Bật TX, RX, RXNEIE, USART1*/
    USART1->CR1 |= (USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE | USART_CR1_UE);
    /*Bật USART1 IRQ trong NVIC*/
    NVIC_EnableIRQ(USART1_IRQn);
}
uint8_t bsp_uart_log_send_char(uint8_t data)
{
    if (ring_buffer_push(&uart_tx_ring_buffer, data) == 0U)
    {
        return 0U;
    }
    /*Bật ngắt TXEIE để phần cứng tự đọc dữ liệu từ TX buffer và gửi đi*/
    USART1->CR1 |= USART_CR1_TXEIE;
    return 1U;
}
void bsp_uart_log_send_string(const char *str)
{
    if (str == NULL)
    {
        return;
    }
    while (*str != '\0')
    {
        while (bsp_uart_log_send_char((uint8_t)(*str)) == 0U)
        {
            /*Chờ nếu TX ring buffer tạm đầy để không bị mất ký tự*/
        }
        str++;
    }
}
void hal_uart_log(const char *line)
{
    if (line == NULL)
    {
        return;
    }
    while (*line != '\0')
    {
        if (bsp_uart_log_send_char((uint8_t)(*line)) == 0U)
        {
            break; /* Non-blocking: drop excess bytes during heavy burst so SPI/OLED never stall */
        }
        line++;
    }
    (void)bsp_uart_log_send_char((uint8_t)'\r');
    (void)bsp_uart_log_send_char((uint8_t)'\n');
}

uint8_t bsp_uart_log_read_char(uint8_t *p_data)
{
    if (p_data == NULL)
    {
        return 0U;
    }
    return ring_buffer_pop(&uart_rx_ring_buffer, p_data);
}
void USART1_IRQHandler(void)
{ 
    /* Kiểm tra RXNE và RXNEIE */
    if ((USART1->SR & (USART_SR_RXNE | USART_SR_ORE)) && (USART1->CR1 & USART_CR1_RXNEIE))
    {
        /* Đọc byte từ USART1->DR */
        uint8_t data = (uint8_t)USART1->DR;
        /* Đếm số byte USART đã nhận */
        uart_rx_received_count++;
        /* Lưu byte vào RX buffer */
        if (ring_buffer_push(&uart_rx_ring_buffer, data) == 0U)
        {
            uart_rx_overflow_count++;
        }
    }
    /* Kiểm tra TXE và TXEIE */
    if ((USART1->SR & USART_SR_TXE) &&
        (USART1->CR1 & USART_CR1_TXEIE))
    {
        uint8_t data;

        /* Lấy một byte từ TX buffer */
        if (ring_buffer_pop(&uart_tx_ring_buffer, &data))
        {
            /* Ghi byte vào USART1->DR */
            USART1->DR = data;
        }
        else
        {
            /* Tắt TXEIE khi không còn dữ liệu */
            USART1->CR1 &= ~USART_CR1_TXEIE;
        }
    }
}