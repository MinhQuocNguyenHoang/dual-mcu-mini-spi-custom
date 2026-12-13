#!/usr/bin/env python3
"""
Dual-MCU Real Hardware (HIL) Console & Live Custom-SPI Proof Verifier.

Dùng trực tiếp với mạch thật (ESP32-WROOM-32 + STM32F103C8T6):
  1. Thu thập & hiển thị song song log từ ESP32 (USB-UART0) và STM32:
     - Hỗ trợ 2 cáp USB (--esp /dev/ttyUSB0 --stm /dev/ttyUSB1)
     - Hỗ trợ 1 cáp USB duy nhất cắm ESP32 (--esp /dev/ttyUSB0): vẫn xem được cả khung
       MOSI gửi đi lẫn khung 16-byte MISO thật đọc từ STM32 (và cả log UART STM32 nếu nối dây PA9 -> GPIO16!).
  2. Tương thích đồng thời với cả 2 cách nhập lệnh:
     - Nhập lệnh từ điện thoại qua app Simplicity Connect (BLE -> LAUNDRY_BLE):
       Gõ "TEST MODE ON" trên Simplicity Connect để bật chế độ chứng minh Custom SPI,
       sau đó gửi PING, STAT, BOOK 1, START 2 20, TEST CRC, TEST IDEMP 2, TEST NOISE...
     - Hoặc gõ trực tiếp lệnh ngay tại cửa sổ terminal này trên PC!
  3. TỰ ĐỘNG TÍNH TAY & ĐỐI CHIẾU CRC-16 TRÊN DỮ LIỆU THẬT:
     - Mỗi khi mạch thật in ra dòng [SPI_MOSI ] hoặc [SPI_MISO ], script tự động tách byte Hex,
       tính tay lại CRC-16/CCITT-FALSE trên PC và in dòng kiểm chứng trực tiếp!
  4. Chế độ tự động bắn kịch bản demo (@demo hoặc --auto-demo) và lưu toàn bộ ra file log báo cáo.

Cách chạy trên mạch thật:
  pip install -r tests/hil/requirements.txt

  # Tự động dò cổng USB của ESP32 (khi chỉ cắm 1 dây cáp trắng vào ESP32):
  python3 tests/hil/hil_test_runner.py --log hil_real_demo.log

  # Chỉ định rõ cổng (Linux: /dev/ttyUSB0, Windows: COM3):
  python3 tests/hil/hil_test_runner.py --esp /dev/ttyUSB0 --log hil_real_demo.log

  # Nếu cắm thêm USB-TTL rời vào chân PA9 của STM32:
  python3 tests/hil/hil_test_runner.py --esp /dev/ttyUSB0 --stm /dev/ttyUSB1 --log hil_real_demo.log
"""
import argparse
import datetime
import glob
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

DEMO_SEQUENCE = [
    ("TEST MODE ON", 0.8, "Bật chế độ chứng minh Custom SPI (in full Hex MOSI/MISO & CRC-16)"),
    ("PING", 1.0, "Kiểm tra giao dịch SPI 2 pha cơ bản (REQ -> ACK 0x55)"),
    ("STAT", 1.0, "Đọc trạng thái thực tế của 2 máy giặt M1, M2 từ STM32"),
    ("BOOK 1", 1.2, "Đặt chỗ Máy 1 (M1 -> BOOKED 30s, LED 1 sang Vàng, OLED đếm ngược)"),
    ("BOOK 1", 1.2, "Đặt trùng Máy 1 bằng SEQ mới -> Chứng minh NACK(ERR_BUSY) & KHÔNG Retry"),
    ("TEST CRC", 1.5, "Tiêm lỗi đảo 1 bit CRC -> STM32 trả NACK(ERR_CRC) -> ESP32 tự Retry cùng SEQ"),
    ("TEST IDEMP 2", 1.5, "Gửi lặp 2 lần cùng SEQ lệnh BOOK 2 -> Chứng minh STM32 trả ACK từ Cache"),
    ("TEST NOISE", 1.2, "Chèn 4 byte nhiễu (00 FF 12 34) trước SOF 0xA5 -> Chứng minh STM32 Resync"),
    ("TEST VER", 1.2, "Gửi sai Version (0x02) -> Chứng minh NACK(ERR_UNSUPPORTED_VER)"),
    ("TEST CMD", 1.2, "Gửi mã lệnh lạ (0x7F) -> Chứng minh NACK(ERR_UNKNOWN_CMD)"),
    ("START 1 15", 1.2, "Bắt đầu giặt Máy 1 (15s, LED 1 sang Xanh dương, OLED quay lồng giặt)"),
    ("EXT 1", 1.2, "Gia hạn Máy 1 thêm +10s khi đang giặt"),
    ("STAT", 1.0, "Đọc lại STAT tổng kết trạng thái M1, M2 và bộ đếm gói OK/ERR của STM32"),
    ("RESET 1", 1.0, "Đưa Máy 1 về IDLE"),
    ("RESET 2", 1.0, "Đưa Máy 2 về IDLE"),
]

RE_SPI_HEX = re.compile(r"\[(SPI_MOSI\s*|SPI_MISO\s*)\]\s*\(\s*\d+B\):\s*([0-9A-Fa-f ]+)")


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


def verify_hardware_hex_line(direction: str, hex_part: str) -> str:
    """Tự động tính tay lại CRC-16 trên PC từ dãy byte Hex thực tế mà mạch ESP32/STM32 vừa truyền."""
    tokens = hex_part.strip().split()
    if not tokens:
        return ""
    raw = bytes(int(t, 16) for t in tokens)
    dir_name = "MOSI (ESP32->STM32)" if "MOSI" in direction else "MISO (STM32->ESP32)"

    sof_idx = raw.find(bytes([SPI_SOF]))
    if sof_idx < 0:
        return f"↳ [PC TÍNH TAY {dir_name}] Không có SOF 0xA5 ( toàn 0xFF/0x00 -> đường dây trống hoặc mất kết nối MISO )"

    noise_note = f"Bỏ qua {sof_idx}B nhiễu đầu [{ ' '.join(f'{b:02X}' for b in raw[:sof_idx]) }] | " if sof_idx > 0 else ""
    pkt = raw[sof_idx:]
    if len(pkt) < 7:
        return f"↳ [PC TÍNH TAY {dir_name}] Khung ngắn bất thường ({len(pkt)}B < 7B)"

    plen = pkt[4]
    need = 5 + plen + 2
    if plen > 32 or len(pkt) < need:
        return f"↳ [PC TÍNH TAY {dir_name}] Độ dài LEN={plen} không hợp lệ"

    hdr_and_pl = pkt[: 5 + plen]
    wire_crc = (pkt[5 + plen] << 8) | pkt[6 + plen]
    calc_crc = calc_crc16_ccitt_false(hdr_and_pl)
    pad_len = len(pkt) - need
    pad_note = f" | Đệm={pad_len}B(0xFF)" if pad_len > 0 else ""

    if wire_crc == calc_crc:
        return (
            f"↳ [PC TÍNH TAY {dir_name}] {noise_note}"
            f"CRC16 tính tay trên {5 + plen}B đầu = 0x{calc_crc:04X} == Mạch truyền 0x{wire_crc:04X} [KHỚP 100%]{pad_note}"
        )
    return (
        f"↳ [PC TÍNH TAY {dir_name}] {noise_note}"
        f"PHÁT HIỆN LỖI CRC: Tính tay = 0x{calc_crc:04X} != Mạch truyền 0x{wire_crc:04X} "
        f"(Khung tiêm lỗi TEST CRC hoặc nhiễu đường truyền!)"
    )


def auto_detect_ports() -> List[str]:
    if list_ports is not None:
        ports = [p.device for p in list_ports.comports() if ("USB" in p.device or "ACM" in p.device or "COM" in p.device)]
        if ports:
            return sorted(ports)
    return sorted(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))


class HilRunner:
    def __init__(self, esp_port: str, stm_port: Optional[str], baud: int, log_path: Optional[str]):
        self.esp_port = esp_port
        self.stm_port = stm_port
        self.baud = baud
        self.stop_evt = threading.Event()
        self.lock = threading.Lock()
        self.log_fp = open(log_path, "a", encoding="utf-8") if log_path else None
        self.esp_ser: Optional["serial.Serial"] = None
        self.stm_ser: Optional["serial.Serial"] = None
        self.crc_checked_frames = 0
        self.crc_valid_frames = 0
        self.crc_injected_err_frames = 0

    def emit(self, tag: str, text: str):
        ts = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        line = f"{ts} [{tag:<7}] {text}"
        with self.lock:
            print(line, flush=True)
            if self.log_fp is not None:
                self.log_fp.write(line + "\n")
                self.log_fp.flush()

    def open_ports(self) -> bool:
        try:
            self.esp_ser = serial.Serial(self.esp_port, self.baud, timeout=0.15)
            self.emit("PC-HIL", f"Đã kết nối ESP32 tại {self.esp_port} @ {self.baud} bps")
        except Exception as exc:
            self.emit("ERROR", f"Không mở được cổng ESP32 ({self.esp_port}): {exc}")
            return False

        if self.stm_port:
            try:
                self.stm_ser = serial.Serial(self.stm_port, self.baud, timeout=0.15)
                self.emit("PC-HIL", f"Đã kết nối STM32 (USB-TTL PA9) tại {self.stm_port} @ {self.baud} bps")
            except Exception as exc:
                self.emit("WARN", f"Không mở được cổng STM32 ({self.stm_port}): {exc} -> Tiếp tục chạy với cổng ESP32")
                self.stm_ser = None
        else:
            self.emit(
                "PC-HIL",
                "Chế độ 1 cáp USB (ESP32): Bật 'TEST MODE ON' để xem cả MOSI & MISO 16B từ STM32 "
                "(hoặc nối 1 dây PA9 -> GPIO16 để xem luôn log UART STM32!)",
            )
        return True

    def reader_loop(self, ser: "serial.Serial", default_tag: str):
        while not self.stop_evt.is_set():
            try:
                raw = ser.readline()
            except Exception as exc:
                if not self.stop_evt.is_set():
                    self.emit("WARN", f"Mất kết nối {default_tag}: {exc}")
                break
            if not raw:
                continue
            text = raw.decode("utf-8", errors="replace").strip()
            if not text:
                continue

            # Nếu ESP32 chuyển tiếp dòng log từ cầu nối 1 dây PA9 -> GPIO16
            if text.startswith("[STM32-UART] "):
                self.emit("STM32", text[len("[STM32-UART] "):])
                continue

            self.emit(default_tag, text)

            # Tự động bắt khung Hex thực tế [SPI_MOSI ] / [SPI_MISO ] để tính tay kiểm chứng CRC-16!
            m = RE_SPI_HEX.search(text)
            if m:
                verdict = verify_hardware_hex_line(m.group(1), m.group(2))
                if verdict:
                    self.crc_checked_frames += 1
                    if "[KHỚP 100%]" in verdict:
                        self.crc_valid_frames += 1
                    elif "PHÁT HIỆN LỖI CRC" in verdict:
                        self.crc_injected_err_frames += 1
                    self.emit("PC-CALC", verdict)

    def send_cmd_to_esp(self, cmd: str):
        if self.esp_ser is None or not self.esp_ser.is_open:
            self.emit("ERROR", "Cổng ESP32 chưa mở!")
            return
        payload = (cmd.strip() + "\n").encode("utf-8")
        self.esp_ser.write(payload)
        self.esp_ser.flush()

    def run_auto_demo(self):
        self.emit("PC-DEMO", "================ BẮT ĐẦU KỊCH BẢN CHỨNG MINH CUSTOM SPI TRÊN MẠCH THẬT ================")
        for idx, (cmd, wait_s, desc) in enumerate(DEMO_SEQUENCE, start=1):
            if self.stop_evt.is_set():
                break
            self.emit("PC-DEMO", f"--- Bước {idx:02d}/{len(DEMO_SEQUENCE):02d}: Gửi '{cmd}' ({desc}) ---")
            self.send_cmd_to_esp(cmd)
            time.sleep(wait_s)
        self.emit(
            "PC-DEMO",
            f"================ HOÀN TẤT DEMO | Đã kiểm chứng tay {self.crc_checked_frames} khung SPI thực tế "
            f"(CRC chuẩn={self.crc_valid_frames}, Khung tiêm lỗi CRC={self.crc_injected_err_frames}) ================",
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
    parser = argparse.ArgumentParser(description="Dual-MCU Real Hardware Console & Custom SPI Proof Verifier")
    parser.add_argument("--esp", default=None, help="Cổng serial ESP32 (VD: /dev/ttyUSB0 hoặc COM3). Bỏ trống để tự dò.")
    parser.add_argument("--stm", default=None, help="Cổng serial USB-TTL nối PA9 của STM32 (tùy chọn).")
    parser.add_argument("--baud", type=int, default=115200, help="Tốc độ baud (mặc định: 115200)")
    parser.add_argument("--log", default="build/hil_hardware_session.log", help="File lưu toàn bộ log phiên chạy mạch thật")
    parser.add_argument("--no-auto-trace", action="store_true", help="Không tự động gửi 'TEST MODE ON' lúc mới mở")
    parser.add_argument("--auto-demo", action="store_true", help="Tự động bắn trọn bộ 15 bước chứng minh Custom SPI rồi giữ màn hình theo dõi")
    args = parser.parse_args()

    if serial is None:
        print("[LỖI] Thiếu thư viện pyserial. Cài nhanh bằng: pip install -r tests/hil/requirements.txt")
        sys.exit(1)

    esp_port = args.esp
    stm_port = args.stm
    if not esp_port:
        detected = auto_detect_ports()
        if not detected:
            print("[KHÔNG TÌM THẤY MẠCH] Chưa phát hiện cổng /dev/ttyUSB* hoặc COM* nào đang cắm vào máy tính!")
            print("  -> Hãy cắm cáp USB từ ESP32 vào máy tính rồi chạy lại, hoặc chỉ định rõ: --esp /dev/ttyUSB0")
            sys.exit(1)
        esp_port = detected[0]
        if not stm_port and len(detected) >= 2:
            stm_port = detected[1]

    import os
    if args.log:
        os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)

    runner = HilRunner(esp_port, stm_port, args.baud, args.log)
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
    if not args.no_auto_trace:
        runner.emit("PC-HIL", "Tự động bật chế độ chứng minh Custom SPI ('TEST MODE ON')...")
        runner.send_cmd_to_esp("TEST MODE ON")

    if args.auto_demo:
        time.sleep(0.5)
        runner.run_auto_demo()

    runner.emit(
        "PC-HIL",
        "Sẵn sàng! Bạn có thể nhập lệnh từ điện thoại (Simplicity Connect -> LAUNDRY_BLE) "
        "HOẶC gõ lệnh trực tiếp tại đây (gõ '@demo' để chạy tự động 15 bước chứng minh SPI, 'HELP' để xem lệnh, 'q' để thoát).",
    )

    try:
        while not runner.stop_evt.is_set():
            line = input()
            cmd = line.strip()
            if not cmd:
                continue
            if cmd.lower() in ("q", "quit", "exit"):
                break
            if cmd.lower() == "@demo":
                runner.run_auto_demo()
            else:
                runner.send_cmd_to_esp(cmd)
    except (KeyboardInterrupt, EOFError):
        print("\nĐang đóng kết nối Serial...")
    finally:
        runner.close()


if __name__ == "__main__":
    main()
