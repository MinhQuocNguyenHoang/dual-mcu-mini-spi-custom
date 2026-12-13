#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_system.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "ble_cmd_parser.h"
#include "ble_gatt_svc.h"
#include "esp32_console.h"
#include "esp32_spi_hal.h"
#include "hal_console.h"
#include "hal_time.h"
#include "master_session.h"

#define EVT_BIT_BLE_CMD             (1U << 0)
#define EVT_BIT_SPI_DONE            (1U << 1)
#define EVT_BIT_SLAVE_RDY           (1U << 2)

#define APP_MASTER_TASK_STACK_BYTES (4096U)
#define APP_MASTER_TASK_PRIORITY    (6U)
#define APP_MASTER_WAIT_PERIOD_MS   (20U)
#define APP_BLE_QUEUE_DEPTH         (MASTER_CMD_QUEUE_DEPTH)

typedef struct {
    uint8_t data[BLE_CMD_MAX_LEN + 1U];
    size_t  len;
} ble_raw_msg_t;

/* Statically allocated task and IPC queue (no runtime heap allocation) */
static StackType_t      s_master_stack[APP_MASTER_TASK_STACK_BYTES];
static StaticTask_t     s_master_tcb;
static TaskHandle_t     s_master_task = NULL;

static uint8_t          s_ble_q_storage[APP_BLE_QUEUE_DEPTH * sizeof(ble_raw_msg_t)];
static StaticQueue_t    s_ble_q_struct;
static QueueHandle_t    s_ble_queue = NULL;

static master_session_t s_master_ctx;

/* Runs in NimBLE host task; push raw command to static queue without blocking */
static void on_ble_cmd_received(const uint8_t *data, size_t len)
{
    ble_raw_msg_t msg;
    char log_line[96];

    if ((s_ble_queue == NULL) || (s_master_task == NULL)) {
        return;
    }

    memset(&msg, 0, sizeof(msg));
    if (len > sizeof(msg.data)) {
        len = sizeof(msg.data);
    }
    if ((data != NULL) && (len > 0U)) {
        memcpy(msg.data, data, len);
    }
    msg.len = len;

    if (xQueueSend(s_ble_queue, &msg, 0) == pdTRUE) {
        xTaskNotify(s_master_task, EVT_BIT_BLE_CMD, eSetBits);
    } else {
        snprintf(log_line, sizeof(log_line),
                 "[%lums][WARN]   BUSY (BLE queue full)",
                 (unsigned long)hal_time_get_ms());
        hal_console_log(log_line);
    }
}

/* Single task owning master_session and VSPI driver (avoids SPI mutex/locking) */
static void app_master_task_entry(void *param)
{
    uint32_t notify_bits = 0U;
    ble_raw_msg_t rx_msg;
    char log_line[128];

    (void)param;

    esp_task_wdt_add(NULL);

    snprintf(log_line, sizeof(log_line),
             "[%lums][SYS] MCU1 ready | FreeHeap=%lu B | StackFree=%lu B",
             (unsigned long)hal_time_get_ms(),
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    hal_console_log(log_line);

    while (true) {
        /* Wake on BLE/SPI/SLAVE_RDY events or every 20 ms to check FSM timeouts */
        xTaskNotifyWait(0U, 0xFFFFFFFFU, &notify_bits, pdMS_TO_TICKS(APP_MASTER_WAIT_PERIOD_MS));

        while (xQueueReceive(s_ble_queue, &rx_msg, 0) == pdTRUE) {
            master_session_enqueue_ble_raw(&s_master_ctx, rx_msg.data, rx_msg.len);
        }

        /* Keep stepping FSM until it settles in a waiting or idle state */
        master_state_t prev;
        do {
            prev = s_master_ctx.state;
            master_session_step(&s_master_ctx);
        } while (s_master_ctx.state != prev);

        esp_task_wdt_reset();
    }
}

void app_main(void)
{
    esp32_console_init();
    hal_console_log("[0ms][SYS] Booting Dual-MCU Smart Shared Laundry (MCU1 - ESP32)...");

    if (master_session_init(&s_master_ctx) != MASTER_OK) {
        hal_console_log("[0ms][ERROR] master_session_init failed");
        return;
    }

    s_ble_queue = xQueueCreateStatic(APP_BLE_QUEUE_DEPTH,
                                     sizeof(ble_raw_msg_t),
                                     s_ble_q_storage,
                                     &s_ble_q_struct);
    if (s_ble_queue == NULL) {
        hal_console_log("[0ms][ERROR] xQueueCreateStatic failed");
        return;
    }

    s_master_task = xTaskCreateStatic(app_master_task_entry,
                                      "app_master_task",
                                      APP_MASTER_TASK_STACK_BYTES,
                                      NULL,
                                      APP_MASTER_TASK_PRIORITY,
                                      s_master_stack,
                                      &s_master_tcb);
    if (s_master_task == NULL) {
        hal_console_log("[0ms][ERROR] xTaskCreateStatic failed");
        return;
    }

    if (!esp32_spi_hal_init(s_master_task, EVT_BIT_SPI_DONE, EVT_BIT_SLAVE_RDY)) {
        hal_console_log("[0ms][ERROR] esp32_spi_hal_init failed");
        return;
    }

    if (!ble_gatt_svc_init(on_ble_cmd_received)) {
        hal_console_log("[0ms][ERROR] ble_gatt_svc_init failed");
        return;
    }

    esp32_console_start_rx(on_ble_cmd_received);
}
