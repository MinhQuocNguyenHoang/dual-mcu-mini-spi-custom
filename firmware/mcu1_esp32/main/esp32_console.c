#include "esp32_console.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble_cmd_parser.h"
#include "hal_console.h"
#include "hal_time.h"

#define CONSOLE_RX_TASK_STACK_BYTES (3072U)
#define CONSOLE_RX_TASK_PRIORITY    (3U)
#define CONSOLE_POLL_PERIOD_MS      (15U)

static StackType_t            s_console_stack[CONSOLE_RX_TASK_STACK_BYTES];
static StaticTask_t           s_console_tcb;
static esp32_console_cmd_cb_t s_cmd_cb = NULL;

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

/* Polls USB-UART0 stdin so user can enter commands from PC Console in addition to BLE Simplicity Connect */
static void console_rx_task_entry(void *param)
{
    char   pc_line[BLE_CMD_MAX_LEN + 8U];
    size_t pc_len = 0U;
    char   log_buf[128];

    (void)param;

    hal_console_log("[SYS] Console 1 ready (send commands via Simplicity Connect BLE or type here; 'TEST MODE ON' for SPI hex proof)");

    while (true) {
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

        vTaskDelay(pdMS_TO_TICKS(CONSOLE_POLL_PERIOD_MS));
    }
}

void esp32_console_start_rx(esp32_console_cmd_cb_t on_cmd_cb)
{
    s_cmd_cb = on_cmd_cb;

    xTaskCreateStatic(console_rx_task_entry,
                      "console_rx_task",
                      CONSOLE_RX_TASK_STACK_BYTES,
                      NULL,
                      CONSOLE_RX_TASK_PRIORITY,
                      s_console_stack,
                      &s_console_tcb);
}
