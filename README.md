# Dual-MCU Smart Shared Laundry Manager — BLE-to-SPI System (V3.0)

Dự án đồ án môn *Giao tiếp và thu thập dữ liệu máy tính* (**thời lượng 2 tuần**, mục tiêu **9–10/10 + Bonus**) — Hệ thống **quản lý 3 máy giặt dùng chung tại KTX/chung cư** theo kiến trúc Dual-MCU (**ESP32-WROOM-32** + **STM32F103C8T6 Bare-metal**) giao tiếp qua **Custom Interrupt-Driven SPI Protocol + Circular Buffer**. Người dùng dùng điện thoại (**Simplicity Connect**) kết nối BLE (`LAUNDRY_BLE`) để xem trạng thái, đặt trước (`BOOK`), hủy đặt (`CANCEL`), bắt đầu/gia hạn (`START`/`EXT`) hoặc xác nhận lấy đồ (`RESET`) cho 3 máy giặt được mô phỏng bằng **3 LED RGB + 3 nút nhấn vật lý + Timer** (và tùy chọn **OLED SSD1306**), kèm **6 lệnh Fault Injection** chứng minh trực tiếp trên **2 cửa sổ Console của cả 2 MCU**.

## Tài liệu chính
- [SPEC.md](SPEC.md) — Đặc tả chuẩn V3.0 (sơ đồ Mermaid kiến trúc + FSM 3 máy giặt, sơ đồ chân Blue Pill, BOM linh kiện, bảng lệnh BLE/SPI, 6 lệnh `TEST`)
- [docs/dev1-esp32-work-guide.md](docs/dev1-esp32-work-guide.md) — Chi tiết công việc, kết quả & flowchart của **Dev 1 (MCU1 — ESP32)**
- [docs/dev2-stm32-work-guide.md](docs/dev2-stm32-work-guide.md) — Chi tiết công việc, kết quả & flowchart của **Dev 2 (MCU2 — STM32 Bare-metal)**
- [docs/dev3-qa-test-work-guide.md](docs/dev3-qa-test-work-guide.md) — Chi tiết công việc, kết quả & flowchart của **Dev 3 (QA / Test Engineer)**
- [docs/uart-a-hardware-communication-protocol.pdf](docs/uart-a-hardware-communication-protocol.pdf) — Tài liệu tham khảo bài báo giao thức phần cứng của giảng viên

## Phân chia quyền sở hữu (Nhóm 3 người)
- **Dev 1 (MCU1 — ESP32):** `shared/*/spi_proto.*`, `shared/*/ble_cmd_parser.*`, `shared/*/master_session.*`, `hal/common/hal_time.h`, `hal/mcu1/*`, `firmware/mcu1_esp32/`
- **Dev 2 (MCU2 — STM32 Bare-metal):** `shared/*/ring_buffer.*`, `shared/*/slave_handler.*`, `shared/*/laundry_ctrl.*`, `hal/mcu2/*`, `firmware/mcu2_stm32/`
- **Dev 3 (QA / Test Engineer):** `tests/host/test_core.c`, `tests/hil/hil_test_runner.py`, kịch bản test BLE/Button/SPI Fault-Injection & báo cáo kiểm thử

## Sơ đồ chân nhanh (Toàn bộ 3.3V, chung GND)
- **SPI (Mode 0, 250 kHz):** ESP32 `18/23/19/5/27` ↔ STM32 `PA5(SCK) / PA7(MOSI) / PA6(MISO) / PA4(CS) / PB0(SLAVE_RDY)`
- **3 Máy giặt trên STM32 (3 LED RGB + 3 Button Pull-Up về GND):**
  - Máy 1: `PA0(R1)`, `PA1(G1)`, `PA2(B1)`, `PA3(BTN1)`
  - Máy 2: `PB12(R2)`, `PB13(G2)`, `PB14(B2)`, `PB15(BTN2)`
  - Máy 3: `PB1(R3)`, `PB10(G3)`, `PB11(B3)`, `PB8(BTN3)`
- **Optional OLED SSD1306 (STM32):** `PB6 (SCL)`, `PB7 (SDA)` (`0x3C`)
- **Dual Console (115200 bps):** ESP32 qua USB-UART0 | STM32 qua `PA9 (USART1_TX)` → USB-TTL

## Build & Nạp nhanh bằng script (`./build.sh`)

Dự án cung cấp sẵn [build.sh](build.sh) tự động dò toolchain (`ESP-IDF`, `arm-none-eabi-gcc`, `STM32_Programmer_CLI` / `openocd` / `st-flash`) để các thành viên build và nạp nhanh trên nhiều máy khác nhau.

```bash
# 0. Kiểm tra toolchain & cổng serial đang kết nối
./build.sh doctor

# 1. MCU1 (ESP32 — ESP-IDF)
./build.sh esp build                       # Build firmware ESP32
./build.sh esp flash /dev/ttyUSB0          # Build & nạp (có thể bỏ cổng để tự dò)
./build.sh esp fm /dev/ttyUSB0             # Nạp + mở serial monitor (Ctrl+] để thoát)
./build.sh esp monitor /dev/ttyUSB0        # Chỉ mở serial monitor
./build.sh esp clean                       # Xóa thư mục build ESP32

# 2. MCU2 (STM32F103C8T6 Bare-metal)
./build.sh stm build                       # Build ra .elf, .bin, .hex + in kích thước Flash/RAM
./build.sh stm flash                       # Build & nạp qua ST-Link SWD
./build.sh stm flash-uart /dev/ttyUSB1 115200  # Nạp qua UART ROM bootloader (gạt BOOT0=1 rồi Reset)
./build.sh stm clean                       # Xóa thư mục build STM32

# 3. Thao tác đồng thời cả 2 MCU
./build.sh all build
./build.sh all clean
```

### Tùy biến đường dẫn toolchain trên máy dev khác (tùy chọn)
Nếu toolchain nằm ở vị trí khác hoặc muốn ép công cụ nạp STM32, truyền thêm biến môi trường trước lệnh:

```bash
IDF_PATH=/path/to/esp-idf ./build.sh esp build
ARM_GCC_BIN=/path/to/gcc-arm-none-eabi/bin ./build.sh stm build
STM32_PRG_PATH=/path/to/stm32cubeprogrammer/bin ./build.sh stm flash
STM32_FLASH_TOOL=openocd ./build.sh stm flash   # Hỗ trợ: cube | openocd | st-flash
ESP_PORT=/dev/ttyUSB0 ./build.sh esp fm
```

Xem đầy đủ tùy chọn bằng `./build.sh help`.

## App Web BLE (iPhone / Android / Laptop — `app/web_ble/index.html`)
Bản giao diện web 1 file duy nhất ([app/web_ble/index.html](app/web_ble/index.html)) dùng Web Bluetooth API, hỗ trợ đầy đủ **đồng bộ 2 chiều (nút bấm STM32 ↔ App)**, điều khiển 2 máy giặt `M1`/`M2`, 6 nút Fault Injection, 4 nút test lỗi, **Test Suite tự động 12 bước** và xuất file log `.txt`:

- **Trên iPhone (iOS):**
  1. Push code lên GitHub và bật **Settings → Pages → Source: GitHub Actions** (1 lần duy nhất).
  2. Tải app miễn phí **Bluefy – Web BLE Browser** trên App Store.
  3. Mở link `https://minhquocnguyenhoang.github.io/dual-mcu-mini-spi-custom/` trong **Bluefy** → bấm **Kết nối LAUNDRY_BLE**.
- **Trên Laptop / Android (Chrome/Edge):**
  - Mở link GitHub Pages trên, hoặc chạy local ngay bằng:
    ```bash
    python3 -m http.server 8080 -d app/web_ble
    # Sau đó mở Chrome truy cập: http://localhost:8080
    ```

## App Android BLE (`app/android_ble/`)
Dự án có kèm ứng dụng Android gốc ([app/android_ble/](app/android_ble/)) kết nối trực tiếp tới `LAUNDRY_BLE` với đầy đủ:
- **Đồng bộ 2 chiều (App ↔ Nút bấm STM32):** Tự động đồng bộ `STAT` mỗi `1.5s` (có thể bật/tắt), nhấn nút vật lý trên STM32 sẽ cập nhật trạng thái/đếm ngược lên điện thoại và ngược lại.
- **Điều khiển đầy đủ 2 máy giặt (`M1`, `M2`):** `BOOK`, `START [5..240s]`, `EXT +10s`, `CANCEL`, `RESET`, `PING`, `STAT`.
- **Bộ test giao thức SPI đầy đủ:** 6 nút Fault Injection (`TEST CRC`, `TEST IDEMP`, `TEST NOISE`, `TEST VER`, `TEST CMD`, `TEST BURST`), test chặn lệnh sai (`BOOK 0/3`, `START 1 2`, `FOO`), gửi lệnh raw tùy ý, nút **Chạy Test Suite tự động (12 bước)** và khung log TX/RX có nút Copy.

**Cách xuất file `.apk` cài lên điện thoại:**
- **Cách 1 (Không cần cài Android Studio/JDK — dùng GitHub Actions):** Push code lên GitHub → vào tab **Actions** → chọn workflow **Build Android BLE Test APK** → tải artifact `laundry-ble-debug-apk` chứa file `laundry-ble-debug.apk`.
- **Cách 2 (Build trực tiếp trên máy có Android Studio / JDK 17 + Android SDK):** Mở thư mục `app/android_ble/` bằng Android Studio rồi chọn *Build → Build APK(s)* (hoặc chạy `gradle -p app/android_ble assembleDebug`), file APK nằm ở `app/android_ble/app/build/outputs/apk/debug/app-debug.apk`.

## Lệnh Build & Test thủ công
```bash
# 1. Host Self-Test (C99 thuần, 0 thư viện ngoài — do Dev 3 triển khai trong tests/)
gcc -std=c99 -Wall -Wextra -Werror \
    -Ishared/include -Ihal/common -Ihal/mcu1 -Ihal/mcu2 \
    tests/host/test_core.c \
    shared/src/ring_buffer.c shared/src/spi_proto.c shared/src/ble_cmd_parser.c \
    shared/src/master_session.c shared/src/slave_handler.c shared/src/laundry_ctrl.c \
    -o build/test_core && ./build/test_core

# 2. MCU1 (ESP32 — ESP-IDF v5.x)
idf.py -C firmware/mcu1_esp32 set-target esp32
idf.py -C firmware/mcu1_esp32 build
idf.py -C firmware/mcu1_esp32 -p /dev/ttyUSB0 flash monitor

# 3. MCU2 (STM32F103C8T6 — Bare-metal arm-none-eabi-gcc)
cmake -S firmware/mcu2_stm32 -B build/stm32 -DCMAKE_TOOLCHAIN_FILE=firmware/mcu2_stm32/cmake/arm-none-eabi.cmake
cmake --build build/stm32
openocd -f interface/stlink.cfg -f target/stm32f1x.cfg -c "program build/stm32/mcu2_stm32.elf verify reset exit"

# 4. Theo dõi log song song 2 MCU (HIL Python — do Dev 3 triển khai)
python3 tests/hil/hil_test_runner.py --esp /dev/ttyUSB0 --stm /dev/ttyUSB1
```
