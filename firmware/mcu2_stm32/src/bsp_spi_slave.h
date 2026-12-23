#ifndef BSP_SPI_SLAVE_H
#define BSP_SPI_SLAVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define BSP_SPI_FRAME_LEN  16 /*độ dài cố định của khung phản hồi ở pha Read*/
void bsp_spi_slave_init(void); /*khởi tạo GPIO, SPI1 slave, EXTI4, NVIC (gọi sau bsp_clock_init)*/
void bsp_slave_rdy_set(uint8_t high); /*PB0: 1 = HIGH báo master đọc, 0 = LOW*/
uint8_t bsp_spi_slave_rx_pop(uint8_t *byte); /*lấy 1 byte từ RX ring buffer, trả 1 nếu có, 0 nếu rỗng*/
uint8_t bsp_spi_slave_frame_done(void); /*trả 1 nếu vừa hết 1 giao dịch (CS lên cao), tự xóa cờ*/
void bsp_spi_slave_tx_load(const uint8_t *data, uint8_t len); /*nạp khung phản hồi, đệm 0xFF cho đủ 16 byte, rồi kéo SLAVE_RDY lên HIGH*/
uint32_t bsp_spi_slave_rx_overflow(void); /*số byte bị drop vì RX buffer đầy*/
void bsp_spi_slave_rx_overflow_reset(void); /*xóa bộ đếm tràn RX khi bắt đầu bài test mới*/
#ifdef __cplusplus
}
#endif
#endif /* BSP_SPI_SLAVE_H */