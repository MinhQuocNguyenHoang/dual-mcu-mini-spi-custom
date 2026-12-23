#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$REPO_DIR"
mkdir -p build

echo "========================================================================"
echo "[1/3] Bien dich & chay C99 Core Unit Tests (test_core.c)"
echo "========================================================================"
gcc -std=c99 -Wall -Wextra -Werror -Wshadow -Wconversion \
    -Ishared/include -Ihal/common -Ihal/mcu1 -Ihal/mcu2 \
    tests/host/test_core.c \
    shared/src/ring_buffer.c shared/src/spi_proto.c shared/src/ble_cmd_parser.c \
    shared/src/master_session.c shared/src/slave_handler.c shared/src/laundry_ctrl.c \
    -o build/test_core
./build/test_core

echo ""
echo "========================================================================"
echo "[2/3] Bien dich & chay C99 Wire-Level Hand-Calc Trace (test_wire_calc.c)"
echo "========================================================================"
gcc -std=c99 -Wall -Wextra -Werror -Wshadow -Wconversion \
    -Ishared/include -Ihal/common -Ihal/mcu1 -Ihal/mcu2 \
    tests/host/test_wire_calc.c \
    shared/src/spi_proto.c shared/src/ble_cmd_parser.c shared/src/master_session.c \
    -o build/test_wire_calc
./build/test_wire_calc

echo ""
echo "========================================================================"
echo "[3/3] Chay Python Golden-Model (Tinh Tay vs ESP32 C & STM32 C + Xuat Log)"
echo "========================================================================"
python3 tests/scripts/spi_golden_test.py --log build/spi_golden_test.log
