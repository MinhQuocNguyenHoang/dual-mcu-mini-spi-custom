# Spec: Dual-MCU Smart Shared Laundry Manager — BLE-to-SPI System (V3.1)

## 1. Objective
Thiết kế và xây dựng hệ thống **Dual-MCU quản lý 2 máy giặt dùng chung tại ký túc xá / chung cư** qua **BLE → Custom SPI Protocol** cho đồ án môn *Giao tiếp và thu thập dữ liệu máy tính* (**thời lượng 2 tuần**, mục tiêu điểm **9–10/10 + Bonus**):

- **Bối cảnh ứng dụng thực tiễn (Bonus):** Thay vì phải xuống tận phòng giặt để kiểm tra máy trống, sinh viên/cư dân mở điện thoại (**Simplicity Connect**, **Web BLE** `app/web_ble/index.html`, hoặc **Android BLE** `app/android_ble/`) kết nối BLE với **MCU1 (ESP32-WROOM-32D)** để xem trạng thái + thời gian còn lại của **2 máy giặt (`M1`, `M2`)**, đặt trước máy đang trống (`BOOK`), hủy đặt (`CANCEL`), bắt đầu/gia hạn chu trình giặt (`START`/`EXT`) hoặc xác nhận lấy đồ (`RESET`). **MCU1** đóng gói lệnh qua giao thức nhị phân SPI tự thiết kế gửi sang **MCU2 (STM32F103C8T6 Bare-metal)**. **MCU2** chạy máy trạng thái độc lập cho 2 máy giặt (`IDLE → BOOKED → WASHING → DONE`), điều khiển **2 LED RGB (Common Anode — Dương chung)** báo trạng thái trực quan, đọc **2 nút bấm vật lý Pull-Up có chống dội + khóa chống nhảy cóc (`SW1=PA8`, `SW2=PB15`)** mô phỏng thao tác tại máy giặt, đếm ngược thời gian bằng `SysTick` và hiển thị hoạt ảnh lên **màn hình OLED 0.96" SSD1306 (128×64, I2C)**. Cả 2 MCU xuất log khung Hex chi tiết ra PC Serial Console để đối chiếu trực tiếp khi demo.
- **Đáp ứng trọn vẹn thang điểm giảng viên:**
  - *Phần không dây (BLE):* ESP32-WROOM-32D chạy BLE Advertiser (`LAUNDRY_BLE`), smartphone kết nối gửi toàn bộ lệnh điều khiển, nhận phản hồi Notify và in kết quả ra PC Console.
  - *Mức 7–8đ (Bắt buộc):* Truyền thông có dây **SPI** giữa 2 MCU sử dụng **Interrupt** và **Circular Buffer** tự cài đặt.
  - *Mức 9–10đ (Nâng cao):* **Custom Binary SPI Transaction Protocol** (tham khảo tư duy framing & kiểm tra lỗi từ *UART: A Hardware Communication Protocol* — Analog Devices, Analog Dialogue Vol. 54, No. 4): `SOF`, `VER_TYPE`, `SEQ`, `CMD`, `LEN`, `PAYLOAD`, `CRC-16/CCITT-FALSE`, `ACK/NACK`, `Timeout/Retry` có chọn lọc, Idempotency theo `SEQ` (retry lệnh `BOOK` không bị báo nhầm `ERR_BUSY`), phân biệt pha Write/Read theo `MOSI[0]`, bắt tay phần cứng bằng chân `SLAVE_RDY` (`PB0 → GPIO17`), kèm **6 lệnh Fault Injection (`TEST CRC`, `TEST IDEMP`, `TEST NOISE`, `TEST VER`, `TEST CMD`, `TEST BURST`)**.

---

## 2. System Topology & End-to-End Flow

### 2.1. Sơ đồ kiến trúc hệ thống (System Topology)

```mermaid
flowchart LR
    PHONE["Smartphone / PC Client\n(Simplicity Connect / Web BLE / Android BLE)"]
    PC1["PC Console 1\n(ESP32 USB-UART0, 115200)"]
    PC2["PC Console 2\n(STM32 PA9 -> USB-TTL, 115200)"]

    subgraph MCU1["MCU1: ESP32-WROOM-32D (ESP-IDF v5.x)"]
        BLE["NimBLE Advertiser\nLAUNDRY_BLE"]
        CORE1["ble_cmd_parser + master_session\n+ spi_proto (CRC-16, Retry, TEST)"]
        SPIM["VSPI / SPI3_HOST Master (250 kHz, Mode 0)\nqueue_trans + DMA + TX/RX RingBuffer"]
        BLE --> CORE1 --> SPIM
    end

    subgraph MCU2["MCU2: STM32F103C8T6 (100% Bare-metal)"]
        SPIS["SPI1 Slave ISR + EXTI4 (CS)\nRX RingBuffer + PB0 SLAVE_RDY"]
        CORE2["slave_handler (Idempotency)\n+ laundry_ctrl (2x FSM)"]
        IO["GPIO Driver + SysTick 1ms Timer\n(2x RGB LED mux + 2x Debounced Button)"]
        DISP["Soft-I2C + OLED Driver\n(SSD1306 128x64, Dirty-Page Flush)"]
        SPIS --> CORE2
        CORE2 --> IO
        CORE2 --> DISP
    end

    M1["Washer #1\nRGB1 (PB12/13/14) + SW1 (PA8)"]
    M2["Washer #2\nRGB2 (PB5/8/9) + SW2 (PB15)"]
    OLED["OLED 0.96'' SSD1306 I2C\n(PB6 SCL / PB7 SDA, 0x3C)"]

    PHONE <-->|"BLE GATT Write / Notify"| BLE
    CORE1 -->|"Structured Hex Log"| PC1
    SPIM <-->|"SCK, MOSI, MISO, CS, SLAVE_RDY + 5V/GND"| SPIS
    IO <--> M1
    IO <--> M2
    DISP -->|"I2C 3.3V"| OLED
    CORE2 -->|"USART1 TX Hex Log"| PC2
```

### 2.2. Lưu đồ giao dịch SPI 2 pha & Vòng đời điều khiển qua App

```mermaid
sequenceDiagram
    participant Phone as Client App (BLE)
    participant ESP as MCU1 (ESP32-WROOM-32D Master)
    participant STM as MCU2 (STM32F103C8T6 Slave)
    participant HW as 2x RGB LED + OLED SSD1306
    participant PC as Dual PC Console

    Phone->>ESP: BLE GATT Write ("BOOK 1")
    ESP->>PC: [Console 1] [TX_REQ] + [SPI_TX] hex frame
    Note over ESP: ble_cmd_parse() -> spi_proto_encode() -> TX RingBuffer -> DMA

    rect rgb(235, 245, 255)
        Note over ESP,STM: Pha 1: SPI Write Phase (MOSI[0] != 0xFF, frame REQ bắt đầu bằng 0xA5)
        ESP->>STM: Pull CS LOW (delay 60 us)
        ESP->>STM: Clock REQ [0xA5, 0x11, SEQ, 0x03, 0x01, 0x01, CRC16]
        STM-->>STM: SPI1_IRQn (RXNE) pushes bytes into RX RingBuffer
        ESP->>STM: Release CS HIGH (triggers STM32 EXTI4 -> frame_done = 1)
    end

    STM->>STM: slave_handler_feed() checks LEN/CRC16/VER & Idempotency (SEQ)
    STM->>HW: M1 IDLE -> BOOKED (RGB1 = RED, OLED M1 = Lock + 30s)
    STM->>STM: bsp_spi_slave_tx_load() preloads 0xA5 into SPI1->DR, enables TXEIE
    STM->>ESP: Pull SLAVE_RDY HIGH (PB0 -> GPIO17 EXTI Rising)
    STM->>PC: [Console 2] [SPI_RX] + [TX_ACK] hex frame | PB0=HIGH

    rect rgb(235, 255, 240)
        Note over ESP,STM: Pha 2: SPI Read Phase (FIXED_READ_LEN = 16 bytes, MOSI[0] = 0xFF)
        ESP->>PC: [Console 1] [SLAVE_RDY] HIGH -> Phase 2 Read (16B)
        ESP->>STM: Pull CS LOW (delay 60 us)
        ESP->>STM: Clock 16 dummy bytes (0xFF)
        STM->>ESP: MISO returns ACK [M1, BOOKED, 30s] + 0xFF padding
        ESP->>STM: Release CS HIGH -> EXTI4 sets SLAVE_RDY LOW & disables TXEIE
    end

    ESP->>PC: [Console 1] [SPI_RX] hex frame + [RESULT] SEQ=k CMD=BOOK M1=BOOKED(30s) RTT=...ms
    ESP-->>Phone: BLE Notify ("M1 BOOKED 30s")

    Note over Phone,HW: Bắt đầu giặt qua App hoặc nhấn SW1 vật lý
    Phone->>ESP: BLE GATT Write ("START 1")
    ESP->>STM: SPI 2-Phase Transaction (CMD_START M1, dur=0 -> 15s)
    STM->>HW: M1 BOOKED -> WASHING (RGB1 = BLUE, OLED M1 = Wave/Bubble Anim 4 FPS)
    STM-->>ESP: ACK [M1, WASHING, 15s]
    ESP-->>Phone: BLE Notify ("M1 WASH 15s")

    Note over STM,HW: Sau 15s đếm ngược bằng SysTick -> tự chuyển DONE
    STM->>HW: M1 WASHING -> DONE (RGB1 = BLINK GREEN 500ms, OLED M1 = Checkmark)
    Phone->>ESP: BLE GATT Write ("RESET 1")
    ESP->>STM: SPI 2-Phase Transaction (CMD_RESET M1)
    STM->>HW: M1 DONE -> IDLE (RGB1 = GREEN, OLED M1 = FREE)
```

### 2.3. Máy trạng thái của từng máy giặt (`laundry_ctrl` — 2 máy độc lập, điều khiển qua App BLE & nút bấm vật lý)

```mermaid
stateDiagram-v2
    [*] --> IDLE: Boot (RGB = GREEN)
    IDLE --> BOOKED: App BLE "BOOK id" OR Button pressed (SW1/SW2) [RGB = RED, 30s]
    IDLE --> WASHING: App BLE "START id [sec]" [RGB = BLUE, default 15s]
    BOOKED --> IDLE: App BLE "CANCEL id" OR hold timeout 30s [RGB = GREEN]
    BOOKED --> WASHING: Button pressed (SW1/SW2) OR App BLE "START id [sec]" [RGB = BLUE, default 15s]
    WASHING --> WASHING: App BLE "EXT id" (+10s; NACK ERR_OUT_OF_RANGE if > 240s)
    WASHING --> DONE: Countdown reaches 0s [RGB = BLINK GREEN 500ms]
    WASHING --> IDLE: App BLE "RESET id" (Emergency/admin stop)
    BOOKED --> IDLE: App BLE "RESET id"
    DONE --> IDLE: Button pressed (SW1/SW2) OR App BLE "RESET id" (Collect clothes)
```

---

## 3. Tech Stack & Module Ownership (Nhóm 3 người — 2 tuần)

### Tech Stack
| Thành phần | Công nghệ / Công cụ |
| :--- | :--- |
| **MCU1 Firmware** | **ESP32-WROOM-32D**, **ESP-IDF v5.x**, NimBLE BLE Stack, VSPI (`SPI3_HOST`) Master (DMA + `queue_trans` + `post_cb`), FreeRTOS (static task & queue) |
| **MCU2 Firmware** | **STM32F103C8T6** (72 MHz), **Bare-metal C99 (CMSIS + Register-level)**, `arm-none-eabi-gcc` |
| **Display & Indicators** | **2× LED RGB Common Anode** (quét luân phiên `0.5 ms/kênh` dùng chung trở `3.3V`) + **2× nút bấm vật lý** + **OLED 0.96" SSD1306 128×64 I2C** |
| **Client Apps** | **Simplicity Connect** (nRF Connect) + **Web BLE** ([app/web_ble/index.html](app/web_ble/index.html)) + **Android BLE** ([app/android_ble/](app/android_ble/)) |
| **Shared Core Libraries** | Portable C99 (`stdint.h`, `stdbool.h`, `stddef.h`), zero vendor dependencies |
| **Testing & Verification** | **Host C99 Unit & Wire Tests** (`tests/host/test_core.c`, `tests/host/test_wire_calc.c`) + **Python Golden-Model & C Bridge** (`tests/scripts/spi_golden_test.py`, `c_bridge.c`) + **Python HIL Monitor** (`tests/hil/hil_test_runner.py`) |

### Phân chia quyền sở hữu (Nhóm 3 người)
| Thành viên | Phạm vi sở hữu | Trách nhiệm chính |
| :--- | :--- | :--- |
| **Dev 1 (MCU1 — ESP32)** | `shared/*/spi_proto.*`, `shared/*/ble_cmd_parser.*`, `shared/*/master_session.*`, `hal/common/hal_time.h`, `hal/mcu1/*`, `firmware/mcu1_esp32/` | NimBLE `LAUNDRY_BLE`, parser 7 lệnh nghiệp vụ 2 máy giặt (`1..2`) + 6 lệnh `TEST`, SPI Master 2-pha FSM + Retry/Fault Injection, Console 1 |
| **Dev 2 (MCU2 — STM32)** | `shared/*/ring_buffer.*`, `shared/*/slave_handler.*`, `shared/*/laundry_ctrl.*`, `hal/mcu2/*`, `firmware/mcu2_stm32/` | Circular Buffer SPSC, SPI1 Slave ISR + `EXTI4`, FSM quản lý 2 máy giặt + timer đếm ngược, 2 LED RGB (mux), 2 nút bấm chống dội + lockout, **OLED SSD1306 hoạt ảnh (`PB6/PB7`)**, `USART1` Console 2 |
| **Dev 3 (QA / Test Engineer)** | `tests/host/`, `tests/scripts/`, `tests/hil/`, báo cáo kiểm thử | Unit test C99 (`test_core.c`, `test_wire_calc.c`), kiểm thử chéo Python ↔ C (`spi_golden_test.py`), HIL monitor song song 2 cổng USB (`hil_test_runner.py`), kịch bản test BLE/Button/OLED/6 lệnh `TEST` |

---

## 4. Hardware Wiring, Pinout & Display (Toàn bộ 3.3V — 2 LED RGB Dương chung + 2 Nút bấm Pull-Up)

### 4.1. Danh sách linh kiện (BOM)
| STT | Linh kiện | SL | Ghi chú |
| :-: | :--- | :-: | :--- |
| 1 | **ESP32-WROOM-32D DevKit v1** + cáp USB dữ liệu | 1 | MCU1 (BLE `LAUNDRY_BLE` + SPI Master + Console 1 + Nguồn 5V chung) |
| 2 | **STM32F103C8T6 Blue Pill / WeAct Studio** | 1 | MCU2 (SPI Slave + quản lý 2 máy giặt + OLED + Console 2; Heartbeat onboard `PB2`) |
| 3 | **Mạch nạp ST-Link V2** | 1 | Nạp & debug STM32 qua SWD (`PA13/PA14`, chỉ cắm 3 dây bỏ `3.3V`) |
| 4 | **LED RGB 4 chân (Common Anode — Dương chung)** | 2 | Báo trạng thái & máy trống trực quan cho Máy 1 và Máy 2 |
| 5 | **Điện trở hạn dòng 220Ω – 330Ω** | 2–6 | Hạn dòng cho LED RGB (code hỗ trợ quét luân phiên `bsp_laundry_rgb_mux_tick()` nếu dùng 1 trở chung ở chân `3.3V`) |
| 6 | **Nút bấm Tactile Switch (Pull-Up về GND)** | 2 | **`SW1 = PA8`** (Máy 1), **`SW2 = PB15`** (Máy 2) — dùng Pull-Up nội, nhấn kéo về `GND` |
| 7 | **OLED 0.96" SSD1306 I2C (128×64, `0x3C`, 3.3V)** | 1 | Nối `PB6/PB7`, hiển thị trạng thái & hoạt ảnh 2 máy giặt |
| 8 | **Mạch USB-TTL (CP2102 hoặc CH340, chọn mức 3.3V)** | 1 | Xem log Console 2 của STM32 (`PA9`) song song ESP32 |
| 9 | **Breadboard / Bo đục lỗ + Dây jumper** | 1 bộ | Đấu nối 3.3V, nối chung `GND` toàn hệ thống |

> **Lưu ý LED RGB (Common Anode — Dương chung):** Chân chung của cả 2 LED RGB nối lên **`3.3V`** của STM32; logic điều khiển là **Active-Low** (`#define BSP_RGB_ACTIVE_LOW 1` trong `bsp_laundry_io.h`: xuất `LOW` là sáng, `HIGH` là tắt). Firmware dùng `bsp_laundry_rgb_mux_tick()` quét luân phiên cố định `0.5 ms/kênh` (mỗi máy 50% time-slot) để tránh sụt áp khi dùng chung điện trở chân `3.3V`.

### 4.2. Sơ đồ kết nối dây tổng thể (ESP32-WROOM-32D ↔ STM32F103C8T6)

```mermaid
flowchart LR
    subgraph ESP["ESP32-WROOM-32D DevKit (MCU1)"]
        E18["GPIO18 (VSPI SCK)"]
        E23["GPIO23 (VSPI MOSI)"]
        E19["GPIO19 (VSPI MISO)"]
        E05["GPIO5 (Manual CS)"]
        E17["GPIO17 (SLAVE_RDY IN)"]
        E5V["VIN / 5V (từ USB)"]
        EGND["GND"]
    end

    subgraph STM["STM32F103C8T6 (MCU2)"]
        PA5["PA5 (SPI1_SCK)"]
        PA7["PA7 (SPI1_MOSI)"]
        PA6["PA6 (SPI1_MISO)"]
        PA4["PA4 (SPI1_NSS + EXTI4)"]
        PB0["PB0 (SLAVE_RDY OUT)"]
        S5V["5V (vào LDO 3.3V)"]
        SGND["GND"]
        S3V3["3.3V (nuôi OLED)"]

        PB1214["PB12(R1) / PB13(G1) / PB14(B1)"]
        PB589["PB5(R2) / PB8(G2) / PB9(B2)"]
        SW12["PA8 (SW1) / PB15 (SW2)"]
        PB67["PB6 (SCL) / PB7 (SDA)"]
        PA9["PA9 (USART1_TX)"]
        SWD["PA13 (SWDIO) / PA14 (SWCLK)"]
    end

    E18 --> PA5
    E23 --> PA7
    PA6 --> E19
    E05 --> PA4
    PB0 --> E17
    E5V -->|"Nguồn 5V chung"| S5V
    EGND --- SGND

    PB1214 --> RGB1["LED RGB #1 (Washer 1)\nDương chung -> 3.3V"]
    PB589 --> RGB2["LED RGB #2 (Washer 2)\nDương chung -> 3.3V"]
    SW12 <--> BTNS["2x Nút bấm Pull-Up\nSW1(PA8), SW2(PB15) -> GND"]
    PB67 --> OLED["OLED 0.96'' SSD1306\nVCC->3.3V, GND->GND"]
    S3V3 --> OLED
    PA9 --> USBTTL["USB-TTL 3.3V (RXD)\nGND->GND (Console 2)"]
    SWD <--> STLINK["ST-Link V2 (3 dây)\nSWDIO, SWCLK, GND (bỏ 3.3V)"]
```

### 4.3. Bảng đấu chân chi tiết (Khớp với `esp32_spi_hal.h`, `bsp_spi_slave.c`, `bsp_laundry_io.c`, `bsp_i2c_bus.h`, `bsp_uart_log.c`)

| Nhóm tín hiệu | MCU1 (`ESP32-WROOM-32D`) | MCU2 (`STM32F103C8T6`) | Chiều / Ghi chú đấu dây |
| :--- | :--- | :--- | :--- |
| **SPI SCK** | `GPIO18` (`SPI3_HOST`) | `PA5` (`SPI1_SCK`) | Master → Slave, Mode 0 (`CPOL=0, CPHA=0`), `250 kHz`, input floating trên STM32 |
| **SPI MOSI** | `GPIO23` (`SPI3_HOST`) | `PA7` (`SPI1_MOSI`) | Master → Slave, input floating trên STM32 |
| **SPI MISO** | `GPIO19` (`SPI3_HOST`) | `PA6` (`SPI1_MISO`) | Slave → Master, AF Push-Pull 50 MHz trên STM32 |
| **SPI CS** | `GPIO5` (Output) | `PA4` (`SPI1_NSS` + `EXTI4`) | Active-Low, input pull-up trên STM32, kéo LOW trễ `60 µs` trước xung SCK đầu |
| **SLAVE_RDY** | `GPIO17` (Input Pull-Down + EXTI Rising) | `PB0` (Output Push-Pull 2 MHz) | Slave → Master, Active-High, khởi tạo `LOW` |
| **Nguồn 5V chung** | `VIN` / `5V` | `5V` | Cấp nguồn trực tiếp từ USB ESP32 sang LDO 3.3V của STM32 |
| **Common GND** | `GND` | `GND` | **Bắt buộc nối chung** ESP32, STM32, OLED, USB-TTL, 2 LED RGB |
| **Washer #1 (RGB 1 + SW1)** | — | `PB12 (R1)`, `PB13 (G1)`, `PB14 (B1)`, **`PA8 (SW1)`** | LED Dương chung (`3.3V`, Active-Low); `SW1` Input Pull-Up nối về `GND` |
| **Washer #2 (RGB 2 + SW2)** | — | `PB5 (R2)`, `PB8 (G2)`, `PB9 (B2)`, **`PB15 (SW2)`** | LED Dương chung (`3.3V`, Active-Low); `SW2` Input Pull-Up nối về `GND` |
| **OLED SSD1306** | — | `PB6 (SCL)`, `PB7 (SDA)`, `3.3V`, `GND` | Soft-I2C Open-Drain, địa chỉ `0x3C`, nguồn `3.3V` |
| **Heartbeat LED** | — | `PB2` (Onboard WeAct Studio) | Active-High, nháy mỗi `500 ms` báo STM32 đang hoạt động |
| **PC Console 1** | Cáp USB-UART0 (`115200 bps`) | — | Cấp nguồn toàn mạch + Log BLE, SPI Master, Hex TX/RX, Kết quả, Báo cáo Test |
| **PC Console 2** | — | `PA9` (`USART1_TX`), `PA10` (`USART1_RX` Pull-Up) | `115200 bps`, 8N1; nối `PA9` → `RXD` USB-TTL (`3.3V`), chung `GND` (bỏ `VCC`) |
| **Flash / Debug** | Cáp USB | `PA13 (SWDIO)`, `PA14 (SWCLK)` | Nạp bằng ST-Link V2: **chỉ nối 3 dây `SWDIO`, `SWCLK`, `GND`** (không nối `3.3V`) |

> **An toàn nguồn (chế độ 1 cáp USB ESP32 cấp nguồn 5V chung):**
> - Đấu thẳng **`VIN / 5V` (ESP32) → `5V` (STM32)** và **`GND ↔ GND`**; **KHÔNG nối chập 2 chân `3.3V`** giữa ESP32 và STM32.
> - Khi cắm **ST-Link V2** để nạp code STM32 (lúc ESP32 đang cắm USB): **CHỈ nối 3 dây `SWDIO`, `SWCLK`, `GND`**, không cắm dây `3.3V` của ST-Link V2.
> - **KHÔNG cắm cáp USB vào STM32** và **KHÔNG nối chân `VCC` của USB-TTL** vào STM32 khi đang lấy nguồn từ ESP32.
> - Giữ 5 dây SPI (`SCK/MOSI/MISO/CS/SLAVE_RDY`) ngắn (`<= 15 cm`).

### 4.4. Bảng quy ước màu 2 LED RGB (khớp `firmware/mcu2_stm32/src/main.c`)
| Trạng thái máy giặt | Mã enum | Màu LED RGB (`R, G, B`) | Ý nghĩa |
| :--- | :---: | :--- | :--- |
| `LAUNDRY_ST_IDLE` | `0` | **Xanh lá** `(0, 1, 0)` | **Máy đang trống**, sẵn sàng đặt (`BOOK`) hoặc giặt ngay (`START`) |
| `LAUNDRY_ST_BOOKED` | `1` | **Đỏ** `(1, 0, 0)` | Đã có người đặt (giữ chỗ `30s`, quá hạn tự trả về `IDLE`) |
| `LAUNDRY_ST_WASHING` | `2` | **Xanh dương** `(0, 0, 1)` | Đang chạy chu trình giặt (đếm ngược timer) |
| `LAUNDRY_ST_DONE` | `3` | **Xanh lá nháy** `(0, blink_on, 0)` (`500 ms`) | Đã giặt xong, chờ xác nhận lấy đồ (`RESET <1\|2>` hoặc nút nhấn) |

### 4.5. Thiết kế giao diện & Hoạt ảnh máy giặt trên OLED SSD1306 (128×64, khớp `bsp_oled.c`)
Màn hình `128×64` chia làm **thanh tiêu đề đảo màu** (`y = 0..8`, nền trắng chữ đen) và **2 khung máy giặt song song** ngăn cách bằng vạch dọc `x = 63` (`M1`: `panel_x = 0`, `M2`: `panel_x = 65`):

```text
+----------------------------------+
|     LAUNDRY KTX - NHOM 9         |  <- Header đảo màu (y=0..8)
|---------------+------------------|
|     FREE      |    WASH 12s      |  <- Nhãn trạng thái (y=11..17)
| [M1]+-------+ | [M2]+-------+    |  <- Thẻ [M1]/[M2] + vỏ máy 36x39 px
|     |..   o | |     |..   o |    |  <- Khay bột giặt + 2 đèn + núm xoay
|     | ( / ) | |     | (~o~) |    |  <- Lồng giặt tròn có hoạt ảnh
|     +-------+ |     +-------+    |
+----------------------------------+
```

- **Splash screen khi boot:** `SMART LAUNDRY` / `NHOM 9 - STM32` / `READY...`.
- **4 trạng thái hoạt ảnh (vẽ procedural số nguyên — `0 float`, không chặn SPI):**
  - **`IDLE` (`FREE`):** Lồng giặt tròn trống sạch + vệt ánh phản chiếu mặt kính.
  - **`BOOKED` (`BOOK <sec>s`):** Biểu tượng **ổ khóa nhấp nháy** (`blink_on` theo `anim & 2`).
  - **`WASHING` (`WASH <sec>s`):** **Hoạt ảnh 4 frame sóng nước + bọt xoay** trong lồng giặt (`anim = (hal_time_get_ms() / 250U) & 3U`, tức `250 ms/frame` ≈ `4 FPS`).
  - **`DONE` (`DONE`):** **Dấu tích `✓` nhấp nháy** báo hoàn thành, chờ lấy đồ / `RESET`.
- **Tối ưu Bare-metal:** Dùng double-buffer `s_oled_fb[8][128]` vs `s_oled_prev_fb[8][128]` và chỉ flush I2C các page có thay đổi (`fb_flush_dirty_pages()`). Cập nhật trong `main()` khi có cờ `oled_dirty` hoặc mỗi `250 ms`, tuyệt đối không gọi I2C trong ISR.

---

## 5. Project Structure (Khớp repo hiện tại)

```text
.
├── SPEC.md                                 # Đặc tả V3.1 (nguồn sự thật duy nhất)
├── README.md                               # Hướng dẫn build, pinout & phân công
├── build.sh                                # Script tự động dò toolchain, build/flash/monitor cả 2 MCU
├── docs/                                   # Hướng dẫn Dev 1/2/3, datasheet PDF & wiring_diagram.html
├── app/
│   ├── web_ble/index.html                  # App Web BLE 1 file (Chrome/Edge/Bluefy iOS)
│   └── android_ble/                        # App Android BLE gốc
├── shared/                                 # Thư viện C99 thuần dùng chung MCU1, MCU2 và Host Tests
│   ├── CMakeLists.txt
│   ├── include/
│   │   ├── ring_buffer.h                   # Dev 2: Static SPSC Circular Buffer (power-of-2)
│   │   ├── spi_proto.h                     # Dev 1: Custom Binary SPI Protocol + CRC-16
│   │   ├── ble_cmd_parser.h                # Dev 1: Parse 7 lệnh 2 máy giặt (1..2) + 6 lệnh TEST
│   │   ├── master_session.h                # Dev 1: SPI Master 2-pha FSM + Retry + Fault Injection
│   │   ├── slave_handler.h                 # Dev 2: SPI Slave FSM + Idempotency cache
│   │   └── laundry_ctrl.h                  # Dev 2: FSM 2 máy giặt + timer đếm ngược
│   └── src/
│       ├── ring_buffer.c
│       ├── ring_buffer.h                   # Bản sao cục bộ trong src/
│       ├── spi_proto.c
│       ├── ble_cmd_parser.c
│       ├── master_session.c
│       ├── slave_handler.c
│       └── laundry_ctrl.c
├── hal/                                    # Header giao diện phần cứng (Link-Time Seam)
│   ├── CMakeLists.txt
│   ├── common/hal_time.h                   # uint32_t hal_time_get_ms(void)
│   ├── mcu1/                               # hal_spi_master.h, hal_console.h, hal_ble_notify.h
│   └── mcu2/                               # hal_spi_slave.h, hal_laundry_io.h, hal_oled.h, hal_uart_log.h
├── firmware/
│   ├── mcu1_esp32/                         # ESP-IDF v5.x (ESP32-WROOM-32D: NimBLE + SPI3 + EXTI + Console 1)
│   │   ├── CMakeLists.txt
│   │   ├── sdkconfig.defaults
│   │   └── main/
│   │       ├── app_main.c
│   │       ├── ble_gatt_svc.c/.h
│   │       ├── esp32_spi_hal.c/.h
│   │       └── esp32_console.c/.h
│   └── mcu2_stm32/                         # Bare-metal STM32F103C8T6 (CMSIS + Register)
│       ├── CMakeLists.txt
│       ├── cmake/arm-none-eabi.cmake
│       ├── linker/stm32f103c8t6.ld
│       ├── startup/startup.c, startup_stm32f103xb.s
│       ├── third_party/cmsis/
│       └── src/
│           ├── main.c
│           ├── bsp_rcc_systick.c/.h        # Clock 72 MHz + SysTick 1 ms
│           ├── bsp_spi_slave.c/.h          # SPI1 Slave ISR + EXTI4 (CS) + PB0 (SLAVE_RDY)
│           ├── bsp_laundry_io.c/.h         # 2x RGB LED mux (PB12/13/14, PB5/8/9) + 2x Button (PA8, PB15) + PB2 Heartbeat
│           ├── bsp_i2c_bus.c/.h            # Soft-I2C Open-Drain (PB6/PB7)
│           ├── bsp_oled.c/.h               # OLED SSD1306 (0x3C) + procedural animation + dirty-page flush
│           ├── bsp_uart_log.c/.h           # USART1 TX/RX (PA9/PA10, 115200 bps, TX 256B / RX 128B RB)
│           └── test_slave_handler.c        # Test nội bộ cho slave_handler
└── tests/                                  # Bộ kiểm thử Host + Golden-Model + HIL
    ├── README.md
    ├── host/
    │   ├── test_core.c                     # Unit test C99 thuần cho 6 module lõi
    │   └── test_wire_calc.c                # Đối chiếu khung Hex tính tay vs master_session.c
    ├── scripts/
    │   ├── run_all_tests.sh                # Chạy toàn bộ host & golden tests bằng 1 lệnh
    │   ├── spi_golden_test.py              # Máy tính tay CRC-16 & chấm chéo ESP32 C <-> STM32 C
    │   └── c_bridge.c                      # Cầu nối bus SPI ảo liên kết 6 module C thật
    └── hil/
        ├── hil_test_runner.py              # Giám sát song song 2 cổng USB & tự kiểm chứng CRC
        └── requirements.txt
```

---

## 6. Functional Requirements

### 6.1. Wireless Subsystem — BLE & PC Console 1 (MCU1)
- **REQ-FUNC-001 (BLE Roles):** MCU1 (`ESP32-WROOM-32D`) chạy BLE Peripheral / Advertiser tên **`LAUNDRY_BLE`**. Client là smartphone chạy **Simplicity Connect**, **Web BLE** hoặc **Android BLE**.
- **REQ-FUNC-002 (GATT Service — Custom 128-bit UUID):**
  - Service: `12340001-1234-1234-1234-123456789ABC`
  - Command Characteristic: `12340002-1234-1234-1234-123456789ABC` (`Write` / `Write Without Response`)
  - Status Characteristic: `12340003-1234-1234-1234-123456789ABC` (`Read`, `Notify`)
- **REQ-FUNC-003 (BLE Business Commands — 2 Washing Machines):** Không phân biệt hoa/thường, cắt khoảng trắng/`\r\n`, parser nhận `(const uint8_t *data, size_t len)` tối đa `32 bytes`:
  - `PING` — Kiểm tra kết nối SPI giữa 2 MCU.
  - `STAT` — Xem trạng thái & thời gian còn lại (giây) của cả 2 máy giặt (`M1`, `M2`) + bộ đếm gói SPI `OK/ERR`.
  - `BOOK <1..2>` — Đặt trước máy giặt `1` hoặc `2` (yêu cầu máy đang `IDLE`, giữ chỗ `30s`; nếu máy bận trả `NACK(ERR_BUSY)`).
  - `CANCEL <1..2>` — Hủy đặt trước cho máy đang `BOOKED` → trả về `IDLE`.
  - `START <1..2> [5..240]` — Bắt đầu chu trình giặt cho máy đang `IDLE` hoặc `BOOKED` với thời gian `5..240s` (bỏ trống → gửi `dur=0`, mặc định `15s`).
  - `EXT <1..2>` — Gia hạn thêm `+10s` cho máy đang `WASHING` (nếu `rem_sec + 10 > 240`, STM32 trả `NACK(ERR_OUT_OF_RANGE)`).
  - `RESET <1..2>` — Đưa máy giặt về `IDLE` từ bất kỳ trạng thái nào (xác nhận lấy đồ từ `DONE` hoặc dừng khẩn từ `WASHING`/`BOOKED`).
- **REQ-FUNC-004 (BLE SPI Protocol Fault-Injection & SLAVE_RDY A/B Test Commands):**
  - `TEST CRC` — Đảo 1 bit cuối của CRC ở lần gửi đầu của `PING` để chứng minh STM32 trả `NACK(ERR_CRC)` và ESP32 tự Retry giữ nguyên `SEQ` (khôi phục lại bit CRC).
  - `TEST IDEMP [1..2]` — Gửi lệnh `BOOK <id>` (mặc định máy `1`) thành công rồi **tự gửi trùng lại đúng khung `SEQ` cũ lần 2** để chứng minh STM32 trả ACK cache (không báo lỗi nhầm `ERR_BUSY`).
  - `TEST NOISE` — Gửi `4 byte` rác (`0x00 0xFF 0x12 0x34`) ngay trước khung `PING` (`0xA5 ...`) để chứng minh FSM Resync của STM32.
  - `TEST VER` — Gửi khung sai phiên bản (`VER = 0x02`) để chứng minh STM32 trả `NACK(ERR_UNSUPPORTED_VER)` và Master không retry.
  - `TEST CMD` — Gửi khung hợp lệ CRC nhưng mã lệnh lạ (`CMD = 0x7F`) để chứng minh `NACK(ERR_UNKNOWN_CMD)`.
  - `TEST BURST [1..50]` — Bắn liên tiếp `N` gói `PING` (mặc định `20`) kiểm tra tải Interrupt + Circular Buffer và in thống kê `OK/FAIL`, `RTT min/avg/max`.
  - `TEST FLOOD [1..50]` — Đẩy liên tiếp `N` gói lớn `CMD_ECHO` (`24B` payload = **`31B/khung`**, mặc định `25 × 31B = 775B`, vượt >6× kích thước `rx_rb = 128B` trên STM32): ở `MODE NORDY 50`, Master đẩy dồn không đợi `SLAVE_RDY` làm **tràn cứng `rx_rb` (`OVF > 0B`) & ghi đè rách khung**; ở `MODE RDY 50`, `SLAVE_RDY` đóng vai trò *hardware flow control (backpressure)* nên **`25/25 OK`, `OVF = 0B` tuyệt đối**.
  - `MODE RDY [0..200]` — Bật chế độ bắt tay `SLAVE_RDY` (`PB0 → GPIO17`) và đặt độ trễ giả lập tải bận trên STM32 (`0..200 ms`, mặc định `0 ms`). OLED hiển thị `LAUNDRY KTX - NHOM 9` (nếu `0 ms`) hoặc `RDY:ON BUSY:<X>MS`.
  - `MODE NORDY [0..200]` — Tắt bắt tay `SLAVE_RDY` trên ESP32 và thay bằng **Fixed-Delay cố định `20 ms`** (`MASTER_NORDY_FIXED_WAIT_MS = 20`) giữa Pha 1 và Pha 2, kèm độ trễ giả lập trên STM32 (`0..200 ms`, mặc định `0 ms`). Dùng cho thực nghiệm đối chứng **2×2**:
    - `MODE NORDY 0` vs `MODE RDY 0` (Slave rảnh): Cả 2 đều đạt `10/10 OK`, chứng minh không có `SLAVE_RDY` SPI vẫn chạy bình thường, nhưng Fixed-Delay bị lãng phí `~20 ms/gói` so với `~2–4 ms` khi dùng `SLAVE_RDY`.
    - `MODE NORDY 50` vs `MODE RDY 50` (Slave bận `50 ms > 20 ms`): Fixed-Delay đọc sớm nên rớt gói (`BAD_SOF`, `0/10`), trong khi `SLAVE_RDY` tự thích ứng chờ đúng `~50 ms` và vẫn đạt `10/10 OK`.
    - Riêng lệnh `CMD_SET_MODE` luôn dùng `SLAVE_RDY` và không bị delay để chuyển qua lại giữa các mode an toàn 100%.
- **REQ-FUNC-005 (Invalid Input & Queue):**
  - Cú pháp sai, ID máy ngoài `1..2`, thời gian ngoài `5..240`, chứa byte `0x00`, hoặc `> 32 bytes` → chặn ở ESP32, in `[ERROR] BLE_PARSE` và Notify mã lỗi parser.
  - Hàng đợi tĩnh `4` lệnh trên MCU1 (`MASTER_CMD_QUEUE_DEPTH = 4`); đầy → in `[WARN] BUSY` và Notify `WARN BUSY`.

### 6.2. Wired SPI Driver & Circular Buffer (Mức 7–8đ)
- **REQ-FUNC-006 (SPI Bus):** Mode 0 (`CPOL=0, CPHA=0`), 8-bit, MSB First, `250 kHz`, Manual `CS` (`60 µs` setup time trước cạnh SCK đầu), `SLAVE_RDY` (`PB0 → GPIO17`, Input Pull-Down + EXTI cạnh lên).
- **REQ-FUNC-007 (Interrupt-Driven SPI):**
  - MCU2 dùng ngắt `SPI1_IRQn` (`RXNE`, `TXE`, `ERR`, ưu tiên 1) nối trực tiếp `rx_rb` + `EXTI4` cạnh lên `CS` (cùng mức ưu tiên 1 để không chen ngang). Cấm polling SPI trong `main()`.
  - MCU2 chỉ bắt đầu xử lý khung `REQ` sau khi Master nhả `CS` lên `HIGH` (`bsp_spi_slave_frame_done()`), tránh race condition làm tắt nhầm `SLAVE_RDY`.
  - Phân biệt pha tại `SPI1_IRQn`: byte đầu `MOSI[0] == 0xFF` → pha Read (`read_phase = 1`, không đẩy vào `rx_rb`); khác `0xFF` → pha Write (đẩy vào `rx_rb`).
  - MCU1 dùng `spi_device_queue_trans()` + `post_cb` + `spi_device_get_trans_result()` kết hợp TX/RX Ring Buffer (128B) và DMA buffer tĩnh (TX 48B, RX 16B).
- **REQ-FUNC-008 (Static Circular Buffer):** Cấp phát tĩnh, dung lượng lũy thừa của 2 (`>= 2`, thực tế `128B` cho SPI/UART RX và `256B` cho UART TX), SPSC an toàn giữa ISR và main loop; đầy thì từ chối ghi và trả `0` (bộ đếm overflow `spi_rx_overflow_count` / `uart_rx_overflow_count` đặt tại tầng driver).

### 6.3. Custom Binary SPI Transaction Protocol V3.1 (Mức 9–10đ)
- **REQ-FUNC-009 (Binary Frame Layout):**
  - `[SOF=0xA5 (1B)] [VER_TYPE (1B)] [SEQ (1B)] [CMD (1B)] [LEN (1B)] [PAYLOAD (0..32B)] [CRC16 Big-Endian (2B)]`
  - `VER = 0x1`, `TYPE`: `0x1=REQ`, `0x2=ACK`, `0x3=NACK`.
  - `CRC-16/CCITT-FALSE` (`Poly=0x1021`, `Init=0xFFFF`, `"123456789" -> 0x29B1`), tính từ `SOF` đến hết `PAYLOAD`.
  - Pha Read cố định **`FIXED_READ_LEN = 16 bytes`** (`SPI_PROTO_MAX_ACK_PAYLOAD = 9` trong `spi_proto.h`; `SH_MAX_ACK_PAYLOAD = 8` trong `slave_handler.c`; byte dư đệm `0xFF`).
- **REQ-FUNC-010 (Command & Error Code Table):**

| Mã `CMD` | Tên lệnh | `REQ` Payload | `ACK` Payload (`<= 6 bytes`, tổng khung `<= 13B <= 16B`) |
| :--- | :--- | :--- | :--- |
| `0x01` | `CMD_PING` | `LEN = 0` | `LEN = 1`: `[0x55]` |
| `0x02` | `CMD_GET_STAT` | `LEN = 0` | `LEN = 6`: `[m1_st, m1_sec, m2_st, m2_sec, rx_ok, rx_err]` |
| `0x03` | `CMD_BOOK` | `LEN = 1`: `[machine_id]` (`1..2`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x04` | `CMD_CANCEL` | `LEN = 1`: `[machine_id]` (`1..2`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x05` | `CMD_START` | `LEN = 2`: `[machine_id, dur_sec]` (`0`→`15s`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x06` | `CMD_EXTEND` | `LEN = 2`: `[machine_id, add_sec]` (`+10s`, `add_sec != 0`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x07` | `CMD_RESET` | `LEN = 1`: `[machine_id]` (`1..2`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x08` | `CMD_SET_MODE` | `LEN = 2`: `[use_rdy (0\|1), busy_delay_ms (0..200)]` | `LEN = 2`: `[use_rdy, busy_delay_ms]` |
| `0x09` | `CMD_ECHO` | `LEN = 1..32`: `[pattern...]` (`TEST FLOOD` gửi `24B` → `31B/khung`) | `LEN = 2`: `[echo_len, rx_overflow_u8]` |

  - `m*_st`: `0 = IDLE`, `1 = BOOKED`, `2 = WASHING`, `3 = DONE`.
  - `m*_sec`: `uint8_t` thời gian còn lại tính bằng giây (`0` khi `IDLE` hoặc `DONE`).
  - **`NACK` (`LEN = 1`: `[error_code]`):** `0x01 ERR_CRC`, `0x02 ERR_UNSUPPORTED_VER`, `0x03 ERR_UNKNOWN_CMD`, `0x04 ERR_INVALID_LEN`, `0x05 ERR_OUT_OF_RANGE`, `0x06 ERR_BUSY`, `0x07 ERR_EXEC_FAILED`.

- **REQ-FUNC-011 (Selective Retry, Slave Validation & Idempotency):**
  - `MASTER_SPI_XFER_TIMEOUT_MS = 50 ms`; `MASTER_SLAVE_RDY_TIMEOUT_MS = 300 ms`; tối đa `MASTER_MAX_RETRIES = 2` (tổng tối đa 3 lần gửi) giữ nguyên `SEQ`.
  - **Retry có chọn lọc:** Chỉ tự động Retry khi gặp Timeout (`TX_TIMEOUT`, `TIMEOUT`, `RX_TIMEOUT`), lỗi `BAD_SOF`/`BAD_FRAME`, lỗi khởi tạo SPI, hoặc nhận **`NACK(ERR_CRC)`**. **Không Retry** các `NACK` logic/nghiệp vụ (`ERR_BUSY`, `ERR_UNSUPPORTED_VER`, `ERR_UNKNOWN_CMD`, `ERR_INVALID_LEN`, `ERR_OUT_OF_RANGE`, `ERR_EXEC_FAILED`).
  - **Thứ tự kiểm tra trên MCU2 (`slave_handler.c`):** Nhận đủ khung → kiểm tra **`CRC-16`** → kiểm tra **`VER_TYPE == 0x11`** (lỗi trả `NACK(ERR_UNSUPPORTED_VER)`) → kiểm tra **Idempotency (`has_last_seq && last_seq == seq`)** (trùng thì trả lại `last_resp` cache, không tăng `rx_ok`/`rx_err`, không thực thi lại) → `execute()`. Nếu `CS` nhả lên `HIGH` khi khung đang ghép dở (`slave_handler_abort()`), tăng `rx_err` và reset FSM về `SLAVE_ST_WAIT_SOF`.

### 6.4. Laundry Controller, 2x RGB LED, 2x Pull-Up Button, OLED & STM32 Debug Console (MCU2)
- **REQ-FUNC-012 (2-Machine Non-Blocking FSM & Timers):**
  - Cập nhật mỗi `1000 ms` bằng phép trừ không dấu `(uint32_t)(now_ms - last_sec_ms) >= 1000U`:
    - `BOOKED`: giảm `rem_sec` từ `30s` về `0` → hết giờ tự giải phóng về `IDLE` và in `[TIMEOUT] M<id> BOOK EXPIRED -> IDLE`.
    - `WASHING`: giảm `rem_sec` về `0` → tự chuyển sang `DONE` và in `[DONE] M<id> WASHING FINISHED -> DONE`.
- **REQ-FUNC-013 (2 Physical Pull-Up Buttons — `SW1=PA8`, `SW2=PB15`):**
  - Quét mỗi `10 ms` (`IO_BTN_SCAN_MS`), xác nhận nhấn ổn định sau **`5` mẫu liên tiếp (`50 ms`)**, kích 1 lần theo cạnh nhấn xuống, kèm **cửa sổ lockout chống nhảy cóc `450 ms`** (`IO_BTN_LOCKOUT_MS`) sau mỗi lần đổi trạng thái (do timer, BLE hay nút nhấn):
    - `IDLE` → `BOOKED` (`30s`).
    - `BOOKED` → `WASHING` (`15s`).
    - `DONE` → `IDLE`.
    - `WASHING` → bỏ qua.
- **REQ-FUNC-014 (2x RGB LED Common Anode & OLED SSD1306):**
  - Quét luân phiên `bsp_laundry_rgb_mux_tick()` (`0.5 ms/kênh`, Active-Low); màu theo bảng mục 4.4 (`IDLE=Xanh lá`, `BOOKED=Đỏ`, `WASHING=Xanh dương`, `DONE=Xanh lá nháy 500 ms`).
  - OLED SSD1306 (`PB6/PB7`, `0x3C`) cập nhật không chặn trong `main()` khi `oled_dirty != 0` hoặc mỗi `250 ms` với dirty-page flush.
- **REQ-FUNC-015 (Dual-Console Structured Hex Log — `115200 bps`):**
  - **MCU1 (USB-UART0):** Luôn in `[TX_REQ]`, `[SPI_TX]`, `[SLAVE_RDY]`, `[SPI_RX]`, `[RESULT]`/`[STAT]`/`[RETRY]`/`[ERROR]`/`[TEST_IDEMP]`/`[TEST_BURST]`.
  - **MCU2 (`USART1` `PA9`, zero-malloc, zero-printf):** Luôn in `[SPI_RX]` (kèm `RESYNC skipped=...B` nếu có byte rác trước `0xA5`), `[TX_ACK]`/`[TX_NACK]`/`[IDEMP_CACHE]`/`[SPI_ERR]`, `[BTN]`, `[TIMEOUT]`, `[DONE]`.

---

## 7. Embedded Constraints & Verification
- **Zero `malloc`**, **Zero `float`** (kể cả khi vẽ hoạt ảnh OLED), **ISR siêu ngắn**, xóa cờ lỗi `OVR` trên SPI1 STM32, dùng phép trừ không dấu tránh tràn tick `uint32_t`.
- **Level 1 — Host C99 & Golden-Model Tests (`./tests/scripts/run_all_tests.sh`):**
  - `tests/host/test_core.c`: Unit test C99 thuần cho 6 module lõi (`ring_buffer`, `spi_proto`, `ble_cmd_parser`, `master_session`, `slave_handler`, `laundry_ctrl`).
  - `tests/host/test_wire_calc.c`: Đối chiếu khung Hex tính tay với `master_session.c`.
  - `tests/scripts/spi_golden_test.py` + `c_bridge.c`: Kiểm thử chéo code C của ESP32 ↔ STM32 trên bus SPI ảo và xuất biên bản `build/spi_golden_test.log`.
- **Level 2 — Dual-Console & Python HIL (`tests/hil/hil_test_runner.py`):** Đọc song song 2 cổng serial, tự bắt và kiểm chứng lại `CRC-16/CCITT-FALSE` của mọi khung Hex từ cả 2 MCU khi chạy kịch bản BLE + nút bấm vật lý + 2 LED RGB + hoạt ảnh OLED + 6 lệnh `TEST` + rút/cắm dây `MISO`.
