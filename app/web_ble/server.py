#!/usr/bin/env python3
"""
Local HTTP + POSIX termios SSE Bridge for NHOM 9 Web BLE Manager.
- Opens /dev/ttyUSB* directly via os.open() + termios (NO pyserial open())
  and disables HUPCL without touching DTR/RTS individually.
  Result: opening/closing ESP32 serial NEVER triggers the EN/IO0 auto-reset
  circuit, so active BLE connections stay 100% alive!
- Batches serial lines every ~40 ms so high-rate logs never freeze the browser.
- Uses daemon_threads=True + SSE 'shutdown' broadcast for instant Ctrl+C exit.
"""
import argparse
import json
import os
import queue
import select
import signal
import termios
import threading
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

try:
    from serial.tools import list_ports
except ImportError:
    list_ports = None

APP_DIR = os.path.dirname(os.path.abspath(__file__))

BAUD_MAP = {
    9600: termios.B9600,
    19200: termios.B19200,
    38400: termios.B38400,
    57600: termios.B57600,
    115200: termios.B115200,
    230400: termios.B230400,
    460800: termios.B460800,
    921600: termios.B921600,
}

shutdown_evt = threading.Event()
sse_clients_lock = threading.Lock()
sse_clients = []


def broadcast_event(payload: dict) -> None:
    msg = f"data: {json.dumps(payload, ensure_ascii=False)}\n\n".encode("utf-8")
    with sse_clients_lock:
        dead = []
        for q in sse_clients:
            try:
                q.put_nowait(msg)
            except queue.Full:
                try:
                    q.get_nowait()
                    q.put_nowait(msg)
                except Exception:
                    dead.append(q)
        for q in dead:
            sse_clients.remove(q)


def open_tty_no_reset(port_name: str, baud: int = 115200) -> int:
    """
    Open a Linux serial device in raw 8N1 mode WITHOUT toggling DTR or RTS.
    Kernel opens with DTR=1, RTS=1 (both HIGH -> ESP32 EN=1, IO0=1 -> no reset),
    and clearing HUPCL keeps DTR/RTS steady on close() too.
    """
    baud_const = BAUD_MAP.get(baud, termios.B115200)
    fd = os.open(port_name, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        # Raw mode: no echo, no canonical processing, no software flow control
        attrs[0] &= ~(
            termios.IGNBRK | termios.BRKINT | termios.PARMRK | termios.ISTRIP |
            termios.INLCR | termios.IGNCR | termios.ICRNL | termios.IXON | termios.IXOFF
        )
        attrs[1] &= ~termios.OPOST
        attrs[2] &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | termios.HUPCL)
        if hasattr(termios, "CRTSCTS"):
            attrs[2] &= ~termios.CRTSCTS
        attrs[2] |= (termios.CS8 | termios.CREAD | termios.CLOCAL)
        attrs[3] &= ~(termios.ECHO | termios.ECHONL | termios.ICANON | termios.ISIG | termios.IEXTEN)
        attrs[4] = baud_const
        attrs[5] = baud_const
        attrs[6][termios.VMIN] = 0
        attrs[6][termios.VTIME] = 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        termios.tcflush(fd, termios.TCIFLUSH)
        return fd
    except Exception:
        try:
            os.close(fd)
        except Exception:
            pass
        raise


class SerialSlot:
    def __init__(self, which: str):
        self.which = which
        self.lock = threading.Lock()
        self.fd = None
        self.port_name = ""
        self.stop_evt = threading.Event()
        self.thread = None

    def status(self) -> dict:
        with self.lock:
            return {
                "which": self.which,
                "connected": self.fd is not None,
                "port": self.port_name,
            }

    def open_port(self, port_name: str, baud: int = 115200) -> tuple[bool, str]:
        self.close_port(silent=True)

        for other_key, other_slot in SLOTS.items():
            if other_key != self.which and other_slot.status()["port"] == port_name:
                return False, f"Cổng {port_name} đang được dùng bởi {other_key.upper()}."

        try:
            fd = open_tty_no_reset(port_name, baud)
        except Exception as exc:
            return False, str(exc)

        with self.lock:
            self.fd = fd
            self.port_name = port_name
            self.stop_evt.clear()
            self.thread = threading.Thread(target=self._reader_loop, args=(fd,), daemon=True)
            self.thread.start()

        broadcast_event({
            "type": "status",
            "which": self.which,
            "connected": True,
            "port": port_name,
            "message": f"[SERIAL] Đã mở {port_name} @ {baud} bps (Raw POSIX, không reset ESP32).",
        })
        return True, "OK"

    def close_port(self, silent: bool = False) -> None:
        self.stop_evt.set()
        with self.lock:
            fd = self.fd
            old_port = self.port_name
            t = self.thread
            self.fd = None
            self.port_name = ""
            self.thread = None

        if t is not None and t.is_alive() and t is not threading.current_thread():
            t.join(timeout=0.35)

        if fd is not None:
            try:
                os.close(fd)
            except Exception:
                pass

        if not silent and old_port:
            broadcast_event({
                "type": "status",
                "which": self.which,
                "connected": False,
                "port": "",
                "message": f"[SERIAL] Đã ngắt cổng {old_port}.",
            })

    def _reader_loop(self, fd: int) -> None:
        buf = b""
        pending_lines: list[str] = []
        last_flush = time.monotonic()

        while not self.stop_evt.is_set() and not shutdown_evt.is_set():
            try:
                rlist, _, _ = select.select([fd], [], [], 0.05)
                if rlist:
                    chunk = os.read(fd, 2048)
                    if not chunk:
                        # EOF / device unplugged
                        if not self.stop_evt.is_set():
                            broadcast_event({
                                "type": "error",
                                "which": self.which,
                                "message": f"[SERIAL] Cổng {self.which.upper()} bị ngắt kết nối USB.",
                            })
                        break
                    buf += chunk
                    if len(buf) > 8192:
                        buf = buf[-4096:]
                    while b"\n" in buf:
                        raw_line, buf = buf.split(b"\n", 1)
                        text = raw_line.decode("utf-8", errors="replace").strip()
                        if text:
                            pending_lines.append(text)
            except BlockingIOError:
                pass
            except OSError as exc:
                if not self.stop_evt.is_set() and not shutdown_evt.is_set():
                    broadcast_event({
                        "type": "error",
                        "which": self.which,
                        "message": f"[SERIAL] Lỗi đọc {self.which.upper()}: {exc}",
                    })
                break

            now = time.monotonic()
            if pending_lines and (len(pending_lines) >= 20 or (now - last_flush) >= 0.04):
                broadcast_event({
                    "type": "lines",
                    "which": self.which,
                    "lines": pending_lines,
                })
                pending_lines = []
                last_flush = now

        if pending_lines and not shutdown_evt.is_set():
            broadcast_event({"type": "lines", "which": self.which, "lines": pending_lines})

        need_close = False
        with self.lock:
            if self.fd == fd:
                self.fd = None
                self.port_name = ""
                need_close = True
        if need_close:
            try:
                os.close(fd)
            except Exception:
                pass

        if not shutdown_evt.is_set():
            broadcast_event({
                "type": "status",
                "which": self.which,
                "connected": False,
                "port": "",
            })


SLOTS = {
    "esp": SerialSlot("esp"),
    "stm": SerialSlot("stm"),
}


def _read_sysfs_usb_info(dev_path: str) -> tuple[str, str, str]:
    """Read Linux sysfs USB idVendor, idProduct, product string for /dev/ttyUSB* or /dev/ttyACM*."""
    tty_name = os.path.basename(dev_path)
    base = f"/sys/class/tty/{tty_name}/device"
    vid = pid = prod = ""
    for rel in ("..", "../.."):
        d = os.path.realpath(os.path.join(base, rel))
        vf = os.path.join(d, "idVendor")
        if os.path.isfile(vf):
            try:
                vid = open(vf, "r", encoding="utf-8", errors="ignore").read().strip().lower()
            except Exception:
                pass
            for fname, target in (("idProduct", "pid"), ("product", "prod")):
                fp = os.path.join(d, fname)
                if os.path.isfile(fp):
                    try:
                        val = open(fp, "r", encoding="utf-8", errors="ignore").read().strip()
                        if target == "pid":
                            pid = val.lower()
                        else:
                            prod = val
                    except Exception:
                        pass
            break
    return vid, pid, prod


def _classify_port(dev: str, desc: str, hwid: str, vid_hex: str, mfg: str, prod: str) -> tuple[str, int, int]:
    """Return (role_hint, esp_score, stm_score). ESP32 typically uses CP210x (VID 10c4)."""
    blob = f"{dev} {desc} {hwid} {mfg} {prod}".lower()
    vid = (vid_hex or "").lower()
    esp_score = 0
    stm_score = 0

    # Strong ESP32 signatures: Silicon Labs CP210x (10c4) or Espressif native USB (303a)
    if vid == "10c4" or "cp210" in blob or "silicon labs" in blob:
        esp_score += 100
    if vid == "303a" or "espressif" in blob or "esp32" in blob:
        esp_score += 95

    # Strong STM32 / USB-TTL signatures: ST-Link VCP (0483), CH340/CH341/CH9102 (1a86), FTDI (0403), PL2303 (067b)
    if vid == "0483" or "stlink" in blob or "st-link" in blob or "stm32" in blob:
        stm_score += 100
    if "/dev/ttyacm" in blob:
        stm_score += 75
    if vid in ("1a86", "0403", "067b") or any(k in blob for k in ("ch340", "ch341", "ch910", "ftdi", "ft232", "pl2303", "prolific", "usb serial")):
        stm_score += 65
        if esp_score == 0:
            esp_score += 20

    # Gentle device-node tiebreakers
    if "/dev/ttyusb" in blob:
        esp_score += 25
        stm_score += 10

    if esp_score >= 80 and esp_score > stm_score:
        return "esp", esp_score, stm_score
    if stm_score >= 60 and stm_score > esp_score:
        return "stm", esp_score, stm_score
    return "", esp_score, stm_score


def scan_serial_ports() -> tuple[list[dict], dict]:
    raw_ports = []
    if list_ports is not None:
        for p in sorted(list_ports.comports(), key=lambda x: x.device):
            if p.device.startswith("/dev/ttyS") and (not p.vid and "n/a" in (p.hwid or "").lower()):
                continue
            vid_hex = f"{p.vid:04x}" if p.vid else ""
            pid_hex = f"{p.pid:04x}" if p.pid else ""
            mfg = getattr(p, "manufacturer", "") or ""
            prod = getattr(p, "product", "") or ""
            if not vid_hex:
                sv, sp, spr = _read_sysfs_usb_info(p.device)
                vid_hex = vid_hex or sv
                pid_hex = pid_hex or sp
                prod = prod or spr
            desc = p.description or prod or p.device
            hwid = p.hwid or ""
            role, esp_sc, stm_sc = _classify_port(p.device, desc, hwid, vid_hex, mfg, prod)
            raw_ports.append({
                "device": p.device,
                "description": desc,
                "vid": vid_hex,
                "pid": pid_hex,
                "role": role,
                "_esp_score": esp_sc,
                "_stm_score": stm_sc,
            })
    else:
        for prefix in ("ttyUSB", "ttyACM"):
            for name in sorted(os.listdir("/dev")):
                if name.startswith(prefix):
                    dev = f"/dev/{name}"
                    vid_hex, pid_hex, prod = _read_sysfs_usb_info(dev)
                    desc = prod or dev
                    role, esp_sc, stm_sc = _classify_port(dev, desc, "", vid_hex, "", prod)
                    raw_ports.append({
                        "device": dev,
                        "description": desc,
                        "vid": vid_hex,
                        "pid": pid_hex,
                        "role": role,
                        "_esp_score": esp_sc,
                        "_stm_score": stm_sc,
                    })

    # Choose best distinct ports for ESP32 (CP210x first) and STM32 (USB-TTL / ttyACM)
    rec_esp = ""
    rec_stm = ""
    if raw_ports:
        by_esp = sorted(raw_ports, key=lambda x: (-x["_esp_score"], x["device"]))
        # Only assign to ESP if it looks like ESP or isn't exclusively STM32 when another exists
        if by_esp[0]["_esp_score"] > 0 or len(raw_ports) == 1:
            if by_esp[0]["role"] != "stm" or by_esp[0]["_esp_score"] >= by_esp[0]["_stm_score"]:
                rec_esp = by_esp[0]["device"]

        rem = [p for p in raw_ports if p["device"] != rec_esp]
        if rem:
            by_stm = sorted(rem, key=lambda x: (-x["_stm_score"], x["device"]))
            rec_stm = by_stm[0]["device"]
        elif not rec_esp:
            by_stm = sorted(raw_ports, key=lambda x: (-x["_stm_score"], x["device"]))
            rec_stm = by_stm[0]["device"]

    out = []
    for p in raw_ports:
        role_out = p["role"]
        if p["device"] == rec_esp:
            role_out = "esp"
        elif p["device"] == rec_stm:
            role_out = "stm"
        out.append({
            "device": p["device"],
            "description": p["description"],
            "vid": p["vid"],
            "pid": p["pid"],
            "role": role_out,
        })
    return out, {"esp": rec_esp, "stm": rec_stm}


class ReusableThreadingHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


class AppHandler(SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=APP_DIR, **kwargs)

    def log_message(self, format, *args):
        pass

    def end_headers(self):
        # Luon tat cache cho HTML/JS/CSS de moi lan sua giao dien/reload thay ngay lap tuc
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
        self.send_header("Pragma", "no-cache")
        self.send_header("Expires", "0")
        super().end_headers()

    def _send_json(self, code: int, obj: dict) -> None:
        raw = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path == "/api/serial/ports":
            ports_list, recommended = scan_serial_ports()
            self._send_json(200, {
                "ok": True,
                "pyserial": True,
                "ports": ports_list,
                "recommended": recommended,
                "status": {k: v.status() for k, v in SLOTS.items()},
            })
            return

        if parsed.path == "/api/serial/events":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream; charset=utf-8")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "keep-alive")
            self.end_headers()

            q: queue.Queue = queue.Queue(maxsize=250)
            with sse_clients_lock:
                sse_clients.append(q)

            try:
                for slot in SLOTS.values():
                    init_ev = f"data: {json.dumps({'type': 'status', **slot.status()})}\n\n".encode("utf-8")
                    self.wfile.write(init_ev)
                self.wfile.flush()

                while not shutdown_evt.is_set():
                    try:
                        msg = q.get(timeout=0.5)
                        self.wfile.write(msg)
                        self.wfile.flush()
                    except queue.Empty:
                        pass
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            finally:
                with sse_clients_lock:
                    if q in sse_clients:
                        sse_clients.remove(q)
            return

        super().do_GET()

    def do_POST(self):
        parsed = urlparse(self.path)
        length = int(self.headers.get("Content-Length", "0") or "0")
        body = self.rfile.read(length) if length > 0 else b"{}"
        try:
            data = json.loads(body.decode("utf-8"))
        except Exception:
            self._send_json(400, {"ok": False, "error": "Invalid JSON"})
            return

        if parsed.path == "/api/serial/connect":
            which = data.get("which", "")
            port = data.get("port", "")
            baud = int(data.get("baud", 115200))
            if which not in SLOTS or not port:
                self._send_json(400, {"ok": False, "error": "Thiếu tham số which hoặc port"})
                return
            ok, msg = SLOTS[which].open_port(port, baud)
            self._send_json(200 if ok else 500, {"ok": ok, "error": "" if ok else msg, "status": SLOTS[which].status()})
            return

        if parsed.path == "/api/serial/disconnect":
            which = data.get("which", "")
            if which not in SLOTS:
                self._send_json(400, {"ok": False, "error": "Invalid slot"})
                return
            SLOTS[which].close_port()
            self._send_json(200, {"ok": True, "status": SLOTS[which].status()})
            return

        self._send_json(404, {"ok": False, "error": "Not found"})


def main():
    parser = argparse.ArgumentParser(description="NHOM 9 Web BLE + Raw POSIX Serial SSE Server")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8080)
    args = parser.parse_args()

    httpd = ReusableThreadingHTTPServer((args.host, args.port), AppHandler)

    def handle_stop(signum, frame):
        if shutdown_evt.is_set():
            return
        shutdown_evt.set()
        broadcast_event({"type": "shutdown"})
        threading.Thread(target=lambda: (time.sleep(0.12), httpd.shutdown()), daemon=True).start()

    signal.signal(signal.SIGINT, handle_stop)
    signal.signal(signal.SIGTERM, handle_stop)

    try:
        httpd.serve_forever(poll_interval=0.2)
    finally:
        shutdown_evt.set()
        for slot in SLOTS.values():
            slot.close_port(silent=True)
        httpd.server_close()


if __name__ == "__main__":
    main()
