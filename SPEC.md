# Spec: Dual-MCU Smart Shared Laundry Manager — BLE-to-SPI System (V3.1)

## 1. Objective
Thiết kế và xây dựng hệ thống **Dual-MCU quản lý 2 máy giặt dùng chung tại ký túc xá / chung cư** qua **BLE → Custom SPI Protocol** cho đồ án môn *Giao tiếp và thu thập dữ liệu máy tính* (**thời lượng 2 tuần**, mục tiêu điểm **9–10/10 + Bonus**):

- **Bối cảnh ứng dụng thực tiễn (Bonus):** Thay vì phải xuống tận phòng giặt để kiểm tra máy trống, sinh viên/cư dân mở điện thoại (**Simplicity Connect**) kết nối BLE với **MCU1 (ESP32-WROOM-32D)** để xem trạng thái + thời gian còn lại của **2 máy giặt (`M1`, `M2`)**, đặt trước máy đang trống (`BOOK`), hủy đặt (`CANCEL`), bắt đầu/gia hạn chu trình giặt (`START`/`EXT`) hoặc xác nhận lấy đồ (`RESET`). **MCU1** đóng gói lệnh qua giao thức nhị phân SPI tự thiết kế gửi sang **MCU2 (STM32F103C8T6 Bare-metal)**. **MCU2** chạy máy trạng thái độc lập cho 2 máy giặt (`IDLE → BOOKED → WASHING → DONE`), điều khiển **2 LED RGB (Dương chung)** báo trạng thái trực quan, đọc **2 nút bấm vật lý Pull-Up có chống dội (`SW1=PB15`, `SW2=PA8`)** mô phỏng thao tác tại máy giặt, đếm ngược thời gian bằng `SysTick` và hiển thị lên **màn hình OLED 0.96" SSD1306 (128×64, I2C)**. Cả 2 MCU xuất log chi tiết ra PC Serial Console để đối chiếu trực tiếp khi demo.
- **Đáp ứng trọn vẹn thang điểm giảng viên:**
  - *Phần không dây (BLE):* ESP32-WROOM-32D chạy BLE Advertiser (`LAUNDRY_BLE`), smartphone dùng **Simplicity Connect** làm Scanner gửi toàn bộ lệnh điều khiển, nhận phản hồi Notify và in kết quả ra PC Console.
  - *Mức 7–8đ (Bắt buộc):* Truyền thông có dây **SPI** giữa 2 MCU sử dụng **Interrupt** và **Circular Buffer** tự cài đặt.
  - *Mức 9–10đ (Nâng cao):* **Custom Binary SPI Transaction Protocol** (tham khảo tư duy framing & kiểm tra lỗi từ *UART: A Hardware Communication Protocol* — Analog Devices, Analog Dialogue Vol. 54, No. 4): `SOF`, `VER_TYPE`, `SEQ`, `CMD`, `LEN`, `PAYLOAD`, `CRC-16/CCITT-FALSE`, `ACK/NACK`, `Timeout/Retry`, Idempotency theo `SEQ` (retry lệnh `BOOK` không bị báo nhầm `ERR_BUSY`), phân biệt pha Write/Read theo `MOSI[0]`, kèm **6 lệnh Fault Injection (`TEST CRC`, `TEST IDEMP`, `TEST NOISE`, `TEST VER`, `TEST CMD`, `TEST BURST`)**.

---

## 2. System Topology & End-to-End Flow

### 2.1. Sơ đồ kiến trúc hệ thống (System Topology)

```mermaid
flowchart LR
    PHONE["Smartphone App\n(Simplicity Connect BLE Scanner)"]
    PC1["PC Console 1\n(ESP32 USB-UART0, 115200)"]
    PC2["PC Console 2\n(STM32 PA9 -> USB-TTL, 115200)"]

    subgraph MCU1["MCU1: ESP32-WROOM-32D (ESP-IDF v5.x)"]
        BLE["NimBLE Advertiser\nLAUNDRY_BLE"]
        CORE1["ble_cmd_parser + master_session\n+ spi_proto (CRC-16, Retry, TEST)"]
        SPIM["VSPI Master (250 kHz, Mode 0)\nqueue_trans + TX/RX RingBuffer"]
        BLE --> CORE1 --> SPIM
    end

    subgraph MCU2["MCU2: STM32F103C8T6 (100% Bare-metal)"]
        SPIS["SPI1 Slave ISR + EXTI4 (CS)\nTX/RX RingBuffer + PB0 SLAVE_RDY"]
        CORE2["slave_handler (Idempotency)\n+ spi_proto + laundry_ctrl (2x FSM)"]
        IO["GPIO Driver + SysTick 1ms Timer\n(2x RGB LED + 2x Debounced Button)"]
        DISP["Soft-I2C + OLED Driver\n(SSD1306 128x64)"]
        SPIS --> CORE2
        CORE2 --> IO
        CORE2 --> DISP
    end

    M1["Washer #1\nRGB1 (PB12/13/14) + SW1 (PA8)"]
    M2["Washer #2\nRGB2 (PB5/8/9) + SW2 (PB15)"]
    OLED["OLED 0.96'' SSD1306 I2C\n(PB6 SCL / PB7 SDA, 0x3C)"]

    PHONE <-->|"BLE GATT Write / Notify"| BLE
    CORE1 -->|"Structured Log"| PC1
    SPIM <-->|"SCK, MOSI, MISO, CS, SLAVE_RDY + 5V/GND"| SPIS
    IO <--> M1
    IO <--> M2
    DISP -->|"I2C 3.3V"| OLED
    CORE2 -->|"USART1 TX Log"| PC2
```

### 2.2. Lưu đồ giao dịch SPI 2 pha & Vòng đời điều khiển qua App

```mermaid
sequenceDiagram
    participant Phone as Smartphone App (Simplicity Connect)
    participant ESP as MCU1 (ESP32-WROOM-32D Master)
    participant STM as MCU2 (STM32F103C8T6 Slave)
    participant HW as 2x RGB LED + OLED SSD1306
    participant PC as Dual PC Console

    Phone->>ESP: BLE GATT Write ("BOOK 1")
    ESP->>PC: [Console 1] [BLE] RX_CMD -> [TX_REQ] SEQ=k CMD=BOOK
    Note over ESP: ble_cmd_parse() -> spi_proto_encode() -> TX RingBuffer

    rect rgb(235, 245, 255)
        Note over ESP,STM: Pha 1: SPI Write Phase (MOSI[0] = 0xA5)
        ESP->>STM: Pull CS LOW (delay 60 us)
        ESP->>STM: Clock REQ [0xA5, 0x11, SEQ, 0x03, 0x01, 0x01, CRC16]
        STM-->>STM: SPI1_IRQn (RXNE) pushes bytes into RX RingBuffer
        ESP->>STM: Release CS HIGH (triggers STM32 EXTI4)
    end

    STM->>STM: FSM Parser checks SOF/VER/LEN/CRC16 & Idempotency (SEQ)
    STM->>HW: M1 IDLE -> BOOKED (RGB1 = YELLOW, OLED M1 = Lock + 30s)
    STM->>PC: [Console 2] [SPI_RX] SEQ=k CMD=BOOK M1 -> BOOKED (30s) -> TX_ACK
    STM->>STM: Preload 0xA5 into SPI1->DR, enable TXEIE
    STM->>ESP: Pull SLAVE_RDY HIGH (PB0 -> GPIO27 EXTI Rising)

    rect rgb(235, 255, 240)
        Note over ESP,STM: Pha 2: SPI Read Phase (FIXED_READ_LEN = 16 bytes, MOSI[0] = 0xFF)
        ESP->>STM: Pull CS LOW (delay 60 us)
        ESP->>STM: Clock 16 dummy bytes (0xFF)
        STM->>ESP: MISO returns ACK [M1, BOOKED, 30s] + 0xFF padding
        ESP->>STM: Release CS HIGH -> EXTI4 sets SLAVE_RDY LOW & resets FSM
    end

    ESP->>PC: [Console 1] [RESULT] SEQ=k CMD=BOOK M1=BOOKED(30s) RTT=6ms
    ESP-->>Phone: BLE Notify ("M1 BOOKED 30s")

    Note over Phone,HW: Người dùng thao tác trên App để bắt đầu giặt (không cần nút bấm)
    Phone->>ESP: BLE GATT Write ("START 1")
    ESP->>STM: SPI 2-Phase Transaction (CMD_START M1, 15s)
    STM->>HW: M1 BOOKED -> WASHING (RGB1 = BLUE, OLED M1 = Spinning Drum 5 FPS)
    STM-->>ESP: ACK [M1, WASHING, 15s]
    ESP-->>Phone: BLE Notify ("M1 WASH 15s")

    Note over STM,HW: Sau 15s đếm ngược bằng SysTick -> tự chuyển DONE
    STM->>HW: M1 WASHING -> DONE (RGB1 = BLINK MAGENTA, OLED M1 = Checkmark)
    Phone->>ESP: BLE GATT Write ("RESET 1")
    ESP->>STM: SPI 2-Phase Transaction (CMD_RESET M1)
    STM->>HW: M1 DONE -> IDLE (RGB1 = GREEN, OLED M1 = FREE)
```

### 2.3. Máy trạng thái của từng máy giặt (`laundry_ctrl` — 2 máy độc lập, điều khiển qua App BLE & nút bấm vật lý)

```mermaid
stateDiagram-v2
    [*] --> IDLE: Boot (RGB = GREEN)
    IDLE --> BOOKED: App BLE "BOOK id" OR Button pressed (SW1/SW2)
    IDLE --> WASHING: App BLE "START id [sec]" (RGB = BLUE, 15s)
    BOOKED --> IDLE: App BLE "CANCEL id" OR hold timeout 30s (RGB = GREEN)
    BOOKED --> WASHING: Button pressed (SW1/SW2) OR App BLE "START id [sec]" (RGB = BLUE, 15s)
    WASHING --> WASHING: App BLE "EXT id" (+10s, max 240s)
    WASHING --> DONE: Countdown reaches 0s (RGB = BLINK)
    WASHING --> IDLE: App BLE "RESET id" (Emergency/admin stop)
    DONE --> IDLE: Button pressed (SW1/SW2) OR App BLE "RESET id" (Collect clothes)
```

---

## 3. Tech Stack & Module Ownership (Nhóm 3 người — 2 tuần)

### Tech Stack
| Thành phần | Công nghệ / Công cụ |
| :--- | :--- |
| **MCU1 Firmware** | **ESP32-WROOM-32D**, **ESP-IDF v5.x**, NimBLE BLE Stack, VSPI Master (interrupt/queue mode), FreeRTOS |
| **MCU2 Firmware** | **STM32F103C8T6** (72 MHz), **Bare-metal C99 (CMSIS + Register-level)**, `arm-none-eabi-gcc` |
| **Display & Indicators** | **2× LED RGB** (báo máy trống/trạng thái) + **OLED 0.96" SSD1306 128×64 I2C** (hoạt ảnh 2 máy giặt) |
| **Shared Core Libraries** | Portable C99 (`stdint.h`, `stdbool.h`, `stddef.h`), zero vendor dependencies |
| **Testing & Verification** | **Host Self-Test C99 thuần (`tests/host/test_core.c`, 0 thư viện ngoài)** + **Python HIL Monitor (`tests/hil/hil_test_runner.py`)** + **Simplicity Connect + Dual Serial Console** |

### Phân chia quyền sở hữu (Nhóm 3 người)
| Thành viên | Phạm vi sở hữu | Trách nhiệm chính |
| :--- | :--- | :--- |
| **Dev 1 (MCU1 — ESP32)** | `shared/*/spi_proto.*`, `shared/*/ble_cmd_parser.*`, `shared/*/master_session.*`, `hal/common/hal_time.h`, `hal/mcu1/*`, `firmware/mcu1_esp32/` | NimBLE `LAUNDRY_BLE`, parser 7 lệnh nghiệp vụ 2 máy giặt (`1..2`) + 6 lệnh `TEST`, SPI Master FSM + Retry/Fault Injection, Console 1 |
| **Dev 2 (MCU2 — STM32)** | `shared/*/ring_buffer.*`, `shared/*/slave_handler.*`, `shared/*/laundry_ctrl.*`, `hal/mcu2/*`, `firmware/mcu2_stm32/` | Circular Buffer SPSC, SPI1 Slave ISR + `EXTI4`, FSM quản lý 2 máy giặt + timer đếm ngược (không nút bấm), 2 LED RGB, **OLED SSD1306 hoạt ảnh máy giặt (`PB6/PB7`)**, `USART1` Console 2 |
| **Dev 3 (QA / Test Engineer)** | `tests/host/`, `tests/hil/`, kịch bản kiểm thử & báo cáo test | Viết & mở rộng `test_core.c` (C99 thuần kiểm tra `ring_buffer`, `spi_proto`, `ble_cmd_parser`, `slave_handler`, `laundry_ctrl`), viết script Python `hil_test_runner.py` đọc log 2 MCU, kiểm thử BLE App + 2 LED RGB + hoạt ảnh OLED + 6 lệnh `TEST` Fault-Injection & tổng hợp báo cáo |

---

## 4. Hardware Wiring, Pinout & Display (Toàn bộ 3.3V — 2 LED RGB Dương chung + 2 Nút bấm Pull-Up)

### 4.1. Danh sách linh kiện cần mua (BOM)
| STT | Linh kiện | SL | Ghi chú |
| :-: | :--- | :-: | :--- |
| 1 | **ESP32-WROOM-32D DevKit v1** + cáp USB dữ liệu | 1 | MCU1 (BLE `LAUNDRY_BLE` + SPI Master + Console 1 + Nguồn 5V chung) |
| 2 | **STM32F103C8T6 Blue Pill** | 1 | MCU2 (SPI Slave + quản lý 2 máy giặt + OLED + Console 2) |
| 3 | **Mạch nạp ST-Link V2** | 1 | Nạp & debug STM32 qua SWD (`PA13/PA14`, chỉ cắm 3 dây bỏ `3.3V`) |
| 4 | **LED RGB 4 chân (Common Anode — Dương chung)** | 2 | Báo trạng thái & máy trống trực quan cho Máy 1 và Máy 2 |
| 5 | **Điện trở hạn dòng 220Ω – 330Ω** | 2–6 | Hạn dòng cho LED RGB (khuyến nghị 6 con cho 6 chân màu; nếu dùng 1 trở chung/LED ở chân dương vẫn an toàn) |
| 6 | **Nút bấm Tactile Switch (Pull-Up về GND)** | 2 | `SW1 = PB15` (Máy 1), `SW2 = PA8` (Máy 2) — dùng Pull-Up nội hoặc trở kéo lên `4.7kΩ–10kΩ` lên `3.3V` |
| 7 | **OLED 0.96" SSD1306 I2C (128×64, `0x3C`, 3.3V)** *(Bắt buộc)* | 1 | Nối `PB6/PB7`, hiển thị trạng thái / hoạt ảnh 2 máy giặt + đếm ngược |
| 8 | **Mạch USB-TTL (CP2102 hoặc CH340, chọn mức 3.3V)** | 1 | Xem log Console 2 của STM32 (`PA9`) song song ESP32 |
| 9 | **Breadboard / Bo đục lỗ + Dây jumper** | 1 bộ | Đấu nối 3.3V, nối chung `GND` toàn hệ thống |

> **Lưu ý LED RGB (Common Anode — Dương chung):** Chân chung (chân dài nhất) của cả 2 LED RGB nối lên **`3.3V`** của STM32 Blue Pill; 3 chân màu nối qua trở `220Ω–330Ω` vào chân GPIO STM32. Logic điều khiển là **Active-Low** (xuất `LOW (0)` là sáng, `HIGH (1)` là tắt — Dev 2 đặt `#define BSP_RGB_ACTIVE_LOW (1U)` trong `bsp_laundry_io.h`).

### 4.2. Sơ đồ kết nối dây tổng thể (ESP32-WROOM-32D ↔ STM32F103C8T6)

```mermaid
flowchart LR
    subgraph ESP["ESP32-WROOM-32D DevKit (MCU1)"]
        E18["GPIO18 (VSPI SCK)"]
        E23["GPIO23 (VSPI MOSI)"]
        E19["GPIO19 (VSPI MISO)"]
        E05["GPIO5 (Manual CS)"]
        E27["GPIO27 (SLAVE_RDY IN)"]
        E5V["VIN / 5V (từ USB)"]
        EGND["GND"]
    end

    subgraph STM["STM32F103C8T6 Blue Pill (MCU2)"]
        PA5["PA5 (SPI1_SCK)"]
        PA7["PA7 (SPI1_MOSI)"]
        PA6["PA6 (SPI1_MISO)"]
        PA4["PA4 (SPI1_NSS + EXTI4)"]
        PB0["PB0 (SLAVE_RDY OUT)"]
        S5V["5V (vào LDO 3.3V)"]
        SGND["GND"]
        S3V3["3.3V (nuôi OLED)"]

        PB589["PB5(R1) / PB8(G1) / PB9(B1)"]
        PB1214["PB12(R2) / PB13(G2) / PB14(B2)"]
        SW12["PB15 (SW1) / PA8 (SW2)"]
        PB67["PB6 (SCL) / PB7 (SDA)"]
        PA9["PA9 (USART1_TX)"]
        SWD["PA13 (SWDIO) / PA14 (SWCLK)"]
    end

    E18 --> PA5
    E23 --> PA7
    PA6 --> E19
    E05 --> PA4
    PB0 --> E27
    E5V -->|"Nguồn 5V chung"| S5V
    EGND --- SGND

    PB589 --> RGB1["LED RGB #1 (Washer 1)\nDương chung -> 3.3V"]
    PB1214 --> RGB2["LED RGB #2 (Washer 2)\nDương chung -> 3.3V"]
    SW12 <--> BTNS["2x Nút bấm Pull-Up\nSW1(PB15), SW2(PA8) -> GND"]
    PB67 --> OLED["OLED 0.96'' SSD1306\nVCC->3.3V, GND->GND"]
    S3V3 --> OLED
    PA9 --> USBTTL["USB-TTL 3.3V (RXD)\nGND->GND (Console 2)"]
    SWD <--> STLINK["ST-Link V2 (3 dây)\nSWDIO, SWCLK, GND (bỏ 3.3V)"]
```

### 4.3. Bảng đấu chân chi tiết (Không đụng JTAG `PA15/PB3/PB4`, USB `PA11/PA12`, `BOOT1 PB2`)

| Nhóm tín hiệu | MCU1 (`ESP32-WROOM-32D`) | MCU2 (`STM32F103C8T6`) | Chiều / Ghi chú đấu dây |
| :--- | :--- | :--- | :--- |
| **SPI SCK** | `GPIO18` (VSPI) | `PA5` (`SPI1_SCK`) | Master → Slave, Mode 0 (`CPOL=0, CPHA=0`), `250 kHz` |
| **SPI MOSI** | `GPIO23` (VSPI) | `PA7` (`SPI1_MOSI`) | Master → Slave |
| **SPI MISO** | `GPIO19` (VSPI) | `PA6` (`SPI1_MISO`) | Slave → Master |
| **SPI CS** | `GPIO5` (Output) | `PA4` (`SPI1_NSS` + `EXTI4`) | Active-Low, kéo LOW trễ `60 µs` trước xung SCK đầu |
| **SLAVE_RDY** | `GPIO27` (Input Pull-Down + EXTI Rising) | `PB0` (Output Push-Pull) | Slave → Master, Active-High, khởi tạo `LOW` |
| **Nguồn 5V chung** | `VIN` / `5V` | `5V` | Cấp nguồn trực tiếp từ USB ESP32 sang LDO 3.3V của Blue Pill |
| **Common GND** | `GND` | `GND` | **Bắt buộc nối chung** ESP32, STM32, OLED, USB-TTL, 2 LED RGB |
| **Washer #1 (RGB 1 + SW1)** | — | `PB12 (R1)`, `PB13 (G1)`, `PB14 (B1)`, **`PA8 (SW1)`** | LED Dương chung (`3.3V`, Active-Low); `SW1` Input Pull-Up nối về `GND` |
| **Washer #2 (RGB 2 + SW2)** | — | `PB5 (R2)`, `PB8 (G2)`, `PB9 (B2)`, **`PB15 (SW2)`** | LED Dương chung (`3.3V`, Active-Low); `SW2` Input Pull-Up nối về `GND` |
| **OLED SSD1306** | — | `PB6 (SCL)`, `PB7 (SDA)`, `3.3V`, `GND` | Soft-I2C Open-Drain, địa chỉ `0x3C`, nguồn `3.3V` từ Blue Pill |
| **Heartbeat LED** | — | `PC13` (Onboard) | Nháy chậm mỗi `1s` báo STM32 đang hoạt động |
| **PC Console 1** | Cáp USB-UART0 (`115200 bps`) | — | Cấp nguồn toàn mạch + Log BLE, SPI Master, Kết quả, Báo cáo Test |
| **PC Console 2** | — | `PA9` (`USART1_TX`, `115200 bps`) | Nối vào `RXD` của USB-TTL (`3.3V`), nối chung `GND` (bỏ trống `VCC`) |
| **Flash / Debug** | Cáp USB | `PA13 (SWDIO)`, `PA14 (SWCLK)` | Nạp bằng ST-Link V2: **chỉ nối 3 dây `SWDIO`, `SWCLK`, `GND`** (không nối `3.3V`) |

> **An toàn nguồn (Quan trọng — chế độ 1 cáp USB ESP32 cấp nguồn 5V chung):**
> - Đấu thẳng **`VIN / 5V` (ESP32) → `5V` (STM32)** và **`GND ↔ GND`**; **KHÔNG nối chập 2 chân `3.3V`** giữa ESP32 và STM32 (mỗi bo tự dùng IC ổn áp 3.3V riêng).
> - Khi cắm **ST-Link V2** để nạp code STM32 (lúc ESP32 đang cắm USB): **CHỈ nối 3 dây `SWDIO`, `SWCLK`, `GND`**, tuyệt đối **không cắm dây `3.3V` của ST-Link V2**.
> - **KHÔNG cắm cáp Micro-USB vào Blue Pill** và **KHÔNG nối chân `VCC` của USB-TTL** vào STM32 khi đang dùng nguồn từ ESP32.
> - Sau khi hàn xong, đo nhanh chân `3.3V` trên Blue Pill đảm bảo đạt `3.25V–3.35V`. Giữ 5 dây SPI (`SCK/MOSI/MISO/CS/SLAVE_RDY`) ngắn (`<= 15 cm`).

### 4.4. Bảng quy ước màu 2 LED RGB (nhìn từ xa biết ngay máy nào trống)
| Trạng thái máy giặt | Mã enum | Màu LED RGB (`R, G, B`) | Ý nghĩa |
| :--- | :---: | :--- | :--- |
| `LAUNDRY_ST_IDLE` | `0` | **Xanh lá** `(0, 1, 0)` | **Máy đang trống**, sẵn sàng đặt (`BOOK`) hoặc giặt ngay (`START`) trên App |
| `LAUNDRY_ST_BOOKED` | `1` | **Vàng** `(1, 1, 0)` | Đã có người đặt qua App (giữ chỗ `30s`, quá hạn tự trả về `IDLE`) |
| `LAUNDRY_ST_WASHING` | `2` | **Xanh dương** `(0, 0, 1)` | Đang chạy chu trình giặt (đếm ngược timer) |
| `LAUNDRY_ST_DONE` | `3` | **Tím nháy** `(1, 0, 1)` nháy `500 ms` | Đã giặt xong, chờ người dùng xác nhận lấy đồ bằng `RESET <1\|2>` trên App |

### 4.5. Thiết kế giao diện & Hoạt ảnh máy giặt trên OLED SSD1306 (128×64)
Màn hình `128×64` chia làm **thanh tiêu đề** (`12 px`) và **2 khung máy giặt song song** (`M1`: `x = 0..63`, `M2`: `x = 64..127`):

```text
+----------------------------------+
| LAUNDRY KTX        OK:12   E:0   |  <- Header (y=0..11) + đường kẻ ngang
|---------------+------------------|
|  M1  [FREE]   |  M2  [WASH 12s]  |  <- Tên máy + trạng thái & giây còn lại
|   +-------+   |   +-------+      |
|   |..   o |   |   |..   o |      |  <- Vỏ máy giặt cửa ngang (~28x30 px)
|   | (   ) |   |   | (~o~) |      |  <- Lồng giặt tròn có hoạt ảnh theo state
|   +-------+   |   +-------+      |
|   [_______]   |   [####___]      |  <- Thanh tiến độ giặt / giữ chỗ
+----------------------------------+
```

**Đặc tả 4 hoạt ảnh lồng giặt (dùng bitmap tĩnh trong Flash — `0 float`, không chặn SPI):**
- **`IDLE` (`FREE`):** Lồng giặt tròn **trống rỗng, đứng yên**, thanh tiến độ rỗng → nhận biết ngay máy đang trống khớp với LED RGB xanh lá.
- **`BOOKED` (`BOOK <sec>s`):** Hiện **biểu tượng ổ khóa / đồng hồ cát nhấp nháy** (`500 ms`) bên trong lồng giặt + thanh tiến độ giảm dần theo `30s` giữ chỗ.
- **`WASHING` (`WASH <sec>s`):** **Hoạt ảnh 4 frame lồng giặt xoay tròn liên tục** (`200 ms/frame` ≈ `5 FPS`): mảng bitmap tĩnh `const uint8_t drum_anim[4][...]` vẽ cánh đảo đồ & sóng bọt nước xoay `0° → 90° → 180° → 270°` + thanh tiến độ tăng dần theo thời gian giặt.
- **`DONE` (`DONE`):** Hiện **dấu tích `✓` nhấp nháy** (`500 ms`) bên trong lồng giặt báo đã giặt xong, chờ lệnh `RESET` trên App.
- **Tối ưu hiệu năng Bare-metal:** Cập nhật OLED theo cờ `oled_dirty` hoặc chu kỳ animation `200 ms` trong `main()` (chỉ đẩy I2C khi có thay đổi trạng thái/giây hoặc có máy đang ở `WASHING`/`BOOKED`/`DONE`), tuyệt đối không gọi I2C trong ISR.

---

## 5. Project Structure (V3.1)

```text
.
├── SPEC.md                                 # Đặc tả nguồn sự thật duy nhất (V3.1 — 2 Máy giặt + OLED hoạt ảnh)
├── README.md                               # Hướng dẫn build, pinout & phân công
├── docs/                                   # Hướng dẫn chi tiết Dev 1/2/3 (Mermaid) + PDF tham khảo
│   ├── dev1-esp32-work-guide.md
│   ├── dev2-stm32-work-guide.md
│   ├── dev3-qa-test-work-guide.md
│   └── uart-a-hardware-communication-protocol.pdf
├── shared/                                 # Thư viện C99 thuần dùng chung MCU1, MCU2 và Host Self-Test
│   ├── CMakeLists.txt
│   ├── include/
│   │   ├── ring_buffer.h                   # Dev 2: Static SPSC Circular Buffer (>= 128 B)
│   │   ├── spi_proto.h                     # Dev 1: Custom Binary SPI Protocol V3.1 + CRC-16
│   │   ├── ble_cmd_parser.h                # Dev 1: Parse 7 lệnh 2 máy giặt (1..2) + 6 lệnh TEST
│   │   ├── master_session.h                # Dev 1: SPI Master 2-pha FSM + Retry + Fault Injection
│   │   ├── slave_handler.h                 # Dev 2: SPI Slave FSM + Idempotency cache
│   │   └── laundry_ctrl.h                  # Dev 2: FSM 2 máy giặt + timer đếm ngược + animation tick + stats
│   └── src/
│       ├── ring_buffer.c
│       ├── spi_proto.c
│       ├── ble_cmd_parser.c
│       ├── master_session.c
│       ├── slave_handler.c
│       └── laundry_ctrl.c
├── hal/                                    # Header giao diện phần cứng (Link-Time Seam)
│   ├── CMakeLists.txt
│   ├── common/
│   │   └── hal_time.h                      # Dev 1: uint32_t hal_time_get_ms(void)
│   ├── mcu1/
│   │   ├── hal_spi_master.h                # Dev 1: VSPI non-blocking + CS + SLAVE_RDY + RB
│   │   ├── hal_console.h                   # Dev 1: PC Console 1 (USB-UART0)
│   │   └── hal_ble_notify.h                # Dev 1: BLE Status Characteristic Notify
│   └── mcu2/
│       ├── hal_spi_slave.h                 # Dev 2: SPI1 Slave ISR + TX/RX RB + SLAVE_RDY
│       ├── hal_laundry_io.h                # Dev 2: 2x LED RGB (R/G/B) + Heartbeat PC13 (không nút bấm)
│       ├── hal_oled.h                      # Dev 2: OLED SSD1306 128x64 (hoạt ảnh 2 máy giặt + tiến độ)
│       └── hal_uart_log.h                  # Dev 2: In log STM32 ra USART1 (PA9)
├── firmware/
│   ├── mcu1_esp32/                         # ESP-IDF v5.x (ESP32-WROOM-32D: NimBLE + VSPI + EXTI + Console 1)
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
│       ├── startup/startup_stm32f103xb.s
│       ├── third_party/cmsis/
│       └── src/
│           ├── main.c
│           ├── bsp_rcc_systick.c/.h        # Clock 72 MHz + SysTick 1 ms
│           ├── bsp_spi_slave.c/.h          # SPI1 Slave ISR + EXTI4 (CS) + PB0 (SLAVE_RDY)
│           ├── bsp_laundry_io.c/.h         # 2x RGB LED (PB5/8/9, PB12/13/14) + PC13 Heartbeat
│           ├── bsp_i2c_bus.c/.h            # Soft-I2C Open-Drain (PB6/PB7) cho OLED
│           ├── bsp_oled.c/.h               # OLED SSD1306 (0x3C) + bitmap hoạt ảnh 2 máy giặt
│           └── bsp_uart_log.c/.h           # USART1 TX (PA9, 115200 bps) cho Console 2
└── tests/                                  # Kiểm thử gọn nhẹ (không dùng CppUTest)
    ├── host/
    │   └── test_core.c                     # Self-test C99 thuần (assert, 1 lệnh gcc)
    └── hil/
        ├── hil_test_runner.py              # Script Python đọc log song song 2 MCU & lưu báo cáo
        └── requirements.txt
```

---

## 6. Functional Requirements

### 6.1. Wireless Subsystem — BLE & PC Console 1 (MCU1)
- **REQ-FUNC-001 (BLE Roles):** MCU1 (`ESP32-WROOM-32D`) chạy BLE Peripheral / Advertiser tên **`LAUNDRY_BLE`**. Smartphone chạy **Simplicity Connect** (hoặc nRF Connect) làm Scanner và là **giao diện điều khiển duy nhất của người dùng**.
- **REQ-FUNC-002 (GATT Service):** 1 Custom GATT Service gồm Command Characteristic (`Write` / `Write Without Response`) và Status Characteristic (`Read`, `Notify`).
- **REQ-FUNC-003 (BLE Business Commands — 2 Washing Machines):** Không phân biệt hoa/thường, cắt khoảng trắng/`\r\n`, parser nhận `(const uint8_t *data, size_t len)` tối đa `32 bytes`:
  - `PING` — Kiểm tra kết nối SPI giữa 2 MCU.
  - `STAT` — Xem trạng thái & thời gian còn lại (giây) của cả 2 máy giặt (`M1`, `M2`) + bộ đếm gói SPI `OK/ERR`.
  - `BOOK <1..2>` — Đặt trước máy giặt `1` hoặc `2` (yêu cầu máy đang `IDLE`, giữ chỗ `30s`; nếu máy bận trả `NACK(ERR_BUSY)`).
  - `CANCEL <1..2>` — Hủy đặt trước cho máy đang `BOOKED` → trả về `IDLE`.
  - `START <1..2> [5..240]` — Bắt đầu chu trình giặt trên App cho máy đang `IDLE` hoặc `BOOKED` với thời gian `5..240s` (bỏ trống mặc định `15s` để dễ demo).
  - `EXT <1..2>` — Gia hạn thêm `+10s` cho máy đang `WASHING` (kẹp tối đa `240s`).
  - `RESET <1..2>` — Xác nhận đã lấy đồ (từ `DONE`) hoặc dừng khẩn cấp (từ `WASHING`) → đưa máy về `IDLE`.
- **REQ-FUNC-004 (BLE SPI Protocol Fault-Injection Test Commands — chạy cục bộ trên MCU1):**
  - `TEST CRC` — Đảo 1 bit CRC ở lần gửi đầu của `PING` để chứng minh STM32 trả `NACK(ERR_CRC)` và ESP32 tự Retry giữ nguyên `SEQ` thành công.
  - `TEST IDEMP [1..2]` — Gửi lệnh `BOOK <id>` (mặc định máy `1`) thành công rồi **tự gửi trùng lại đúng khung `SEQ` cũ lần 2** để chứng minh STM32 trả ACK cache (không báo lỗi nhầm `ERR_BUSY`).
  - `TEST NOISE` — Gửi `4 byte` rác (`0x00 0xFF 0x12 0x34`) ngay trước khung `PING` (`0xA5 ...`) để chứng minh FSM Resync của STM32.
  - `TEST VER` — Gửi khung sai phiên bản (`VER = 0x02`) để chứng minh STM32 trả `NACK(ERR_UNSUPPORTED_VER)` và Master không retry.
  - `TEST CMD` — Gửi khung hợp lệ CRC nhưng mã lệnh lạ (`CMD = 0x7F`) để chứng minh `NACK(ERR_UNKNOWN_CMD)`.
  - `TEST BURST [1..50]` — Bắn liên tiếp `N` gói `PING` (mặc định `20`) kiểm tra tải Interrupt + Circular Buffer và in thống kê `OK/FAIL`, `RTT min/avg/max`.
- **REQ-FUNC-005 (Invalid Input, Queue & Re-advertising):**
  - Cú pháp sai, ID máy ngoài `1..2` (`BOOK 3`, `BOOK 0`, `BOOK -1`), thời gian ngoài `5..240`, hoặc `> 32 bytes` → chặn ở ESP32, in `[ERROR] BLE_PARSE`.
  - Hàng đợi tĩnh `4` lệnh trên MCU1; đầy → in `[WARN] BUSY`.
  - Tự phát quảng bá BLE lại trong `<= 1000 ms` sau khi điện thoại ngắt kết nối.

### 6.2. Wired SPI Driver & Circular Buffer (Mức 7–8đ)
- **REQ-FUNC-006 (SPI Bus):** Mode 0 (`CPOL=0, CPHA=0`), 8-bit, MSB First, mặc định `250 kHz`, Manual `CS` (`>= 50 µs` setup time, dùng `60 µs`), `SLAVE_RDY` EXTI cạnh lên.
- **REQ-FUNC-007 (Interrupt-Driven SPI):**
  - MCU2 dùng ngắt `SPI1_IRQn` (`RXNE`, `TXE`, `ERR`) nối trực tiếp Circular Buffer + `EXTI4` cạnh lên `CS`. Cấm polling SPI trong `main()`.
  - MCU1 dùng `spi_device_queue_trans()` + `post_cb` + `spi_device_get_trans_result()` kết hợp TX/RX Circular Buffer.
- **REQ-FUNC-008 (Static Circular Buffer):** Cấp phát tĩnh, dung lượng lũy thừa của 2 (`>= 128 bytes`), SPSC an toàn giữa ISR và main loop; đầy thì drop byte mới và tăng `overflow_count`.

### 6.3. Custom Binary SPI Transaction Protocol V3.1 (Mức 9–10đ)
- **REQ-FUNC-009 (Binary Frame Layout):**
  - `[SOF=0xA5 (1B)] [VER_TYPE (1B)] [SEQ (1B)] [CMD (1B)] [LEN (1B)] [PAYLOAD (0..32B)] [CRC16 Big-Endian (2B)]`
  - `VER = 0x1`, `TYPE`: `0x1=REQ`, `0x2=ACK`, `0x3=NACK`.
  - `CRC-16/CCITT-FALSE` (`Poly=0x1021`, `Init=0xFFFF`, `"123456789" -> 0x29B1`), tính từ `SOF` đến hết `PAYLOAD`.
  - Pha Read cố định **`FIXED_READ_LEN = 16 bytes`** (mọi `ACK`/`NACK` có `LEN <= 6 bytes`, tổng khung `<= 13B <= 16B`, byte dư đệm `0xFF`).
- **REQ-FUNC-010 (Command & Error Code Table V3.1):**

| Mã `CMD` | Tên lệnh | `REQ` Payload | `ACK` Payload (`<= 6 bytes`, tổng khung `<= 13B <= 16B`) |
| :--- | :--- | :--- | :--- |
| `0x01` | `CMD_PING` | `LEN = 0` | `LEN = 1`: `[0x55]` |
| `0x02` | `CMD_GET_STAT` | `LEN = 0` | `LEN = 6`: `[m1_st, m1_sec, m2_st, m2_sec, rx_ok, rx_err]` |
| `0x03` | `CMD_BOOK` | `LEN = 1`: `[machine_id]` (`1..2`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x04` | `CMD_CANCEL` | `LEN = 1`: `[machine_id]` (`1..2`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x05` | `CMD_START` | `LEN = 2`: `[machine_id, dur_sec]` (`0`→`15s`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x06` | `CMD_EXTEND` | `LEN = 2`: `[machine_id, add_sec]` (`+10s`) | `LEN = 3`: `[machine_id, state, rem_sec]` |
| `0x07` | `CMD_RESET` | `LEN = 1`: `[machine_id]` (`1..2`) | `LEN = 3`: `[machine_id, state, rem_sec]` |

  - `m*_st`: `0 = IDLE`, `1 = BOOKED`, `2 = WASHING`, `3 = DONE`.
  - `m*_sec`: `uint8_t` thời gian còn lại tính bằng giây (`0` khi `IDLE` hoặc `DONE`).
  - **`NACK` (`LEN = 1`: `[error_code]`):** `0x01 ERR_CRC`, `0x02 ERR_UNSUPPORTED_VER`, `0x03 ERR_UNKNOWN_CMD`, `0x04 ERR_INVALID_LEN`, `0x05 ERR_OUT_OF_RANGE`, `0x06 ERR_BUSY` *(máy giặt đang bận)*, `0x07 ERR_EXEC_FAILED` *(sai trạng thái chuyển đổi)*.

- **REQ-FUNC-011 (Selective Retry & Idempotency):**
  - Timeout chờ `SLAVE_RDY`: `300 ms`; tối đa `2 lần` Retry giữ nguyên `SEQ`.
  - **Retry có chọn lọc:** Chỉ tự động Retry khi gặp Timeout, lỗi `BAD_SOF`/`BAD_FRAME`, hoặc nhận **`NACK(ERR_CRC)`**. **Không Retry** các `NACK` logic/nghiệp vụ (`ERR_BUSY`, `ERR_UNSUPPORTED_VER`, `ERR_UNKNOWN_CMD`, `ERR_INVALID_LEN`, `ERR_OUT_OF_RANGE`, `ERR_EXEC_FAILED`).
  - **Idempotency an toàn trên MCU2:** Dùng `bool has_last_seq` (init `false`) + `last_seq` + bản sao khung phản hồi gần nhất. Trùng `SEQ` khi `has_last_seq == true` → không thực thi lại, trả khung cache.

### 6.4. Laundry Controller, 2x RGB LED, 2x Pull-Up Button, OLED & STM32 Debug Console (MCU2)
- **REQ-FUNC-012 (2-Machine Non-Blocking FSM & Timers):**
  - Cập nhật mỗi `1000 ms` bằng phép trừ không dấu `(uint32_t)(now_ms - last_sec_ms) >= 1000U`:
    - `BOOKED`: giảm `rem_sec` từ `30s` về `0` → hết giờ tự hủy đặt chỗ về `IDLE` và in log `[TIMEOUT] M<id> BOOK EXPIRED -> IDLE`.
    - `WASHING`: giảm `rem_sec` về `0` → tự chuyển sang `DONE` và in log `[DONE] M<id> WASHING FINISHED`.
- **REQ-FUNC-013 (2 Physical Pull-Up Buttons with Software Debounce — `SW1=PB15`, `SW2=PA8`):**
  - Đọc định kỳ mỗi `10–20 ms`, xác nhận nhấn ổn định sau `3` mẫu (`30–60 ms`, chống dội, chỉ kích 1 lần theo cạnh nhấn xuống `HIGH -> LOW`):
    - Khi máy đang `IDLE` → đặt trước `BOOKED` (`30s`) hoặc bắt đầu giặt (`WASHING` `15s`).
    - Khi máy đang `BOOKED` → bắt đầu chạy chu trình `WASHING` (`15s`).
    - Khi máy đang `DONE` → xác nhận đã lấy đồ, đưa về `IDLE`.
    - Khi máy đang `WASHING` → bỏ qua (giữ nguyên chu trình đang giặt).
- **REQ-FUNC-014 (2x RGB LED Common Anode & OLED SSD1306):**
  - Cập nhật màu 2 LED RGB Dương chung (`BSP_RGB_ACTIVE_LOW = 1`) tức thì theo trạng thái (`IDLE = Xanh lá`, `BOOKED = Vàng/Đỏ`, `WASHING = Xanh dương`, `DONE = Nháy 500 ms`).
  - Màn hình OLED SSD1306 (`PB6/PB7`, `0x3C`) hiển thị trạng thái & thời gian đếm ngược (và/hoặc hoạt ảnh lồng giặt) cho các máy giặt, cập nhật không chặn trong `main()`.
- **REQ-FUNC-015 (STM32 Dual-Console Log — `USART1` `PA9`, `115200 bps`):**
  - In log gọn mọi sự kiện: SPI RX/CRC/NACK, Idempotency cache hit, nhấn nút vật lý `SW1/SW2`, hết giờ giữ chỗ/giặt xong.

---

## 7. Embedded Constraints & Verification
- **Zero `malloc`**, **Zero `float`** (kể cả khi vẽ thanh tiến độ & hoạt ảnh OLED), **ISR siêu ngắn**, xóa cờ lỗi `OVR`/`MODF` trên SPI1 STM32, dùng phép trừ không dấu tránh tràn tick `uint32_t`.
- **Level 1 — Host C99 Self-Test (`tests/host/test_core.c`):** Biên dịch 1 lệnh `gcc`, kiểm tra `ring_buffer`, `spi_proto`, `ble_cmd_parser`, `master_session`, `slave_handler`, `laundry_ctrl` (2 máy giặt, `STAT` 6 byte payload).
- **Level 2 — Dual-Console & Python HIL (`tests/hil/hil_test_runner.py`):** Chạy kịch bản đầy đủ 100% qua Simplicity Connect + kiểm chứng trực quan trên 2 LED RGB + hoạt ảnh OLED + 6 lệnh `TEST` + rút/cắm dây `MISO`.
