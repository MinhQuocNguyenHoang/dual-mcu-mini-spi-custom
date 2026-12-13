# Hướng Dẫn Kiểm Thử & Chứng Minh Giao Thức Custom SPI (`tests/`)

Thư mục này cung cấp trọn bộ công cụ **Tính tay (Golden Calculator)**, **Kiểm thử tự động trên PC (Host Test)** và **Kiểm thử trực tiếp trên mạch thật 2 MCU (Hardware-In-The-Loop — HIL)** để chứng minh giao thức nhị phân **Custom SPI 2 pha + Circular Buffer + CRC-16/CCITT-FALSE + Retry + Idempotency** giữa **ESP32-WROOM-32** và **STM32F103C8T6**.

---

## 1. Cấu trúc thư mục `tests/`

```text
tests/
├── README.md                      # Tài liệu hướng dẫn sử dụng chi tiết (file này)
├── host/
│   └── test_wire_calc.c           # Test C99 thuần (1 lệnh gcc): đối chiếu khung Hex tính tay vs code C
├── scripts/
│   ├── run_all_tests.sh           # Script chạy toàn bộ 100 bài kiểm tra trên PC chỉ với 1 lệnh
│   ├── spi_golden_test.py         # Máy tính tay CRC-16 từng bit/byte & chấm chéo ESP32 C <-> STM32 C
│   └── c_bridge.c                 # Cầu nối bus SPI ảo nối trực tiếp code C của ESP32 và STM32
└── hil/
    ├── hil_test_runner.py         # Script chạy MẠCH THẬT: đọc song song 2 cổng USB, tự kiểm chứng CRC
    └── requirements.txt           # Thư viện pyserial cho chế độ mạch thật
```

---

## 2. Cách 1 — Chạy kiểm thử & Tính tay trên PC (Không cần cắm mạch)

Dùng để kiểm tra trước xem dữ liệu đóng khung nhị phân, mã kiểm lỗi `CRC-16/CCITT-FALSE`, trạng thái 2 máy giặt (`M1, M2`) và cơ chế chống lỗi trong code C đã chuẩn 100% hay chưa.

### 2.1. Chạy toàn bộ bộ test tự động (100/100 checks)
```bash
./tests/scripts/run_all_tests.sh
```
- Tự động biên dịch code C của cả **ESP32** (`spi_proto.c`, `ble_cmd_parser.c`, `master_session.c`) và **STM32** (`ring_buffer.c`, `slave_handler.c`, `laundry_ctrl.c`).
- Chạy 16 kịch bản kiểm thử đầy đủ và xuất toàn bộ biên bản log ra `build/spi_golden_test.log`.

### 2.2. Truyền thử lệnh bất kỳ để "tính tay trước" dãy byte Hex & xem log
```bash
python3 tests/scripts/spi_golden_test.py --cmd "TEST MODE ON" "BOOK 1" "BOOK 1" "BTN 1" "EXT 1" "STAT"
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

### 3.1. Chuẩn bị phần cứng & cắm 2 cổng đọc log về máy tính
1. **Nạp firmware ở nhánh `test/dieu-thao-data-transmit` lên cả 2 vi điều khiển:**
   ```bash
   git fetch origin
   git checkout test/dieu-thao-data-transmit

   ./build.sh esp flash
   ./build.sh stm flash
   ```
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

### 3.3. Nhập lệnh vào chế độ Test (Từ Simplicity Connect HOẶC từ bàn phím PC)

Hệ thống hỗ trợ **đồng thời cả 2 cách nhập lệnh**:

#### A. Nhập từ điện thoại qua app Simplicity Connect (BLE)
1. Mở **Simplicity Connect**, quét tìm thiết bị tên **`LAUNDRY_BLE`** và bấm **Connect**.
2. Mở Custom Service `12340001-1234-1234-1234-123456789ABC`:
   - Ở Characteristic **`12340003-...` (Status)**: Bật biểu tượng chuông **Notify** để nhận phản hồi trên điện thoại.
   - Ở Characteristic **`12340002-...` (Command)**: Bấm **Write**, chọn định dạng **ASCII / Text**.
3. Nhập **`TEST MODE ON`** (hoặc `TRACE ON`) rồi bấm Send để bật chế độ in chi tiết từng byte Hex khung SPI + đối chiếu CRC-16.
4. Nhập tiếp các lệnh cần demo: `PING`, `STAT`, `BOOK 1`, `START 2 20`, `TEST CRC`, `TEST IDEMP 2`, `TEST NOISE`, `TEST VER`, `TEST CMD`, `TEST BURST 10`...

#### B. Nhập trực tiếp từ bàn phím PC (ngay tại cửa sổ `hil_test_runner.py`)
- Gõ thẳng bất kỳ lệnh nào ở trên rồi nhấn `Enter`.
- **Đặc biệt:** Gõ **`@demo`** rồi nhấn `Enter` $\rightarrow$ script sẽ **tự động bắn lần lượt 15 bước kiểm thử chuẩn** xuống ESP32 thật, chờ STM32 phản hồi, tự tính tay kiểm tra lại `CRC-16` trên từng khung Hex của cả 2 MCU và lưu toàn bộ bằng chứng vào `build/hil_dual_mcu.log`!

---

## 4. Bảng lệnh & Ý nghĩa chứng minh khi bảo vệ đồ án

### Cấu trúc khung nhị phân Custom SPI (7..39 bytes)
`[SOF = 0xA5 (1B)] [VER_TYPE (1B)] [SEQ (1B)] [CMD (1B)] [LEN (1B)] [PAYLOAD (0..32B)] [CRC_HI (1B)] [CRC_LO (1B)]`
- **Pha 1 (Write — `MOSI`):** Byte đầu là `0xA5`, ESP32 đẩy khung yêu cầu (`VER_TYPE = 0x11`) sang Ring Buffer của STM32 qua ngắt `SPI1_IRQn`.
- **Pha 2 (Read — `MISO`):** Sau khi STM32 xử lý xong và kéo chân `PB0 (SLAVE_RDY) = HIGH`, ESP32 đẩy 16 byte `0xFF` để đọc về khung phản hồi cố định **16 bytes** (`ACK: 0x12` hoặc `NACK: 0x13`, các byte dư đệm `0xFF`).

### Bảng lệnh sử dụng khi Demo

| Lệnh nhập (BLE / PC) | Mục đích & Kết quả chứng minh trên Log 2 MCU |
| :--- | :--- |
| `TEST MODE ON` | Bật chế độ in toàn bộ mảng byte Hex thô (`MOSI`/`MISO`) + giải mã từng trường + đối chiếu `CRC-16` |
| `TEST MODE OFF` | Tắt in chi tiết Hex, quay về chế độ log ngắn gọn thông thường |
| `HELP` | Hiển thị danh sách tóm tắt các lệnh ngay trên Console |
| `PING` | Kiểm tra giao dịch SPI 2 pha cơ bản (`REQ 0x01` $\rightarrow$ STM32 trả `ACK 0x55`) |
| `STAT` | Đọc trạng thái & giây còn lại của 2 máy (`M1`, `M2`) + bộ đếm gói `OK/ERR` trên STM32 |
| `BOOK 1` *(gửi 2 lần)* | Lần 1: `M1 -> BOOKED(30s)` (LED Vàng). Lần 2 (`SEQ` mới): STM32 trả `NACK(ERR_BUSY)`, ESP32 **không Retry** |
| `START 1 20` / `EXT 1` | Bắt đầu giặt Máy 1 trong `20s` (LED Xanh dương, OLED quay) / Gia hạn thêm `+10s` |
| `CANCEL 1` / `RESET 1` | Hủy đặt chỗ (`BOOKED -> IDLE`) / Đưa máy giặt về `IDLE` |
| **`TEST CRC`** | ESP32 cố tình lật 1 bit cuối của `CRC-16` ở lần gửi 1 $\rightarrow$ STM32 bắt được `BAD_CRC!`, trả `NACK(ERR_CRC)` $\rightarrow$ ESP32 tự động **Retry lần 2 giữ nguyên `SEQ`** với CRC đúng $\rightarrow$ Thành công (`ACK`) |
| **`TEST IDEMP 2`** | ESP32 đặt chỗ `BOOK 2` thành công rồi **gửi lặp lại y hệt gói cùng `SEQ` lần 2** $\rightarrow$ STM32 phát hiện `DUP SEQ`, trả lại **`ACK` từ Cache** (không báo nhầm `ERR_BUSY`!) |
| **`TEST NOISE`** | ESP32 chèn 4 byte nhiễu `00 FF 12 34` trước `0xA5` $\rightarrow$ FSM trên STM32 tự bỏ qua rác (`RESYNC(+4B)`) và bắt đúng `SOF=0xA5` |
| **`TEST VER`** | Gửi khung sai phiên bản (`VER=2`, `0x21`) $\rightarrow$ STM32 trả `NACK(ERR_UNSUPPORTED_VER)`, ESP32 không Retry |
| **`TEST CMD`** | Gửi mã lệnh không tồn tại (`CMD=0x7F`) $\rightarrow$ STM32 trả `NACK(ERR_UNKNOWN_CMD)`, ESP32 không Retry |
| **`TEST BURST 20`** | Bắn liên tiếp 20 gói SPI tốc độ cao kiểm tra chịu tải Ngắt + Circular Buffer và đo `RTT min/avg/max` |
