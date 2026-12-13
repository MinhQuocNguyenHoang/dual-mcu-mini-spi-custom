cmake_minimum_required(VERSION 3.16)
project(mcu2_stm32 C ASM)

set(MCU_FLAGS
    -mcpu=cortex-m3
    -mthumb
    -ffunction-sections
    -fdata-sections
)

add_executable(${PROJECT_NAME}.elf
    startup/startup.c
    src/main.c
    src/bsp_rcc_systick.c
    src/bsp_spi_slave.c
    src/bsp_laundry_io.c
    src/bsp_i2c_bus.c
    src/bsp_oled.c
    src/bsp_uart_log.c
    ../../shared/src/ring_buffer.c
    ../../shared/src/slave_handler.c
    ../../shared/src/spi_proto.c
    ../../shared/src/laundry_ctrl.c
)

target_include_directories(${PROJECT_NAME}.elf PRIVATE
    src
    third_party/cmsis
    ../../shared/include
    ../../hal/common
    ../../hal/mcu2
)

target_compile_definitions(${PROJECT_NAME}.elf PRIVATE
    STM32F103xB
)

target_compile_options(${PROJECT_NAME}.elf PRIVATE
    ${MCU_FLAGS}
    $<$<COMPILE_LANGUAGE:C>:-std=c99 -g3 -Og -Wall -Wextra>
)

target_link_options(${PROJECT_NAME}.elf PRIVATE
    ${MCU_FLAGS}
    -T${CMAKE_CURRENT_SOURCE_DIR}/linker/stm32f103c8t6.ld
    -Wl,--gc-sections
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.map
    -nostartfiles
    --specs=nano.specs
    --specs=nosys.specs
)
