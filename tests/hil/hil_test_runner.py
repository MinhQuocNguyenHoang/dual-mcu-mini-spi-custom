#!/usr/bin/env python3
"""
Dual-MCU Real Hardware (HIL) Dual-Console Monitor & Live Custom-SPI Proof Verifier.

Cấu hình phần cứng chuẩn (2 cổng USB cắm chung vào PC):
  - Console 1 (--esp): Cáp USB của ESP32-WROOM-32 (USB-UART0, 115200 bps)
  - Console 2 (--stm): Mạch USB-TTL (3.3V) nối chân PA9 (USART1_TX) + GND của STM32F103C8T6 (115200 bps)

Tính năng (đồng bộ với firmware nhánh main):
  1. Đọc & hiển thị song song log thực tế của cả [ESP32] và [STM32] trên cùng 1 màn hình với timestamp chung,
     đồng thời ghi ra file log bằng chứng (mặc định: build/hil_dual_mcu.log).
  2. Tương thích sẵn với định dạng log mặc định của nhánh main:
       - ESP32: [SPI_TX] (7B) ... | [SPI_RX] (8B/16B) ... | [SPI_RX][BAD_SOF] (16B) ...
       - STM32: [SPI_RX] (7B) ... | [TX_ACK] ... -> (8B) ... | [TX_NACK] ... -> (8B) ... | [IDEMP_CACHE] ... (10B) ...
  3. Tự động tách mảng byte Hex từ cả 2 MCU, tính lại CRC-16/CCITT-FALSE độc lập trên PC và in kết quả [PC-CALC].
  4. Hỗ trợ nhập lệnh từ BLE (Simplicity Connect / Web BLE app/web_ble/index.html / Android BLE app/android_ble/)
     và đánh dấu mốc thời gian trong log bằng lệnh 'mark <ghi chú>' hoặc xem thống kê bằng 'summary'.

Cách chạy:
  pip install -r tests/hil/requirements.txt

  # Chỉ định rõ 2 cổng (Linux):
  python3 tests/hil/hil_test_runner.py --esp /dev/ttyUSB0 --stm /dev/ttyUSB1 --log build/hil_dual_mcu.log

  # Chỉ định rõ 2 cổng (Windows):
  python3 tests/hil/hil_test_runner.py --esp COM3 --stm COM4 --log build/hil_dual_mcu.log

  # Tự động dò 2 cổng USB đang cắm:
  python3 tests/hil/hil_test_runner.py
"""
import argparse
import datetime
import glob
import os
import re
import sys
import threading
import time
from typing import List, Optional, Tuple

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
    list_ports = None

SPI_SOF = 0xA5

ANSI_RESET = "\033[0m"
ANSI_COLORS = {
    "ESP32": "\033[96m",    # Cyan
    "STM32": "\033[92m",    # Green
    "PC-CALC": "\033[93m",  # Yellow
    "PC-DEMO": "\033[95m",  # Magenta
    "PC-HIL": "\033[94m",   # Blue
    "WARN": "\033[33m",
    "ERROR": "\033[91m",
}

DEMO_SEQUENCE = [
    ("PING", 1.0, "Kiểm tra giao dịch SPI 2 pha cơ bản (REQ -> ACK 0x55)"),
    ("STAT", 1.0, "Đọc trạng thái thực tế của 2 máy giặt M1, M2 từ STM32"),
    ("BOOK 1", 1.2, "Đặt chỗ Máy 1 (M1 -> BOOKED 30s, LED 1 Đỏ, OLED đếm ngược)"),
    ("BOOK 1", 1.2, "Đặt trùng Máy 1 bằng SEQ mới -> Chứng minh NACK(ERR_BUSY) & KHÔNG Retry"),
    ("TEST CRC", 1.5, "Tiêm lỗi đảo 1 bit CRC -> STM32 trả NACK(ERR_CRC) -> ESP32 tự Retry cùng SEQ"),
    ("TEST IDEMP 2", 1.5, "Gửi lặp 2 lần cùng SEQ lệnh BOOK 2 -> Chứng minh STM32 trả ACK từ Cache"),
    ("TEST NOISE", 1.2, "Chèn 4 byte nhiễu (00 FF 12 34) trước SOF 0xA5 -> Chứng minh STM32 Resync"),
    ("TEST VER", 1.2, "Gửi sai Version (0x02) -> Chứng minh NACK(ERR_UNSUPPORTED_VER)"),
    ("TEST CMD", 1.2, "Gửi mã lệnh lạ (0x7F) -> Chứng minh NACK(ERR_UNKNOWN_CMD)"),
    ("START 1 15", 1.2, "Bắt đầu giặt Máy 1 (15s, LED 1 Xanh dương, OLED quay lồng giặt)"),
    ("EXT 1", 1.2, "Gia hạn Máy 1 thêm +10s khi đang giặt"),
    ("STAT", 1.0, "Đọc lại STAT tổng kết trạng thái M1, M2 và bộ đếm gói OK/ERR của STM32"),
    ("RESET 1", 1.0, "Đưa Máy 1 về IDLE"),
    ("RESET 2", 1.0, "Đưa Máy 2 về IDLE"),
    ("MODE NORDY 0", 1.0, "A1: Tắt SLAVE_RDY (Fixed-Delay 20ms, Slave rảnh 0ms)"),
    ("TEST BURST 10", 1.5, "A1: Đo BURST 10 -> vẫn 10/10 OK nhưng chậm (~24ms/gói)"),
    ("MODE RDY 0", 1.0, "B1: Bật SLAVE_RDY (Slave rảnh 0ms)"),
    ("TEST BURST 10", 1.5, "B1: Đo BURST 10 -> 10/10 OK & nhanh tối ưu"),
    ("MODE NORDY 80", 1.0, "A2/F1: Tắt SLAVE_RDY + Slave bận 80ms"),
    ("TEST BURST 10", 2.0, "A2: Đo BURST 10 -> đọc sớm, rớt gói"),
    ("TEST FLOOD 25", 2.0, "F1: Đẩy dồn 25x31B=775B (>>128B rx_rb) -> tràn OVF & rớt 0/25"),
    ("MODE RDY 80", 1.0, "B2/F2: Bật SLAVE_RDY + Slave bận 80ms"),
    ("TEST BURST 10", 2.0, "B2: Đo BURST 10 -> tự chờ PB0, 10/10 OK"),
    ("TEST FLOOD 25", 3.5, "F2: Đẩy trọn 775B có PB0 backpressure -> 25/25 OK, OVF=0B"),
    ("MODE RDY", 1.0, "Khôi phục chế độ chuẩn SLAVE_RDY ON (0ms)"),
]

# Bắt các dòng chứa frame Hex của cả ESP32 và STM32 trên nhánh main (và cả tag cũ nếu có):
#   ESP32: [SPI_TX] (7B) A5 11 ... | [SPI_RX] (8B/16B) A5 12 ... | [SPI_RX][BAD_SOF] (16B) FF FF ...
#   STM32: [SPI_RX] (7B) A5 11 ... | [TX_ACK] ... -> (8B) A5 12 ... | [TX_NACK] ... -> (8B) A5 13 ... | [IDEMP_CACHE] ... (10B) ...
RE_SPI_HEX = re.compile(
    r"\[(SPI_TX|SPI_RX|TX_ACK|TX_NACK|IDEMP_CACHE|SPI_MOSI\s*|SPI_MISO\s*|SPI_RX_HEX|SPI_TX_HEX)\]"
    r"(?:\[[^\]]+\])?"
    r"[^()\r\n]*?"
    r"\(\s*(?:\d+B/)?\d+B\s*\):?\s*"
    r"([0-9A-Fa-f]{2}(?:\s+[0-9A-Fa-f]{2})*)"
)


def calc_crc16_ccitt_false(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= (b << 8) & 0xFFFF
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def verify_hardware_hex_line(mcu_tag: str, kind: str, hex_part: str) -> Tuple[str, str]:
    """Tự động tính tay lại CRC-16 trên PC từ dãy byte Hex thực tế trên ESP32 và STM32."""
    tokens = hex_part.strip().split()
    if not tokens:
        return "skip", ""
    raw = bytes(int(t, 16) for t in tokens)
    k = kind.strip()
    label = f"{mcu_tag}:{k}"

    sof_idx = raw.find(bytes([SPI_SOF]))
    if sof_idx < 0:
        return (
            "no_sof",
            f"↳ [PC TÍNH TAY {label}] Không có SOF 0xA5 (toàn 0xFF/0x00 -> đường dây trống hoặc rút dây MISO)",
        )

    noise_note = (
        f"Bỏ qua {sof_idx}B nhiễu đầu [{' '.join(f'{b:02X}' for b in raw[:sof_idx])}] | "
        if sof_idx > 0
        else ""
    )
    pkt = raw[sof_idx:]
    if len(pkt) < 7:
        return "bad_len", f"↳ [PC TÍNH TAY {label}] Khung ngắn ({len(pkt)}B < 7B)"

    plen = pkt[4]
    need = 5 + plen + 2
    if plen > 32 or len(pkt) < need:
        return "bad_len", f"↳ [PC TÍNH TAY {label}] Độ dài LEN={plen} không hợp lệ (có {len(pkt)}B, cần {need}B)"

    hdr_and_pl = pkt[: 5 + plen]
    wire_crc = (pkt[5 + plen] << 8) | pkt[6 + plen]
    calc_crc = calc_crc16_ccitt_false(hdr_and_pl)
    pad_len = len(pkt) - need
    pad_note = f" | Đệm={pad_len}B(0xFF)" if pad_len > 0 else ""

    if wire_crc == calc_crc:
        return (
            "valid",
            f"↳ [PC TÍNH TAY {label}] {noise_note}"
            f"CRC16 tính tay ({5 + plen}B đầu) = 0x{calc_crc:04X} == Mạch 0x{wire_crc:04X} [KHỚP 100%]{pad_note}",
        )
    return (
        "bad_crc",
        f"↳ [PC TÍNH TAY {label}] {noise_note}"
        f"PHÁT HIỆN LỖI CRC: Tính tay = 0x{calc_crc:04X} != Mạch 0x{wire_crc:04X} "
        f"(Khung tiêm lỗi TEST CRC hoặc nhiễu đường truyền!)",
    )


def auto_detect_ports() -> List[str]:
    if list_ports is not None:
        ports = [
            p.device
            for p in list_ports.comports()
            if ("USB" in p.device or "ACM" in p.device or "COM" in p.device)
        ]
        if ports:
            return sorted(ports)
    return sorted(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))


class HilDualConsoleRunner:
    def __init__(self, esp_port: str, stm_port: Optional[str], baud: int, log_path: Optional[str], use_color: bool):
        self.esp_port = esp_port
        self.stm_port = stm_port
        self.baud = baud
        self.use_color = use_color and sys.stdout.isatty()
        self.stop_evt = threading.Event()
        self.lock = threading.Lock()
        self.log_fp = open(log_path, "a", encoding="utf-8") if log_path else None
        self.esp_ser: Optional["serial.Serial"] = None
        self.stm_ser: Optional["serial.Serial"] = None
        self.crc_checked_frames = 0
        self.crc_valid_frames = 0
        self.crc_injected_err_frames = 0
        self.crc_no_sof_frames = 0

    def emit(self, tag: str, text: str):
        ts = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        plain_line = f"{ts} [{tag:<7}] {text}"
        with self.lock:
            if self.use_color and tag in ANSI_COLORS:
                color = ANSI_COLORS[tag]
                print(f"{ts} {color}[{tag:<7}]{ANSI_RESET} {text}", flush=True)
            else:
                print(plain_line, flush=True)
            if self.log_fp is not None:
                self.log_fp.write(plain_line + "\n")
                self.log_fp.flush()

    def emit_summary(self):
        self.emit(
            "PC-HIL",
            f"Thống kê khung SPI đã kiểm chứng CRC-16: "
            f"checked={self.crc_checked_frames} "
            f"(CRC chuẩn={self.crc_valid_frames}, Lỗi CRC={self.crc_injected_err_frames}, "
            f"Không có SOF/MISO trống={self.crc_no_sof_frames})",
        )

    def _open_port_safe(self, port_name: str):
        ser = serial.Serial()
        ser.port = port_name
        ser.baudrate = self.baud
        ser.timeout = 0.15
        ser.rtscts = False
        ser.dsrdtr = False
        ser.open()
        # Disable HUPCL on Linux so closing the port doesn't pulse DTR/RTS and reset ESP32
        if os.name == "posix":
            try:
                import termios
                attrs = termios.tcgetattr(ser.fileno())
                attrs[2] &= ~termios.HUPCL
                termios.tcsetattr(ser.fileno(), termios.TCSANOW, attrs)
            except Exception:
                pass
        return ser

    def open_ports(self) -> bool:
        try:
            self.esp_ser = self._open_port_safe(self.esp_port)
            self.emit("PC-HIL", f"Console 1 [ESP32] đã mở tại {self.esp_port} @ {self.baud} bps")
        except Exception as exc:
            self.emit("ERROR", f"Không mở được cổng ESP32 ({self.esp_port}): {exc}")
            return False

        if self.stm_port:
            try:
                self.stm_ser = self._open_port_safe(self.stm_port)
                self.emit("PC-HIL", f"Console 2 [STM32 PA9->USB-TTL] đã mở tại {self.stm_port} @ {self.baud} bps")
            except Exception as exc:
                self.emit("ERROR", f"Không mở được cổng USB-TTL STM32 ({self.stm_port}): {exc}")
                return False
        else:
            self.emit(
                "WARN",
                "Chưa chỉ định cổng --stm cho mạch USB-TTL nối chân PA9 của STM32! "
                "Hiện chỉ đang đọc Console 1 [ESP32] (hãy cắm thêm USB-TTL vào PA9+GND và truyền --stm /dev/ttyUSB1 để xem song song 2 MCU).",
            )
        return True

    def reader_loop(self, ser: "serial.Serial", mcu_tag: str):
        while not self.stop_evt.is_set():
            try:
                raw = ser.readline()
            except Exception as exc:
                if not self.stop_evt.is_set():
                    self.emit("WARN", f"Ngắt kết nối cổng {mcu_tag}: {exc}")
                break
            if not raw:
                continue
            text = raw.decode("utf-8", errors="replace").strip()
            if not text:
                continue

            self.emit(mcu_tag, text)

            m = RE_SPI_HEX.search(text)
            if m:
                status, verdict = verify_hardware_hex_line(mcu_tag, m.group(1), m.group(2))
                if verdict:
                    if status == "valid":
                        self.crc_checked_frames += 1
                        self.crc_valid_frames += 1
                    elif status == "bad_crc":
                        self.crc_checked_frames += 1
                        self.crc_injected_err_frames += 1
                    elif status == "no_sof":
                        self.crc_no_sof_frames += 1
                    self.emit("PC-CALC", verdict)

    def send_cmd_to_esp(self, cmd: str):
        if self.esp_ser is None or not self.esp_ser.is_open:
            self.emit("ERROR", "Cổng ESP32 chưa mở!")
            return
        payload = (cmd.strip() + "\n").encode("utf-8")
        self.esp_ser.write(payload)
        self.esp_ser.flush()

    def run_auto_demo(self):
        self.emit("PC-DEMO", "================ BẮT ĐẦU KỊCH BẢN GỬI LỆNH QUA UART (--uart-tx) ================")
        for idx, (cmd, wait_s, desc) in enumerate(DEMO_SEQUENCE, start=1):
            if self.stop_evt.is_set():
                break
            self.emit("PC-DEMO", f"--- Bước {idx:02d}/{len(DEMO_SEQUENCE):02d}: Gửi '{cmd}' ({desc}) ---")
            self.send_cmd_to_esp(cmd)
            time.sleep(wait_s)
        self.emit(
            "PC-DEMO",
            f"================ HOÀN TẤT DEMO | Đã kiểm chứng CRC {self.crc_checked_frames} khung SPI "
            f"(CRC chuẩn={self.crc_valid_frames}, Lỗi CRC={self.crc_injected_err_frames}, "
            f"Không có SOF={self.crc_no_sof_frames}) ================",
        )

    def close(self):
        self.stop_evt.set()
        for s in (self.esp_ser, self.stm_ser):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass
        if self.log_fp is not None:
            self.log_fp.close()


def main():
    parser = argparse.ArgumentParser(
        description="Dual-MCU HIL Serial Monitor (ESP32 USB + STM32 PA9 USB-TTL) & Custom SPI Verifier"
    )
    parser.add_argument("--esp", default=None, help="Cổng serial ESP32 (VD: /dev/ttyUSB0 hoặc COM3)")
    parser.add_argument("--stm", default=None, help="Cổng serial USB-TTL nối chân PA9 của STM32 (VD: /dev/ttyUSB1 hoặc COM4)")
    parser.add_argument("--baud", type=int, default=115200, help="Tốc độ baud cho cả 2 cổng (mặc định: 115200)")
    parser.add_argument("--log", default="build/hil_dual_mcu.log", help="File lưu log ghép 2 MCU phục vụ báo cáo")
    parser.add_argument("--uart-tx", action="store_true", help="Cho phép gửi lệnh từ bàn phím PC qua UART0 (chỉ dùng nếu firmware có đọc stdin)")
    parser.add_argument("--auto-demo", action="store_true", help="Tự động gửi 14 bước test qua UART0 khi bật --uart-tx")
    parser.add_argument("--no-auto-trace", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--no-color", action="store_true", help="Tắt màu ANSI trên terminal")
    args = parser.parse_args()

    if serial is None:
        print("[LỖI] Thiếu thư viện pyserial. Cài nhanh bằng: pip install -r tests/hil/requirements.txt")
        sys.exit(1)

    esp_port = args.esp
    stm_port = args.stm
    if not esp_port:
        detected = auto_detect_ports()
        if not detected:
            print("[KHÔNG TÌM THẤY CỔNG SERIAL] Hãy cắm cáp USB ESP32 + USB-TTL (PA9 STM32) vào PC rồi chạy:")
            print("  python3 tests/hil/hil_test_runner.py --esp /dev/ttyUSB0 --stm /dev/ttyUSB1")
            sys.exit(1)
        esp_port = detected[0]
        if not stm_port and len(detected) >= 2:
            stm_port = detected[1]

    if args.log:
        os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)

    runner = HilDualConsoleRunner(esp_port, stm_port, args.baud, args.log, use_color=not args.no_color)
    if not runner.open_ports():
        sys.exit(1)

    threads = [
        threading.Thread(target=runner.reader_loop, args=(runner.esp_ser, "ESP32"), daemon=True)
    ]
    if runner.stm_ser is not None:
        threads.append(
            threading.Thread(target=runner.reader_loop, args=(runner.stm_ser, "STM32"), daemon=True)
        )
    for t in threads:
        t.start()

    time.sleep(0.3)
    if args.auto_demo:
        if args.uart_tx:
            time.sleep(0.5)
            runner.run_auto_demo()
        else:
            runner.emit("WARN", "--auto-demo chỉ dùng kèm --uart-tx (firmware main nhận lệnh qua BLE: Simplicity Connect / Web BLE / Android BLE).")

    runner.emit(
        "PC-HIL",
        "Đang theo dõi song song [ESP32] & [STM32]! Gửi lệnh từ BLE (Simplicity Connect / Web BLE / Android BLE) "
        "hoặc bấm nút vật lý trên STM32. Tại đây có thể gõ 'mark <ghi chú>', 'summary', hoặc 'q' để thoát.",
    )

    try:
        while not runner.stop_evt.is_set():
            line = input()
            cmd = line.strip()
            if not cmd:
                continue
            low = cmd.lower()
            if low in ("q", "quit", "exit"):
                break
            if low == "summary":
                runner.emit_summary()
            elif low.startswith("mark "):
                runner.emit("PC-DEMO", f"===== MARK: {cmd[5:].strip()} =====")
            elif args.uart_tx:
                if low == "@demo":
                    runner.run_auto_demo()
                else:
                    runner.send_cmd_to_esp(cmd)
            else:
                runner.emit(
                    "WARN",
                    "Firmware nhánh main chỉ nhận lệnh qua BLE (không đọc UART stdin). "
                    "Dùng 'mark <ghi chú>' để đánh dấu log, 'summary' để xem thống kê, hoặc 'q' để thoát.",
                )
    except (KeyboardInterrupt, EOFError):
        print("\nĐang đóng 2 cổng Serial...")
    finally:
        runner.emit_summary()
        runner.close()


if __name__ == "__main__":
    main()
