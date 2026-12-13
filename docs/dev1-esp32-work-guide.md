# Hướng Dẫn & Phạm Vi Công Việc — Dev 1 (MCU1: ESP32-WROOM-32)

**Dự án:** Dual-MCU Smart Shared Laundry Manager — 3 Máy Giặt KTX/Chung Cư (V3.0)  
**Vai trò:** Phụ trách toàn bộ phía **MCU1 (ESP32-WROOM-32, ESP-IDF v5.x)** và **lõi giao thức Custom SPI dùng chung cho cả 2 MCU**.

---

## 1. Phạm vi file sở hữu

| Nhóm | Đường dẫn file | Vai trò |
| :--- | :--- | :--- |
| **Shared Core (dùng chung 2 MCU)** | `shared/include/spi_proto.h`, `shared/src/spi_proto.c` | Định nghĩa khung nhị phân SPI V3.0, `CRC-16/CCITT-FALSE`, Encoder, FSM Decoder, 7 mã lệnh máy giặt |
| **Shared Core (MCU1)** | `shared/include/ble_cmd_parser.h`, `shared/src/ble_cmd_parser.c` | Phân tích chuỗi UTF-8 từ BLE thành 7 lệnh máy giặt & 6 lệnh `TEST` |
| **Shared Core (MCU1)** | `shared/include/master_session.h`, `shared/src/master_session.c` | Hàng đợi tĩnh 4 lệnh, FSM 2 pha Write/Read, Retry có chọn lọc, Fault Injection, định dạng log Console |
| **HAL Interfaces** | `hal/common/hal_time.h`, `hal/mcu1/hal_spi_master.h`, `hal/mcu1/hal_console.h`, `hal/mcu1/hal_ble_notify.h` | 4 hợp đồng trừu tượng phần cứng cho MCU1 |
| **ESP32 Firmware** | `firmware/mcu1_esp32/main/app_main.c` | Khởi động hệ thống, `StaticTask`, `StaticQueue`, FreeRTOS Task Notification, TWDT 5s |
| **ESP32 Firmware** | `firmware/mcu1_esp32/main/ble_gatt_svc.h/.c` | NimBLE Peripheral `LAUNDRY_BLE`, Custom GATT Service (Command + Status), spinlock bảo vệ biến chia sẻ |
| **ESP32 Firmware** | `firmware/mcu1_esp32/main/esp32_spi_hal.h/.c` | VSPI Master Mode 0 (`250 kHz`), `CS` thủ công (`GPIO5`, trễ `60 us`), EXTI `SLAVE_RDY` (`GPIO17`), TX/RX Circular Buffer + DMA |
| **ESP32 Firmware** | `firmware/mcu1_esp32/main/esp32_console.h/.c` | PC Serial Console 1 (`USB-UART0`, `115200 bps`, tắt buffer `stdout`) và `hal_time_get_ms()` |

---

## 2. Chi tiết công việc: Làm gì & Làm như thế nào?

### 2.1. Lõi Custom Binary SPI Protocol (`spi_proto`)
- **Cấu trúc khung thống nhất:** `[SOF=0xA5] [VER_TYPE] [SEQ] [CMD] [LEN] [PAYLOAD...] [CRC16_HI] [CRC16_LO]`.
- **`CRC-16/CCITT-FALSE`:** Đa thức `0x1021`, khởi tạo `0xFFFF`, kiểm chứng vector chuẩn `"123456789" -> 0x29B1`, cài đặt bitwise tiết kiệm Flash cho STM32.
- **FSM giải mã từng byte (`spi_parser_feed_byte`):** Bỏ qua byte rác/rảnh (`0x00`, `0xFF`) cho tới khi gặp `0xA5`, chặn sớm `VER != 0x01` hoặc `LEN > 32`, đối chiếu CRC Big-Endian ở 2 byte cuối rồi tự reset về `WAIT_SOF`.
- **7 mã lệnh V3.0 (3 máy giặt):** `0x01 PING`, `0x02 GET_STAT`, `0x03 BOOK`, `0x04 CANCEL`, `0x05 START`, `0x06 EXTEND`, `0x07 RESET` (mọi `ACK`/`NACK` có payload `<= 8 bytes` → tổng khung `<= 15B <= 16B`).

### 2.2. Bộ phân tích lệnh BLE (`ble_cmd_parser`)
- Nhận trực tiếp mảng byte thô `(const uint8_t *data, size_t len)` không giả định `'\0'`, cắt khoảng trắng/`\r\n`, chuyển in hoa, tối đa `32 bytes`.
- **7 lệnh nghiệp vụ:**
  - `PING`
  - `STAT` (xem trạng thái & giây còn lại của cả 3 máy `M1`, `M2`, `M3`)
  - `BOOK <1..3>` (đặt trước máy trống)
  - `CANCEL <1..3>` (hủy đặt chỗ)
  - `START <1..3> [5..240]` (bắt đầu giặt từ xa, bỏ trống mặc định `15s`)
  - `EXT <1..3>` (cộng thêm `+10s` cho máy đang giặt)
  - `RESET <1..3>` (xác nhận lấy đồ / đưa máy về `IDLE`)
- **6 lệnh tiêm lỗi (`TEST ...`):** `TEST CRC`, `TEST IDEMP [1..3]`, `TEST NOISE`, `TEST VER`, `TEST CMD`, `TEST BURST [1..50]`.

### 2.3. Phiên giao dịch SPI Master & Fault Injection (`master_session`)
- **Hàng đợi lệnh tĩnh 4 phần tử:** Đầy hàng đợi thì báo `[WARN] BUSY`, không mất lệnh đang xếp hàng.
- **Retry có chọn lọc (tối đa 2 lần, giữ nguyên `SEQ`):**
  - Tự retry khi gặp Timeout (`300 ms`), `BAD_SOF`/`BAD_FRAME`, hoặc **`NACK(ERR_CRC)`**.
  - **Không retry** các lỗi nghiệp vụ/logic như `NACK(ERR_BUSY)` (máy giặt đã có người đặt/đang chạy), `ERR_EXEC_FAILED`, `ERR_UNKNOWN_CMD`, `ERR_UNSUPPORTED_VER`, `ERR_OUT_OF_RANGE`.
- **6 kịch bản tiêm lỗi trực tiếp từ điện thoại:**
  - `TEST CRC`: đảo 1 bit CRC ở lần gửi 0 → STM32 trả `NACK(ERR_CRC)` → ESP32 tự khôi phục CRC và Retry cùng `SEQ`.
  - `TEST IDEMP [1..3]`: gửi `BOOK <id>` thành công rồi cố tình gửi trùng đúng khung `SEQ` cũ lần 2 → chứng minh STM32 trả ACK cache (không báo nhầm `ERR_BUSY`).
  - `TEST NOISE`: chèn 4 byte nhiễu `{0x00, 0xFF, 0x12, 0x34}` trước khung `PING` hợp lệ.
  - `TEST VER` / `TEST CMD`: gửi sai `VER=0x02` / mã lệnh lạ `CMD=0x7F`.
  - `TEST BURST [N]`: bắn liên tiếp `N` gói `PING`, thống kê `OK/FAIL` và `RTT min/avg/max`.

### 2.4. Firmware ESP32 (`ble_gatt_svc`, `esp32_spi_hal`, `esp32_console`, `app_main`)
- **NimBLE Peripheral:** Tên `LAUNDRY_BLE`, tự quảng bá lại ngay khi ngắt kết nối, spinlock `portMUX_TYPE` bảo vệ trạng thái giữa `nimble_host_task` và `app_master_task`.
- **VSPI Master Non-blocking:** `spi_device_queue_trans()` + `post_cb` + `spi_device_get_trans_result()`, dùng TX/RX Circular Buffer tĩnh (`128 B`) + mảng `DMA_ATTR` (`48 B`), `CS = GPIO5` giữ trễ `60 us`, `SLAVE_RDY = GPIO17` Pull-Down + EXTI cạnh lên.
- **Single-Owner Task:** Chỉ `app_master_task` (cấp phát tĩnh, stack `4096 B`, prio `6`, TWDT `5s`) sở hữu `master_session` & SPI Driver.

---

## 3. Lưu đồ thiết kế (Mermaid Flowcharts)

### 3.1. Luồng xử lý BLE → FreeRTOS → SPI Master → Console

```mermaid
flowchart TD
    A["Phone writes BLE Command\n(Simplicity Connect -> LAUNDRY_BLE)"] --> B["ble_gatt_cmd_access_cb\n(nimble_host_task)"]
    B --> C["on_ble_cmd_received\nxQueueSend StaticQueue + xTaskNotify"]
    C --> D["app_master_task wakes up\n(or 20ms timeout tick)"]
    D --> E["master_session_enqueue_ble_raw\nble_cmd_parse(data, len)"]
    E -->|"Parse Error"| F["Log [ERROR] BLE_PARSE\n+ BLE Notify error"]
    E -->|"Queue Full"| G["Log [WARN] BUSY\n+ BLE Notify BUSY"]
    E -->|"OK"| H["Push to cmd_queue[4]"]
    H --> I["master_session_step()\n2-Phase SPI FSM"]
    I --> J["esp32_spi_hal\nTX/RX RingBuffer + DMA + VSPI"]
    J -->|"ISR post_cb / EXTI SLAVE_RDY"| D
    I -->|"ACK / NACK / Error"| K["hal_console_log (USB-UART0)\n+ hal_ble_notify_status"]
```

### 3.2. Máy trạng thái SPI Master (`master_session_step`) & Retry có chọn lọc

```mermaid
flowchart TD
    IDLE["MASTER_ST_IDLE"] -->|"q_count > 0"| START["Pop cmd, assign SEQ++\nbuild_tx_frame() (apply TEST if any)\nCS=LOW (60us) + start_write()"]
    START -->|"HAL_SPI_OK"| WTX["MASTER_ST_WAIT_TX_DONE"]
    START -->|"SPI Start Fail"| RETRY["handle_retry_or_fail()"]

    WTX -->|"poll_done == true"| WTX_OK["CS=HIGH\nphase_start = now"] --> WRDY["MASTER_ST_WAIT_SLAVE_RDY"]
    WTX -->|"elapsed >= 50ms"| WTX_TO["CS=HIGH\nTX_TIMEOUT"] --> RETRY

    WRDY -->|"SLAVE_RDY == HIGH"| SRD["reset_rx_buf()\nCS=LOW (60us) + start_read(16B)"] --> WRX["MASTER_ST_WAIT_RX_DONE"]
    WRDY -->|"elapsed >= 300ms"| WRDY_TO["TIMEOUT"] --> RETRY

    WRX -->|"elapsed >= 50ms"| WRX_TO["CS=HIGH\nRX_TIMEOUT"] --> RETRY
    WRX -->|"poll_done == true"| CHK["CS=HIGH\nCheck RX[0]==0xA5 + CRC16 + SEQ"]
    CHK -->|"Bad SOF / CRC / SEQ"| RETRY
    CHK -->|"Valid NACK (ERR_CRC)"| RETRY
    CHK -->|"Valid NACK (BUSY/VER/CMD/RANGE)"| LOGERR["Log [ERROR] NACK\n(No retry)"] --> IDLE
    CHK -->|"Valid ACK"| DONE["Log [RESULT]/[STAT] + BLE Notify\n(Next pass if TEST_IDEMP / TEST_BURST)"] --> IDLE

    RETRY -->|"retry_count < 2"| RESEND["Restore CRC if TEST_CRC\nKeep same SEQ\nCS=LOW + start_write()"] --> WTX
    RETRY -->|"retry_count == 2"| FAIL["Log [ERROR] + BLE Notify"] --> IDLE
```

---

## 4. Kết quả đạt được & Tiêu chí nghiệm thu (Deliverables)

### Tiêu chí hoàn thành của Dev 1
- [x] Hoàn thiện toàn bộ code C99 và ESP-IDF của MCU1 theo SPEC V3.0 (0 warning với `-Wall -Wextra -Werror -Wshadow -Wconversion`, pass toàn bộ host self-test).
- [x] Điện thoại quét thấy thiết bị `LAUNDRY_BLE`, gửi được đủ 7 lệnh quản lý 3 máy giặt + 6 lệnh `TEST`, tự quảng bá lại khi ngắt kết nối.
- [ ] Build & nạp thực tế `idf.py build flash monitor` ngay sau khi nhận file `ring_buffer.h/.c` từ Dev 2.

### Ví dụ kết quả đầu ra mong đợi trên Console 1 (ESP32)
```text
[0ms][SYS] Booting Dual-MCU Smart Shared Laundry (MCU1 - ESP32)...
[140ms][BLE] ADV_START name=LAUNDRY_BLE
[4800ms][BLE] CONNECTED handle=0
[6100ms][TX_REQ] SEQ=0 CMD=STAT LEN=0
[6106ms][STAT]   SEQ=0 M1=IDLE(0s) M2=IDLE(0s) M3=IDLE(0s) OK=1 ERR=0 RTT=6ms
[8200ms][TX_REQ] SEQ=1 CMD=BOOK LEN=1
[8205ms][RESULT] SEQ=1 CMD=BOOK STATUS=ACK M1=BOOKED(30s) RTT=5ms
[10300ms][TX_REQ] SEQ=2 CMD=BOOK LEN=1
[10305ms][ERROR]  SEQ=2 CMD=0x03 STATUS=NACK REASON=ERR_BUSY
[14500ms][TX_REQ] SEQ=3 CMD=BOOK LEN=1 [TEST]
[14505ms][TEST_IDEMP] pass 1/2 SEQ=3 M2=BOOKED(30s) -> resending duplicate SEQ
[14511ms][TEST_IDEMP] pass 2/2 SEQ=3 M2=BOOKED(30s) (cached ACK verified) RTT=6ms
[18000ms][TEST_BURST] 20/20 OK FAIL=0 | RTT min=5ms avg=6ms max=8ms
```
