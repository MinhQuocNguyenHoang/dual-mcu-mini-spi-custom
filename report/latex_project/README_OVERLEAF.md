# Hướng dẫn sử dụng dự án LaTeX trên Overleaf (Nhóm 09 — V2 Modular)

## 1. Cách đưa lên Overleaf & Chọn Font (Times New Roman / Roboto)
- Tải file `report/23DTV_CLC2_Nhom9_Bao_cao_Dual_MCU_SPI_Overleaf_v2.zip` lên Overleaf (**New Project → Upload Project**).
- **Chế độ mặc định (pdfLaTeX):** Dùng **TeX Gyre Termes (`tgtermes`)** — bản chuẩn Times New Roman hỗ trợ đầy đủ dấu tiếng Việt `T5` (không bị lỗi rơi về Computer Modern như `mathptmx`).
- **Chế độ XeLaTeX (khuyến nghị nếu muốn dùng font gốc `Times New Roman` hoặc `Roboto`):** Vào **Menu → Compiler → XeLaTeX** rồi nhấn Recompile. Nếu muốn chuyển toàn bộ tài liệu sang **Roboto**, chỉ cần bỏ dấu `%` ở dòng `\renewcommand{\familydefault}{\sfdefault}` trong `config/preamble.tex`.

## 2. Danh sách 3 hình chụp từ mạch thật cần bổ sung sau
Tất cả sơ đồ kỹ thuật (6 hình vector `.pdf`) và ảnh chụp chạy code/ứng dụng thực tế (4 hình `.png` Retina) đã được nhúng sẵn. Chỉ còn **3 khung chờ** liên quan đến bo mạch phần cứng thật (đang dùng lệnh `\boardplaceholder{...}{...}`):

1. **`figures/photos/hw_circuit_real.jpg`** — Trong `chapters/02_hw_and_protocol.tex` (`\label{fig:hw_real}`):
   - Chụp ảnh mạch phần cứng thực tế (ESP32-WROOM-32D, STM32F103C8T6, 2 LED RGB, 2 nút nhấn SW1/SW2, OLED SSD1306 và USB-TTL).
2. **`figures/photos/dual_console_hil_real.png`** — Trong `chapters/04_testing_results.tex` (`\label{fig:hil_console}`):
   - Chụp màn hình Dual Serial Console (`hil_test_runner.py` hoặc Web BLE Console) khi nối 2 bo mạch thật chạy `TEST CRC`, `TEST IDEMP 1`, `TEST NOISE`.
3. **`figures/photos/logic_analyzer_spi_real.png`** — Trong `chapters/04_testing_results.tex` (`\label{fig:hw_oscilloscope}`, tùy chọn khuyến nghị):
   - Ảnh chụp Logic Analyzer / Oscilloscope đo sóng 5 đường `CS`, `SCK`, `MOSI`, `MISO`, `SLAVE_RDY` trên mạch thật (nếu không đo được bằng máy đo sóng thì có thể comment/xóa khối `figure` này).

## 3. Kiểm tra nhanh trước khi xuất PDF nộp
- Mở `frontmatter/cover.tex` để kiểm tra lại tháng/năm nộp báo cáo ở dòng cuối (`Tp. Hồ Chí Minh, tháng 12 năm 2026`).
- Chỉnh sửa nguồn vector các sơ đồ nếu cần trong thư mục `figures/diagrams/src/*.svg`.
