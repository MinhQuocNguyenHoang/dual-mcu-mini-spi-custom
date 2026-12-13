#!/usr/bin/env bash
# Reusable build & flash helper for Dual-MCU Smart Shared Laundry Manager.
# Works across different dev machines via auto-detection + env var overrides:
#   IDF_PATH          Path to esp-idf directory
#   ARM_GCC_BIN       Directory containing arm-none-eabi-gcc
#   STM32_PRG_PATH    Directory containing STM32_Programmer_CLI
#   STM32_FLASH_TOOL  Force flasher: cube | openocd | st-flash
#   ESP_PORT          Default serial port for ESP32 (e.g. /dev/ttyUSB0)
#   STM_UART_PORT     Default serial port for STM32 UART flashing

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ESP_DIR="${ROOT_DIR}/firmware/mcu1_esp32"
STM_DIR="${ROOT_DIR}/firmware/mcu2_stm32"
STM_BUILD_DIR="${ROOT_DIR}/build/stm32"
STM_TOOLCHAIN_FILE="${STM_DIR}/cmake/arm-none-eabi.cmake"
STM_ELF="${STM_BUILD_DIR}/mcu2_stm32.elf"
STM_BIN="${STM_BUILD_DIR}/mcu2_stm32.bin"
STM_HEX="${STM_BUILD_DIR}/mcu2_stm32.hex"

die() {
    echo "[ERROR] $*" >&2
    exit 1
}

info() {
    echo "[INFO] $*"
}

# ---------------------------------------------------------------------------
# Toolchain auto-detection (portable across dev machines)
# ---------------------------------------------------------------------------
find_esp_idf_export() {
    local candidates=()
    if [[ -n "${IDF_PATH:-}" ]]; then
        candidates+=("${IDF_PATH}/export.sh")
    fi
    candidates+=(
        "${HOME}/Tools/esp/esp-idf/export.sh"
        "${HOME}/esp/esp-idf/export.sh"
        "${HOME}/esp-idf/export.sh"
        "/opt/esp-idf/export.sh"
    )
    local p
    for p in "${candidates[@]}"; do
        if [[ -f "${p}" ]]; then
            echo "${p}"
            return 0
        fi
    done
    return 1
}

ensure_esp_idf() {
    if command -v idf.py >/dev/null 2>&1; then
        return 0
    fi
    local export_sh
    if export_sh="$(find_esp_idf_export)"; then
        info "Loading ESP-IDF from ${export_sh}"
        # shellcheck disable=SC1090
        source "${export_sh}" >/dev/null
        command -v idf.py >/dev/null 2>&1 || die "Failed to load idf.py from ${export_sh}"
        return 0
    fi
    die "idf.py not found. Set IDF_PATH=/path/to/esp-idf or source esp-idf/export.sh first."
}

find_arm_gcc_bin() {
    if command -v arm-none-eabi-gcc >/dev/null 2>&1; then
        dirname "$(command -v arm-none-eabi-gcc)"
        return 0
    fi
    if [[ -n "${ARM_GCC_BIN:-}" && -x "${ARM_GCC_BIN}/arm-none-eabi-gcc" ]]; then
        echo "${ARM_GCC_BIN}"
        return 0
    fi
    local d
    for d in \
        "${HOME}"/Tools/gcc-arm-none-eabi*/bin \
        "${HOME}"/tools/gcc-arm-none-eabi*/bin \
        /opt/gcc-arm-none-eabi*/bin \
        /usr/local/gcc-arm-none-eabi*/bin; do
        if [[ -x "${d}/arm-none-eabi-gcc" ]]; then
            echo "${d}"
            return 0
        fi
    done
    return 1
}

ensure_arm_gcc() {
    local gcc_bin
    if gcc_bin="$(find_arm_gcc_bin)"; then
        case ":${PATH}:" in
            *":${gcc_bin}:"*) ;;
            *) export PATH="${gcc_bin}:${PATH}" ;;
        esac
        return 0
    fi
    die "arm-none-eabi-gcc not found. Install it or set ARM_GCC_BIN=/path/to/gcc-arm-none-eabi/bin."
}

find_stm32_cube_cli() {
    if command -v STM32_Programmer_CLI >/dev/null 2>&1; then
        command -v STM32_Programmer_CLI
        return 0
    fi
    local candidates=()
    if [[ -n "${STM32_PRG_PATH:-}" ]]; then
        candidates+=("${STM32_PRG_PATH}/STM32_Programmer_CLI")
    fi
    candidates+=(
        "${HOME}/Tools/stm32cubeprogrammer/bin/STM32_Programmer_CLI"
        "${HOME}/STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI"
        "/opt/stm32cubeprogrammer/bin/STM32_Programmer_CLI"
        "/usr/local/STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI"
    )
    local p
    for p in "${candidates[@]}"; do
        if [[ -x "${p}" ]]; then
            echo "${p}"
            return 0
        fi
    done
    return 1
}

detect_stm32_flasher() {
    local forced="${STM32_FLASH_TOOL:-}"
    if [[ -n "${forced}" ]]; then
        echo "${forced}"
        return 0
    fi
    if find_stm32_cube_cli >/dev/null 2>&1; then
        echo "cube"
        return 0
    fi
    if command -v openocd >/dev/null 2>&1; then
        echo "openocd"
        return 0
    fi
    if command -v st-flash >/dev/null 2>&1; then
        echo "st-flash"
        return 0
    fi
    return 1
}

# ---------------------------------------------------------------------------
# MCU1 (ESP32) actions
# ---------------------------------------------------------------------------
esp_ensure_target() {
    if [[ ! -f "${ESP_DIR}/sdkconfig" ]]; then
        info "Initializing ESP-IDF target: esp32"
        idf.py -C "${ESP_DIR}" set-target esp32
    fi
}

esp_build() {
    ensure_esp_idf
    esp_ensure_target
    info "Building MCU1 (ESP32)..."
    idf.py -C "${ESP_DIR}" build
}

esp_flash() {
    local port="${1:-${ESP_PORT:-}}"
    ensure_esp_idf
    esp_ensure_target
    info "Flashing MCU1 (ESP32)..."
    if [[ -n "${port}" ]]; then
        idf.py -C "${ESP_DIR}" -p "${port}" flash
    else
        idf.py -C "${ESP_DIR}" flash
    fi
}

esp_monitor() {
    local port="${1:-${ESP_PORT:-}}"
    ensure_esp_idf
    info "Opening ESP32 monitor (press Ctrl+] to exit)..."
    if [[ -n "${port}" ]]; then
        idf.py -C "${ESP_DIR}" -p "${port}" monitor
    else
        idf.py -C "${ESP_DIR}" monitor
    fi
}

esp_flash_monitor() {
    local port="${1:-${ESP_PORT:-}}"
    ensure_esp_idf
    esp_ensure_target
    info "Flashing & monitoring MCU1 (ESP32) (press Ctrl+] to exit)..."
    if [[ -n "${port}" ]]; then
        idf.py -C "${ESP_DIR}" -p "${port}" flash monitor
    else
        idf.py -C "${ESP_DIR}" flash monitor
    fi
}

esp_clean() {
    info "Cleaning MCU1 (ESP32) build artifacts..."
    rm -rf "${ESP_DIR}/build"
}

# ---------------------------------------------------------------------------
# MCU2 (STM32F103C8T6 Bare-metal) actions
# ---------------------------------------------------------------------------
stm_build() {
    command -v cmake >/dev/null 2>&1 || die "cmake not found."
    ensure_arm_gcc

    local cmake_gen_args=()
    if [[ ! -f "${STM_BUILD_DIR}/CMakeCache.txt" ]] && command -v ninja >/dev/null 2>&1; then
        cmake_gen_args=(-G Ninja)
    fi

    info "Configuring & building MCU2 (STM32F103C8T6)..."
    cmake -S "${STM_DIR}" -B "${STM_BUILD_DIR}" \
        "${cmake_gen_args[@]}" \
        -DCMAKE_TOOLCHAIN_FILE="${STM_TOOLCHAIN_FILE}"
    cmake --build "${STM_BUILD_DIR}"

    arm-none-eabi-objcopy -O binary "${STM_ELF}" "${STM_BIN}"
    arm-none-eabi-objcopy -O ihex   "${STM_ELF}" "${STM_HEX}"

    info "STM32 image size:"
    arm-none-eabi-size "${STM_ELF}"
    info "Outputs: ${STM_ELF}, ${STM_BIN}, ${STM_HEX}"
}

stm_flash_swd() {
    stm_build
    local tool
    tool="$(detect_stm32_flasher)" || die "No STM32 flasher found (STM32_Programmer_CLI, openocd, or st-flash)."

    info "Flashing MCU2 (STM32) over SWD using '${tool}'..."
    case "${tool}" in
        cube)
            local cli
            cli="$(find_stm32_cube_cli)" || die "STM32_Programmer_CLI not found."
            "${cli}" -c port=SWD -w "${STM_ELF}" -v -rst
            ;;
        openocd)
            command -v openocd >/dev/null 2>&1 || die "openocd not found."
            openocd -f interface/stlink.cfg -f target/stm32f1x.cfg \
                -c "program ${STM_ELF} verify reset exit"
            ;;
        st-flash)
            command -v st-flash >/dev/null 2>&1 || die "st-flash not found."
            st-flash --reset write "${STM_BIN}" 0x08000000
            ;;
        *)
            die "Unsupported STM32_FLASH_TOOL='${tool}'. Use: cube | openocd | st-flash"
            ;;
    esac
}

stm_flash_uart() {
    local port="${1:-${STM_UART_PORT:-/dev/ttyUSB1}}"
    local baud="${2:-115200}"
    stm_build
    local cli
    cli="$(find_stm32_cube_cli)" || die "STM32_Programmer_CLI not found (required for UART ROM bootloader flashing)."

    info "Flashing MCU2 (STM32) via UART ${port} @ ${baud} bps (make sure BOOT0=1 and board is reset)..."
    "${cli}" -c "port=${port}" "br=${baud}" -w "${STM_ELF}" -v -rst
}

stm_clean() {
    info "Cleaning MCU2 (STM32) build artifacts..."
    rm -rf "${STM_BUILD_DIR}"
}

# ---------------------------------------------------------------------------
# Diagnostics & help
# ---------------------------------------------------------------------------
run_doctor() {
    echo "=== Toolchain Doctor ==="
    if command -v idf.py >/dev/null 2>&1; then
        echo "  ESP-IDF        : OK ($(command -v idf.py))"
    elif export_sh="$(find_esp_idf_export)"; then
        echo "  ESP-IDF        : OK (auto-load via ${export_sh})"
    else
        echo "  ESP-IDF        : MISSING (set IDF_PATH=/path/to/esp-idf)"
    fi

    if command -v cmake >/dev/null 2>&1; then
        echo "  CMake          : OK ($(cmake --version | head -n 1))"
    else
        echo "  CMake          : MISSING"
    fi

    if gcc_bin="$(find_arm_gcc_bin)"; then
        echo "  ARM GCC        : OK (${gcc_bin}/arm-none-eabi-gcc)"
    else
        echo "  ARM GCC        : MISSING (set ARM_GCC_BIN or install gcc-arm-none-eabi)"
    fi

    if cli="$(find_stm32_cube_cli)"; then
        echo "  STM32 Flasher  : OK (STM32_Programmer_CLI -> ${cli})"
    elif command -v openocd >/dev/null 2>&1; then
        echo "  STM32 Flasher  : OK (openocd -> $(command -v openocd))"
    elif command -v st-flash >/dev/null 2>&1; then
        echo "  STM32 Flasher  : OK (st-flash -> $(command -v st-flash))"
    else
        echo "  STM32 Flasher  : MISSING (install STM32CubeProgrammer, openocd, or stlink-tools)"
    fi

    echo "  Serial Ports   :"
    local ports=()
    local p
    for p in /dev/ttyUSB* /dev/ttyACM*; do
        [[ -e "${p}" ]] && ports+=("${p}")
    done
    if [[ ${#ports[@]} -eq 0 ]]; then
        echo "    (none detected)"
    else
        for p in "${ports[@]}"; do
            echo "    - ${p}"
        done
    fi
}

show_help() {
    cat <<'EOF'
Usage: ./build.sh <target> <action> [args...]

Targets & Actions:
  esp build                      Build MCU1 (ESP32) firmware
  esp flash [PORT]               Build & flash MCU1 (PORT optional; auto-detects or uses $ESP_PORT)
  esp monitor [PORT]             Open ESP32 serial monitor (Ctrl+] to exit)
  esp fm [PORT]                  Flash + open monitor (alias: flash-monitor)
  esp clean                      Remove ESP32 build directory

  stm build                      Build MCU2 (STM32F103C8T6) -> .elf/.bin/.hex
  stm flash                      Build & flash MCU2 via ST-Link SWD (auto: CubeProgrammer/openocd/st-flash)
  stm flash-uart [PORT] [BAUD]   Build & flash MCU2 via STM32 UART ROM bootloader (default: /dev/ttyUSB1 115200)
  stm clean                      Remove STM32 build directory

  all build                      Build both ESP32 and STM32 firmware
  all clean                      Clean both build directories

  doctor                         Check installed toolchains & connected serial ports
  help                           Show this help message

Environment Overrides (for other dev machines):
  IDF_PATH=/path/to/esp-idf
  ARM_GCC_BIN=/path/to/gcc-arm-none-eabi/bin
  STM32_PRG_PATH=/path/to/stm32cubeprogrammer/bin
  STM32_FLASH_TOOL=cube|openocd|st-flash
  ESP_PORT=/dev/ttyUSB0
  STM_UART_PORT=/dev/ttyUSB1
EOF
}

main() {
    local target="${1:-help}"
    local action="${2:-}"

    case "${target}" in
        esp)
            case "${action}" in
                build)               esp_build ;;
                flash)               esp_flash "${3:-}" ;;
                monitor)             esp_monitor "${3:-}" ;;
                fm|flash-monitor)    esp_flash_monitor "${3:-}" ;;
                clean)               esp_clean ;;
                *)                   show_help; exit 1 ;;
            esac
            ;;
        stm)
            case "${action}" in
                build)               stm_build ;;
                flash)               stm_flash_swd ;;
                flash-uart)          stm_flash_uart "${3:-}" "${4:-}" ;;
                clean)               stm_clean ;;
                *)                   show_help; exit 1 ;;
            esac
            ;;
        all)
            case "${action}" in
                build)               esp_build; stm_build ;;
                clean)               esp_clean; stm_clean ;;
                *)                   show_help; exit 1 ;;
            esac
            ;;
        doctor)
            run_doctor
            ;;
        help|-h|--help)
            show_help
            ;;
        *)
            show_help
            exit 1
            ;;
    esac
}

main "$@"
