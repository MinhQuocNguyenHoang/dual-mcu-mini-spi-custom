#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="${REPO_DIR}/app/web_ble"
PORT="${1:-8080}"
APP_PROFILE_DIR="/tmp/nhom9-laundry-ble-chrome-profile"
SERVER_PID=""
BROWSER_PID=""

if [[ ! -f "${APP_DIR}/index.html" ]]; then
    echo "[ERROR] Không tìm thấy ${APP_DIR}/index.html" >&2
    exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "[ERROR] Cần python3 để chạy local web server." >&2
    exit 1
fi

is_port_busy() {
    python3 - "$1" <<'PY'
import socket, sys
port = int(sys.argv[1])
s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
try:
    s.bind(("127.0.0.1", port))
    sys.exit(1)
except OSError:
    sys.exit(0)
finally:
    s.close()
PY
}

while is_port_busy "${PORT}"; do
    echo "[INFO] Cổng ${PORT} đang bận, thử cổng $((PORT + 1))..."
    PORT=$((PORT + 1))
done

URL="http://localhost:${PORT}/?v=$(date +%s)"

cleanup() {
    trap - INT TERM EXIT
    echo ""
    echo "[INFO] Đang đóng Web App và giải phóng cổng serial..."
    if [[ -n "${SERVER_PID}" ]] && kill -0 "${SERVER_PID}" 2>/dev/null; then
        kill -TERM "${SERVER_PID}" 2>/dev/null || true
    fi
    sleep 0.2
    if [[ -n "${BROWSER_PID}" ]] && kill -0 "${BROWSER_PID}" 2>/dev/null; then
        kill -TERM "${BROWSER_PID}" 2>/dev/null || true
    fi
    # Đóng sạch các tiến trình con của riêng profile App này (không đụng Chrome cá nhân)
    pkill -TERM -f "user-data-dir=${APP_PROFILE_DIR}" 2>/dev/null || true
    if [[ -n "${SERVER_PID}" ]]; then
        wait "${SERVER_PID}" 2>/dev/null || true
    fi
    echo "[INFO] Đã dừng gọn gàng."
}

trap cleanup INT TERM EXIT

echo "================================================================"
echo "  NHÓM 9 — Dual-MCU Smart Shared Laundry Manager (Web BLE App)"
echo "================================================================"
echo "  URL     : ${URL}"
echo "  Thư mục : ${APP_DIR}"
echo "  Lưu ý   : Nhấn Ctrl+C tại đây sẽ tự động tắt server VÀ đóng cửa sổ App."
echo "================================================================"

python3 "${APP_DIR}/server.py" --host 127.0.0.1 --port "${PORT}" &
SERVER_PID=$!

# Chờ server mở cổng xong (tối đa 3s)
for _ in $(seq 1 30); do
    if is_port_busy "${PORT}"; then
        break
    fi
    sleep 0.1
done

mkdir -p "${APP_PROFILE_DIR}"
# Bật sẵn cờ Web Bluetooth (Linux Chrome yêu cầu) trong profile riêng của App
python3 - "${APP_PROFILE_DIR}/Local State" <<'PY'
import json, os, sys
p = sys.argv[1]
data = {}
if os.path.exists(p):
    try:
        with open(p, "r", encoding="utf-8") as f:
            data = json.load(f)
    except Exception:
        data = {}
browser = data.setdefault("browser", {})
flags = browser.setdefault("enabled_labs_experiments", [])
if "enable-web-bluetooth@1" not in flags:
    flags.append("enable-web-bluetooth@1")
with open(p, "w", encoding="utf-8") as f:
    json.dump(data, f)
PY

BROWSER_BIN=""
for b in google-chrome google-chrome-stable chromium chromium-browser microsoft-edge brave-browser; do
    if command -v "${b}" >/dev/null 2>&1; then
        BROWSER_BIN="${b}"
        break
    fi
done

if [[ -n "${BROWSER_BIN}" ]]; then
    "${BROWSER_BIN}" \
        --app="${URL}" \
        --user-data-dir="${APP_PROFILE_DIR}" \
        --enable-features=WebBluetooth,WebBluetoothNewPermissionsBackend \
        --enable-experimental-web-platform-features \
        --no-first-run \
        --no-default-browser-check \
        --window-size=1220,900 \
        >/dev/null 2>&1 &
    BROWSER_PID=$!
elif command -v xdg-open >/dev/null 2>&1; then
    xdg-open "${URL}" >/dev/null 2>&1 &
fi

wait "${SERVER_PID}"
