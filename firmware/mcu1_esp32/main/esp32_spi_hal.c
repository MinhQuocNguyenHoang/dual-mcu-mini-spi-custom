#include "esp32_spi_hal.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_rom_sys.h"

#include "hal_spi_master.h"
#include "ring_buffer.h"
#include "spi_proto.h"

/* Static 4-byte aligned DMA buffers (48B fits max frame + 4B TEST NOISE prefix) */
#define ESP32_DMA_TX_BUF_SIZE (48U)
#define ESP32_DMA_RX_BUF_SIZE (16U)

static spi_device_handle_t s_spi_device        = NULL;
static TaskHandle_t        s_master_task       = NULL;
static uint32_t            s_evt_spi_done_bit  = 0U;
static uint32_t            s_evt_slave_rdy_bit = 0U;

static uint8_t     s_tx_rb_storage[ESP32_SPI_RB_CAPACITY];
static uint8_t     s_rx_rb_storage[ESP32_SPI_RB_CAPACITY];
static RING_BUFFER s_tx_rb;
static RING_BUFFER s_rx_rb;

static void esp32_rb_clear(RING_BUFFER *rb)
{
    rb->head = 0U;
    rb->tail = 0U;
}

static DMA_ATTR uint8_t s_dma_tx_buf[ESP32_DMA_TX_BUF_SIZE];
static DMA_ATTR uint8_t s_dma_rx_buf[ESP32_DMA_RX_BUF_SIZE];

static spi_transaction_t s_active_trans;
static bool              s_xfer_in_progress = false;
static bool              s_is_read_phase    = false;
static size_t            s_active_read_len  = 0U;
static volatile bool     s_xfer_isr_done    = false;

/* Rising-edge EXTI on SLAVE_RDY (GPIO27): wake app_master_task immediately */
static void IRAM_ATTR slave_rdy_isr_handler(void *arg)
{
    BaseType_t woken = pdFALSE;
    (void)arg;

    if (s_master_task != NULL) {
        xTaskNotifyFromISR(s_master_task, s_evt_slave_rdy_bit, eSetBits, &woken);
        if (woken == pdTRUE) {
            portYIELD_FROM_ISR();
        }
    }
}

/* SPI post-transfer ISR callback; result is reclaimed in task context via poll_done */
static void IRAM_ATTR spi_post_transfer_cb(spi_transaction_t *trans)
{
    BaseType_t woken = pdFALSE;
    (void)trans;

    s_xfer_isr_done = true;

    if (s_master_task != NULL) {
        xTaskNotifyFromISR(s_master_task, s_evt_spi_done_bit, eSetBits, &woken);
        if (woken == pdTRUE) {
            portYIELD_FROM_ISR();
        }
    }
}

bool esp32_spi_hal_init(TaskHandle_t master_task,
                        uint32_t evt_spi_done_bit,
                        uint32_t evt_slave_rdy_bit)
{
    if (master_task == NULL) {
        return false;
    }

    s_master_task       = master_task;
    s_evt_spi_done_bit  = evt_spi_done_bit;
    s_evt_slave_rdy_bit = evt_slave_rdy_bit;
    s_xfer_in_progress  = false;
    s_is_read_phase     = false;
    s_active_read_len   = 0U;
    s_xfer_isr_done     = false;

    if (ring_buffer_init(&s_tx_rb, s_tx_rb_storage, (uint16_t)sizeof(s_tx_rb_storage)) == 0U) {
        return false;
    }
    if (ring_buffer_init(&s_rx_rb, s_rx_rb_storage, (uint16_t)sizeof(s_rx_rb_storage)) == 0U) {
        return false;
    }

    /* Drive CS manually so we can guarantee >= 50 us setup time for STM32 hardware NSS */
    gpio_config_t cs_cfg = {
        .pin_bit_mask = (1ULL << ESP32_SPI_PIN_CS),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE
    };
    if (gpio_config(&cs_cfg) != ESP_OK) {
        return false;
    }
    gpio_set_level((gpio_num_t)ESP32_SPI_PIN_CS, 1);

    /* Pull-down keeps SLAVE_RDY low if the jumper wire gets disconnected */
    gpio_config_t rdy_cfg = {
        .pin_bit_mask = (1ULL << ESP32_PIN_SLAVE_RDY),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type    = GPIO_INTR_POSEDGE
    };
    if (gpio_config(&rdy_cfg) != ESP_OK) {
        return false;
    }

    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if ((err != ESP_OK) && (err != ESP_ERR_INVALID_STATE)) {
        return false;
    }
    if (gpio_isr_handler_add((gpio_num_t)ESP32_PIN_SLAVE_RDY, slave_rdy_isr_handler, NULL) != ESP_OK) {
        return false;
    }

    spi_bus_config_t bus_cfg = {
        .sclk_io_num     = ESP32_SPI_PIN_SCK,
        .mosi_io_num     = ESP32_SPI_PIN_MOSI,
        .miso_io_num     = ESP32_SPI_PIN_MISO,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = (int)ESP32_DMA_TX_BUF_SIZE
    };
    if (spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_CH_AUTO) != ESP_OK) {
        return false;
    }

    /* SPI Mode 0, 250 kHz, manual CS (-1) */
    spi_device_interface_config_t dev_cfg = {
        .mode           = 0,
        .clock_speed_hz = ESP32_SPI_CLOCK_HZ,
        .spics_io_num   = -1,
        .queue_size     = 1,
        .post_cb        = spi_post_transfer_cb
    };
    if (spi_bus_add_device(SPI3_HOST, &dev_cfg, &s_spi_device) != ESP_OK) {
        return false;
    }

    return true;
}

void hal_spi_master_cs_low(void)
{
    gpio_set_level((gpio_num_t)ESP32_SPI_PIN_CS, 0);
    esp_rom_delay_us(ESP32_SPI_CS_SETUP_US);
}

void hal_spi_master_cs_high(void)
{
    gpio_set_level((gpio_num_t)ESP32_SPI_PIN_CS, 1);
}

bool hal_spi_master_is_slave_rdy(void)
{
    return gpio_get_level((gpio_num_t)ESP32_PIN_SLAVE_RDY) == 1;
}

/* Queue non-blocking Write phase through TX ring buffer and DMA buffer */
hal_spi_status_t hal_spi_master_start_write(const uint8_t *tx_buf, size_t len)
{
    if ((tx_buf == NULL) || (len == 0U) || (len > ESP32_DMA_TX_BUF_SIZE)) {
        return HAL_SPI_ERR_INVALID_ARG;
    }
    if (s_spi_device == NULL) {
        return HAL_SPI_ERR_HW;
    }
    if (s_xfer_in_progress) {
        return HAL_SPI_ERR_BUSY;
    }

    esp32_rb_clear(&s_tx_rb);
    for (size_t i = 0U; i < len; i++) {
        if (ring_buffer_push(&s_tx_rb, tx_buf[i]) == 0U) {
            return HAL_SPI_ERR_HW;
        }
    }
    for (size_t i = 0U; i < len; i++) {
        uint8_t b = 0U;
        if (ring_buffer_pop(&s_tx_rb, &b) == 0U) {
            return HAL_SPI_ERR_HW;
        }
        s_dma_tx_buf[i] = b;
    }

    memset(&s_active_trans, 0, sizeof(s_active_trans));
    s_active_trans.length    = len * 8U;
    s_active_trans.tx_buffer = s_dma_tx_buf;
    s_active_trans.rx_buffer = NULL;

    s_is_read_phase    = false;
    s_active_read_len  = 0U;
    s_xfer_isr_done    = false;
    s_xfer_in_progress = true;

    if (spi_device_queue_trans(s_spi_device, &s_active_trans, 0) != ESP_OK) {
        s_xfer_in_progress = false;
        return HAL_SPI_ERR_HW;
    }

    return HAL_SPI_OK;
}

/* Clock out 0xFF dummy bytes so STM32 sees MOSI[0] == 0xFF and enters Read phase */
hal_spi_status_t hal_spi_master_start_read(size_t fixed_len)
{
    if ((fixed_len == 0U) || (fixed_len > ESP32_DMA_RX_BUF_SIZE)) {
        return HAL_SPI_ERR_INVALID_ARG;
    }
    if (s_spi_device == NULL) {
        return HAL_SPI_ERR_HW;
    }
    if (s_xfer_in_progress) {
        return HAL_SPI_ERR_BUSY;
    }

    memset(s_dma_tx_buf, SPI_PROTO_DUMMY_BYTE, fixed_len);
    memset(s_dma_rx_buf, 0, fixed_len);

    memset(&s_active_trans, 0, sizeof(s_active_trans));
    s_active_trans.length    = fixed_len * 8U;
    s_active_trans.rxlength  = fixed_len * 8U;
    s_active_trans.tx_buffer = s_dma_tx_buf;
    s_active_trans.rx_buffer = s_dma_rx_buf;

    s_is_read_phase    = true;
    s_active_read_len  = fixed_len;
    s_xfer_isr_done    = false;
    s_xfer_in_progress = true;

    if (spi_device_queue_trans(s_spi_device, &s_active_trans, 0) != ESP_OK) {
        s_xfer_in_progress = false;
        return HAL_SPI_ERR_HW;
    }

    return HAL_SPI_OK;
}

/* Reclaim finished SPI transaction and move Read bytes into RX ring buffer */
bool hal_spi_master_poll_done(void)
{
    spi_transaction_t *done_trans = NULL;

    if (!s_xfer_in_progress || !s_xfer_isr_done) {
        return false;
    }

    if (spi_device_get_trans_result(s_spi_device, &done_trans, 0) != ESP_OK) {
        return false;
    }

    if (s_is_read_phase) {
        for (size_t i = 0U; i < s_active_read_len; i++) {
            (void)ring_buffer_push(&s_rx_rb, s_dma_rx_buf[i]);
        }
    }

    s_xfer_in_progress = false;
    s_xfer_isr_done    = false;
    s_is_read_phase    = false;
    s_active_read_len  = 0U;
    return true;
}

bool hal_spi_master_pop_rx_byte(uint8_t *out_byte)
{
    if (out_byte == NULL) {
        return false;
    }
    return ring_buffer_pop(&s_rx_rb, out_byte) != 0U;
}

void hal_spi_master_reset_rx_buf(void)
{
    esp32_rb_clear(&s_rx_rb);
}
