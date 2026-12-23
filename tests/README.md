# Hướng Dẫn Kiểm Thử & Chứng Minh Giao Thức Custom SPI (`tests/`)

Thư mục này cung cấp trọn bộ công cụ **Tính tay (Golden Calculator)**, **Kiểm thử tự động trên PC (Host Test)** và **Kiểm thử trực tiếp trên mạch thật 2 MCU (Hardware-In-The-Loop — HIL)** để chứng minh giao thức nhị phân **Custom SPI 2 pha + Circular Buffer + CRC-16/CCITT-FALSE + Retry + Idempotency** giữa **ESP32-WROOM-32** và **STM32F103C8T6** trên nhánh **`main`**.

---

## 1. Cấu trúc thư mục `tests/`

```text
tests/
├── README.md                      # Tài liệu hướng dẫn sử dụng chi tiết (file này)
├── host/
│   ├── test_core.c                # Unit test C99 thuần cho 6 module lõi (ring_buffer, spi_proto, ...)
│   └── test_wire_calc.c           # Test C99 thuần: đối chiếu khung Hex tính tay vs master_session.c
├── scripts/
│   ├── run_all_tests.sh           # Script chạy toàn bộ host tests trên PC chỉ với 1 lệnh
│   ├── spi_golden_test.py         # Máy tính tay CRC-16 từng bit/byte & chấm chéo ESP32 C <-> STM32 C
│   └── c_bridge.c                 # Cầu nối bus SPI ảo nối trực tiếp code C của ESP32 và STM32
└── hil/
    ├── hil_test_runner.py         # Script chạy MẠCH THẬT: đọc song song 2 cổng USB, tự kiểm chứng CRC
    └── requirements.txt           # Thư viện pyserial cho chế độ mạch thật
```

---

## 2. Cách 1 — Chạy kiểm thử & Tính tay trên PC (Không cần cắm mạch)

Dùng để kiểm tra trước xem dữ liệu đóng khung nhị phân, mã kiểm lỗi `CRC-16/CCITT-FALSE`, trạng thái 2 máy giặt (`M1, M2`) và cơ chế chống lỗi trong code C đã chuẩn 100% hay chưa.

### 2.1. Chạy toàn bộ bộ test tự động trên PC
```bash
./tests/scripts/run_all_tests.sh
```
- Biên dịch và chạy **`test_wire_calc.c`** + **`test_core.c`** bằng `gcc -std=c99 -Wall -Wextra -Werror -Wshadow -Wconversion`.
- Biên dịch code C của cả **ESP32** (`spi_proto.c`, `ble_cmd_parser.c`, `master_session.c`) và **STM32** (`ring_buffer.c`, `slave_handler.c`, `laundry_ctrl.c`) qua `c_bridge.c`.
- Chạy kịch bản kiểm thử chéo 2 MCU (`TC-03` .. `TC-16`) và xuất toàn bộ biên bản log ra `build/spi_golden_test.log`.

### 2.2. Truyền thử lệnh bất kỳ để "tính tay trước" dãy byte Hex & xem log
```bash
python3 tests/scripts/spi_golden_test.py --cmd "PING" "BOOK 1" "BOOK 1" "BTN 1" "EXT 1" "STAT"
```
*(Hỗ trợ cả lệnh mô phỏng phần cứng trên PC: `BTN 1`, `BTN 2`, `WAIT <giây>`, `MISO_OFF`, `MISO_ON`).*

### 2.3. Tính tay CRC-16 chi tiết từng bit (8 bit/byte) cho chuỗi Hex bất kỳ
```bash
# Nhập Header + Payload (chưa có CRC) -> tự động tính từng bước dịch bit và ghép ra khung hoàn chỉnh:
python3 tests/scripts/spi_golden_test.py --hex "A5 11 00 03 01 01" --bitwise
```

### 2.4. Chế độ gõ lệnh tương tác giả lập trên PC
```bash
python3 tests/scripts/spi_golden_test.py -i
```

---

## 3. Cách 2 — Test & Chứng minh Custom SPI trên MẠCH THẬT (ESP32 + STM32)

### 3.1. Chuẩn bị phần cứng & nạp firmware nhánh `main`
1. **Nạp firmware ở nhánh `main` lên cả 2 vi điều khiển:**
   ```bash
   ./build.sh esp flash
   ./build.sh stm flash
   ```
   *(Lưu ý chân `SLAVE_RDY`: ESP32 `GPIO17` ↔ STM32 `PB0`; nút bấm `SW1=PA8`, `SW2=PB15`).*
2. **Cắm 2 cổng USB vào máy tính để xem song song 2 log:**
   - **Cổng 1 (`--esp`, `115200 bps`):** Cáp USB cắm trực tiếp vào **ESP32**.
   - **Cổng 2 (`--stm`, `115200 bps`):** Mạch **USB-TTL (mức 3.3V)** nối vào **STM32**:
     - Chân **`PA9`** (`USART1_TX` trên STM32) $\longrightarrow$ chân **`RXD`** trên USB-TTL.
     - Chân **`GND`** (trên STM32) $\longrightarrow$ chân **`GND`** trên USB-TTL.
     *(Không cần nối chân VCC của USB-TTL vì bo mạch đã lấy nguồn chung từ USB ESP32).*

### 3.2. Mở cửa sổ giám sát song song 2 MCU trên PC
```bash
# Cài đặt pyserial (chỉ cần chạy 1 lần đầu)
pip install -r tests/hil/requirements.txt

# Trên Linux:
python3 tests/hil/hil_test_runner.py --esp /dev/ttyUSB0 --stm /dev/ttyUSB1 --log build/hil_dual_mcu.log

# Trên Windows (xem tên cổng COM trong Device Manager):
python3 tests/hil/hil_test_runner.py --esp COM3 --stm COM4 --log build/hil_dual_mcu.log
```
*(Nếu không truyền `--esp` và `--stm`, script sẽ tự động quét các cổng USB đang cắm).*

Trên nhánh `main`, cả ESP32 và STM32 **luôn tự động in chi tiết khung Hex** (`[SPI_TX]`, `[SPI_RX]`, `[TX_ACK]`, `[TX_NACK]`, `[IDEMP_CACHE]`). Script `hil_test_runner.py` sẽ tự động bắt mọi khung Hex từ cả 2 cổng, tính lại `CRC-16/CCITT-FALSE` trên PC và in dòng `[PC-CALC]` ngay bên dưới. Tại cửa sổ terminal có thể gõ:
- `mark <ghi chú>` để chèn mốc phân đoạn vào file log khi chuyển bài test,
- `summary` để xem thống kê số khung đã kiểm chứng CRC,
- `q` để thoát.

### 3.3. Gửi lệnh điều khiển qua BLE (Web BLE / Android BLE / Simplicity Connect)
- **Qua Web BLE (`./run_app.sh` → `app/web_ble/index.html`):** Chạy `./run_app.sh` trên laptop (Chrome/Edge/Brave), kết nối `LAUNDRY_BLE`. App tích hợp sẵn **2 máy giặt mô phỏng OLED đồng bộ 2 chiều**, **chọn 2 Mode (`CÓ SLAVE_RDY` / `KHÔNG SLAVE_RDY`)**, **Thực nghiệm đối chứng Full (6 kịch bản: 2×2 Burst + Flood 775B)**, **Test Suite 12 bước**, và **Live SPI Frame Inspector + Dual-MCU Serial Console tự động mở/khóa log theo bài test**.
- **Qua Android BLE (`app/android_ble/`):** Cài APK và kết nối `LAUNDRY_BLE`.
- **Qua Simplicity Connect:**
  1. Quét tìm thiết bị tên **`LAUNDRY_BLE`** và bấm **Connect**.
  2. Mở Custom Service `12340001-1234-1234-1234-123456789ABC`:
     - Ở Characteristic **`12340003-...` (Status)**: Bật biểu tượng chuông **Notify** để nhận phản hồi trên điện thoại.
     - Ở Characteristic **`12340002-...` (Command)**: Bấm **Write**, chọn định dạng **ASCII / Text**.
  3. Gửi lần lượt các lệnh: `PING`, `STAT`, `BOOK 1`, `START 2 20`, `EXT 1`, `CANCEL 1`, `RESET 1`, `TEST CRC`, `TEST IDEMP 2`, `TEST NOISE`, `TEST VER`, `TEST CMD`, `TEST BURST 10`.

---

## 4. Bảng lệnh & Ý nghĩa chứng minh khi bảo vệ đồ án

### Cấu trúc khung nhị phân Custom SPI (7..39 bytes)
`[SOF = 0xA5 (1B)] [VER_TYPE (1B)] [SEQ (1B)] [CMD (1B)] [LEN (1B)] [PAYLOAD (0..32B)] [CRC_HI (1B)] [CRC_LO (1B)]`
- **Pha 1 (Write — `MOSI`):** Byte đầu là `0xA5`, ESP32 đẩy khung yêu cầu (`VER_TYPE = 0x11`) sang Ring Buffer của STM32 qua ngắt `SPI1_IRQn`.
- **Pha 2 (Read — `MISO`):** Sau khi STM32 xử lý xong và kéo chân `PB0 (SLAVE_RDY) = HIGH`, ESP32 đẩy 16 byte `0xFF` để đọc về khung phản hồi cố định **16 bytes** (`ACK: 0x12` hoặc `NACK: 0x13`, các byte dư đệm `0xFF`).

### Bảng lệnh sử dụng khi Demo

| Lệnh nhập (BLE) | Mục đích & Kết quả chứng minh trên Log 2 MCU |
| :--- | :--- |
| `PING` | Kiểm tra giao dịch SPI 2 pha cơ bản (`REQ 0x01` $\rightarrow$ STM32 trả `ACK 0x55`) |
| `STAT` | Đọc trạng thái & giây còn lại của 2 máy (`M1`, `M2`) + bộ đếm gói `OK/ERR` trên STM32 |
| `BOOK 1` *(gửi 2 lần)* | Lần 1: `M1 -> BOOKED(30s)` (LED Đỏ). Lần 2 (`SEQ` mới): STM32 trả `NACK(ERR_BUSY)`, ESP32 **không Retry** |
| `START 1 20` / `EXT 1` | Bắt đầu giặt Máy 1 trong `20s` (LED Xanh dương, OLED quay) / Gia hạn thêm `+10s` |
| `CANCEL 1` / `RESET 1` | Hủy đặt chỗ (`BOOKED -> IDLE`) / Đưa máy giặt về `IDLE` |
| **`TEST CRC`** | ESP32 cố tình lật 1 bit cuối của `CRC-16` ở lần gửi 1 $\rightarrow$ STM32 bắt được `ERR_CRC`, trả `NACK(ERR_CRC)` $\rightarrow$ ESP32 tự động **Retry lần 2 giữ nguyên `SEQ`** với CRC đúng $\rightarrow$ Thành công (`ACK`) |
| **`TEST IDEMP 2`** | ESP32 đặt chỗ `BOOK 2` thành công rồi **gửi lặp lại y hệt gói cùng `SEQ` lần 2** $\rightarrow$ STM32 phát hiện `DUP SEQ`, trả lại **`ACK` từ Cache** (không báo nhầm `ERR_BUSY`!) |
| **`TEST NOISE`** | ESP32 chèn 4 byte nhiễu `00 FF 12 34` trước `0xA5` $\rightarrow$ FSM trên STM32 tự bỏ qua rác (`RESYNC skipped=4B`) và bắt đúng `SOF=0xA5` |
| **`TEST VER`** | Gửi khung sai phiên bản (`VER=2`, `0x21`) $\rightarrow$ STM32 trả `NACK(ERR_UNSUPPORTED_VER)`, ESP32 không Retry |
| **`TEST CMD`** | Gửi mã lệnh không tồn tại (`CMD=0x7F`) $\rightarrow$ STM32 trả `NACK(ERR_UNKNOWN_CMD)`, ESP32 không Retry |
| **`TEST BURST 20`** | Bắn liên tiếp 20 gói `PING` (`7B`/gói) kiểm tra tải Ngắt + Circular Buffer và đo `RTT min/avg/max` |
| **`MODE RDY [0..200]`** | Bật chế độ bắt tay phần cứng `SLAVE_RDY` (`PB0 → GPIO17`) + tùy chọn giả lập STM32 bận `0..200 ms` (mặc định `0 ms`) |
| **`MODE NORDY [0..200]`** | Tắt `SLAVE_RDY`, chuyển sang **Fixed-Delay cố định `20 ms`** (mặc định `0 ms` chạy bình thường nhưng chậm `~24 ms`; đặt `80 ms` sẽ bị đọc sớm rớt gói) |
| **`TEST FLOOD [1..50]`** | Đẩy liên tiếp `N` khung lớn `CMD_ECHO` (`31B`/khung, mặc định `25 × 31B = 775B >> 128B rx_rb`): `MODE NORDY 80` gây **tràn buffer `OVF` & ghi đè (`0/25`)**, còn `MODE RDY 80` đạt **`25/25 OK`, `OVF = 0B`** |
