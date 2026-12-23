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


def scan_serial_ports() -> list[dict]:
    out = []
    if list_ports is not None:
        for p in sorted(list_ports.comports(), key=lambda x: x.device):
            if p.device.startswith("/dev/ttyS") and (not p.vid and "n/a" in (p.hwid or "").lower()):
                continue
            out.append({
                "device": p.device,
                "description": p.description or p.device,
            })
        return out

    # Fallback scan without pyserial
    for prefix in ("ttyUSB", "ttyACM"):
        for name in sorted(os.listdir("/dev")):
            if name.startswith(prefix):
                dev = f"/dev/{name}"
                out.append({"device": dev, "description": dev})
    return out


class ReusableThreadingHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


class AppHandler(SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=APP_DIR, **kwargs)

    def log_message(self, format, *args):
        pass

    def _send_json(self, code: int, obj: dict) -> None:
        raw = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path == "/api/serial/ports":
            self._send_json(200, {
                "ok": True,
                "pyserial": True,
                "ports": scan_serial_ports(),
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
