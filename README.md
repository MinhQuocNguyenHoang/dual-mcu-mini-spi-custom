# Dual-MCU Smart Shared Laundry Manager — BLE-to-SPI System (V3.1 — Nhóm 9)

Dự án đồ án môn *Giao tiếp và thu thập dữ liệu máy tính* (**thời lượng 2 tuần**, mục tiêu **9–10/10 + Bonus**) — Hệ thống **quản lý 2 máy giặt dùng chung tại KTX/chung cư (`M1`, `M2`)** theo kiến trúc Dual-MCU (**ESP32-WROOM-32D** + **STM32F103C8T6 Bare-metal**) giao tiếp qua **Custom Interrupt-Driven SPI Protocol (2 pha + `SLAVE_RDY`) + Circular Buffer**. Người dùng dùng **Web BLE (`./run_app.sh`) / Android BLE / Simplicity Connect** kết nối `LAUNDRY_BLE` để xem trạng thái, đặt trước (`BOOK`), hủy đặt (`CANCEL`), bắt đầu/gia hạn (`START`/`EXT`) hoặc xác nhận lấy đồ (`RESET`) đồng bộ 2 chiều với **2 LED RGB (Common Anode) + 2 nút nhấn vật lý (`SW1=PA8`, `SW2=PB15`) + màn hình OLED SSD1306 (128×64, I2C)**, kèm **6 lệnh Fault Injection (`TEST CRC/IDEMP/NOISE/VER/CMD/BURST`)**, **chuyển nóng `MODE RDY/NORDY`**, và **`TEST FLOOD 775B`** chứng minh vai trò `SLAVE_RDY` trực tiếp trên **Dual Serial Console**.

## Tài liệu chính
- [SPEC.md](SPEC.md) — Đặc tả chuẩn V3.1 (sơ đồ Mermaid kiến trúc + FSM 2 máy giặt, sơ đồ chân, BOM linh kiện, bảng lệnh BLE/SPI, `MODE RDY/NORDY`, `TEST FLOOD`)
- [tests/README.md](tests/README.md) — Hướng dẫn chạy bộ kiểm thử Host C99, Golden-Model Python và HIL 2 MCU
- [docs/dev1-esp32-work-guide.md](docs/dev1-esp32-work-guide.md) — Chi tiết công việc, kết quả & flowchart của **Dev 1 (MCU1 — ESP32)**
- [docs/dev2-stm32-work-guide.md](docs/dev2-stm32-work-guide.md) — Chi tiết công việc, kết quả & flowchart của **Dev 2 (MCU2 — STM32 Bare-metal)**
- [docs/dev3-qa-test-work-guide.md](docs/dev3-qa-test-work-guide.md) — Chi tiết công việc, kết quả & flowchart của **Dev 3 (QA / Test Engineer)**
- [docs/uart-a-hardware-communication-protocol.pdf](docs/uart-a-hardware-communication-protocol.pdf) — Tài liệu tham khảo bài báo giao thức phần cứng của giảng viên

## Phân chia quyền sở hữu (Nhóm 3 người)
- **Dev 1 (MCU1 — ESP32):** `shared/*/spi_proto.*`, `shared/*/ble_cmd_parser.*`, `shared/*/master_session.*`, `hal/common/hal_time.h`, `hal/mcu1/*`, `firmware/mcu1_esp32/`
- **Dev 2 (MCU2 — STM32 Bare-metal):** `shared/*/ring_buffer.*`, `shared/*/slave_handler.*`, `shared/*/laundry_ctrl.*`, `hal/mcu2/*`, `firmware/mcu2_stm32/`
- **Dev 3 (QA / Test Engineer):** `tests/host/test_core.c`, `tests/hil/hil_test_runner.py`, kịch bản test BLE/Button/SPI Fault-Injection & báo cáo kiểm thử

## Sơ đồ chân nhanh (Toàn bộ 3.3V, chung GND)
- **SPI (Mode 0, 250 kHz):** ESP32 `18/23/19/5/17` ↔ STM32 `PA5(SCK) / PA7(MOSI) / PA6(MISO) / PA4(CS) / PB0(SLAVE_RDY)`
- **2 Máy giặt trên STM32 (2 LED RGB Dương chung + 2 Button Pull-Up về GND):**
  - Máy 1 (`M1`): `PB12(R1)`, `PB13(G1)`, `PB14(B1)`, `PA8(SW1)`
  - Máy 2 (`M2`): `PB5(R2)`, `PB8(G2)`, `PB9(B2)`, `PB15(SW2)`
- **OLED SSD1306 (STM32):** `PB6 (SCL)`, `PB7 (SDA)` (`0x3C`) | **Heartbeat LED:** `PB2`
- **Dual Console (115200 bps):** ESP32 qua USB-UART0 | STM32 qua `PA9 (USART1_TX)` → USB-TTL `RXD` (chung `GND`, bỏ `VCC`)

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

## App Web BLE + Live SPI Inspector (`./run_app.sh` — `app/web_ble/`)
Ứng dụng Web BLE ([app/web_ble/index.html](app/web_ble/index.html)) kèm local POSIX serial bridge ([app/web_ble/server.py](app/web_ble/server.py)) chạy bằng **1 lệnh duy nhất**:
```bash
./run_app.sh          # Mở cửa sổ App ở http://localhost:8080 (Ctrl+C tự tắt server & đóng App)
```
Hỗ trợ đầy đủ:
- **2 máy giặt mô phỏng OLED & đồng bộ 2 chiều** (App ↔ Nút bấm `SW1/SW2` & Timer STM32).
- **Chọn 2 Mode hoạt động riêng biệt ngay trên đầu:** `MODE 1: CÓ SLAVE_RDY` vs `MODE 2: KHÔNG SLAVE_RDY (Fixed-Delay 20ms)`.
- **Thực nghiệm đối chứng Full (6 kịch bản):** Ma trận `2×2` (`TEST BURST 10` khi rảnh `0ms` / bận `80ms`) + `TEST FLOOD 25` (`775B >> 128B rx_rb`) chứng minh tốc độ, chống đọc sớm & chống ghi đè tràn buffer.
- **Live SPI Frame Inspector & Dual Serial Console (115200 bps):** Tự động mở UART khi chạy Test, phân tách log rõ từng bài test, tự kiểm chứng `CRC-16`, và tự đóng UART khóa nguyên kết quả khi xong.

- **Trên iPhone (iOS):** Tải **Bluefy – Web BLE Browser** và mở `https://minhquocnguyenhoang.github.io/dual-mcu-mini-spi-custom/`.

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
# 1. Chạy toàn bộ bộ Host C99 + Python Golden-Model Tests (1 lệnh duy nhất)
./tests/scripts/run_all_tests.sh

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
