#include "esp32_console.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble_cmd_parser.h"
#include "hal_console.h"
#include "hal_time.h"

#define CONSOLE_RX_TASK_STACK_BYTES (3072U)
#define CONSOLE_RX_TASK_PRIORITY    (3U)
#define CONSOLE_POLL_PERIOD_MS      (15U)
#define STM32_UART_LINE_MAX         (192U)

static StackType_t            s_console_stack[CONSOLE_RX_TASK_STACK_BYTES];
static StaticTask_t           s_console_tcb;
static esp32_console_cmd_cb_t s_cmd_cb          = NULL;
static bool                   s_stm_uart_active = false;

void esp32_console_init(void)
{
    /* Turn off stdout buffering so logs appear immediately on UART0 monitor */
    setvbuf(stdout, NULL, _IONBF, 0);
}

uint32_t hal_time_get_ms(void)
{
    int64_t us = esp_timer_get_time();
    if (us < 0) {
        return 0U;
    }
    return (uint32_t)((uint64_t)us / 1000ULL);
}

/* Task-context only; do not call from ISR */
void hal_console_log(const char *line)
{
    if (line != NULL) {
        printf("%s\n", line);
    }
}

static void init_optional_stm32_uart_bridge(void)
{
    uart_config_t cfg = {
        .baud_rate  = ESP32_STM32_BRIDGE_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT
    };

    if (uart_driver_install(UART_NUM_2, 512, 0, 0, NULL, 0) != ESP_OK) {
        return;
    }
    if (uart_param_config(UART_NUM_2, &cfg) != ESP_OK) {
        return;
    }
    if (uart_set_pin(UART_NUM_2,
                     UART_PIN_NO_CHANGE,
                     ESP32_STM32_BRIDGE_UART_RX_PIN,
                     UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE) != ESP_OK) {
        return;
    }

    /* Pull-up keeps RX2 idle-high when no jumper wire from STM32 PA9 is attached */
    gpio_pullup_en((gpio_num_t)ESP32_STM32_BRIDGE_UART_RX_PIN);
    s_stm_uart_active = true;
}

/* Polls USB-UART0 stdin for typed commands AND forwards optional STM32 PA9->GPIO16 logs */
static void console_rx_task_entry(void *param)
{
    char    pc_line[BLE_CMD_MAX_LEN + 8U];
    size_t  pc_len = 0U;
    char    stm_line[STM32_UART_LINE_MAX];
    size_t  stm_len = 0U;
    uint8_t rx_chunk[64];
    char    log_buf[128];

    (void)param;

    hal_console_log("[SYS] Console input ready (type HELP or TEST MODE ON via Serial or Simplicity Connect BLE)");

    while (true) {
        /* 1. Non-blocking read of user commands typed in PC Serial Console */
        int ch;
        while ((ch = getchar()) != EOF) {
            if ((ch == '\r') || (ch == '\n')) {
                if (pc_len > 0U) {
                    pc_line[pc_len] = '\0';
                    snprintf(log_buf, sizeof(log_buf),
                             "[%lums][CONSOLE] RX_CMD=\"%s\"",
                             (unsigned long)hal_time_get_ms(),
                             pc_line);
                    hal_console_log(log_buf);

                    if (s_cmd_cb != NULL) {
                        s_cmd_cb((const uint8_t *)pc_line, pc_len);
                    }
                    pc_len = 0U;
                }
            } else if ((ch == 0x08) || (ch == 0x7F)) {
                if (pc_len > 0U) {
                    pc_len--;
                }
            } else if ((ch >= 0x20) && (ch <= 0x7E)) {
                if (pc_len < (sizeof(pc_line) - 1U)) {
                    pc_line[pc_len++] = (char)ch;
                }
            }
        }

        /* 2. Forward STM32 USART1 (PA9) logs if wired to ESP32 GPIO16 (RX2) */
        if (s_stm_uart_active) {
            int n = uart_read_bytes(UART_NUM_2, rx_chunk, sizeof(rx_chunk), 0);
            for (int i = 0; i < n; i++) {
                char c = (char)rx_chunk[i];
                if ((c == '\r') || (c == '\n')) {
                    if (stm_len > 0U) {
                        stm_line[stm_len] = '\0';
                        printf("[STM32-UART] %s\n", stm_line);
                        stm_len = 0U;
                    }
                } else if ((c >= 0x20) && (c <= 0x7E)) {
                    if (stm_len < (sizeof(stm_line) - 1U)) {
                        stm_line[stm_len++] = c;
                    }
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(CONSOLE_POLL_PERIOD_MS));
    }
}

void esp32_console_start_rx(esp32_console_cmd_cb_t on_cmd_cb)
{
    s_cmd_cb = on_cmd_cb;
    init_optional_stm32_uart_bridge();

    xTaskCreateStatic(console_rx_task_entry,
                      "console_rx_task",
                      CONSOLE_RX_TASK_STACK_BYTES,
                      NULL,
                      CONSOLE_RX_TASK_PRIORITY,
                      s_console_stack,
                      &s_console_tcb);
}
