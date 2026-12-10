# SPDX-License-Identifier: CC0-1.0
cmake_minimum_required(VERSION 3.20)
set(TINYUSB_ROOT $ENV{HOME}/src/tinyusb-latest CACHE PATH "TinyUSB checkout")
include(${TINYUSB_ROOT}/hw/bsp/family_support.cmake)
project(usb_bridge C CXX ASM)
family_initialize_project(${PROJECT_NAME} ${CMAKE_CURRENT_LIST_DIR})
add_executable(${PROJECT_NAME})
target_sources(${PROJECT_NAME} PUBLIC
    src/main.c
    src/usb_descriptors.c
    src/board_io.c
    src/spi_hw.c
    src/i2c_hw.c
    src/adc_hw.c
    src/dac_hw.c
    src/vendor_ctrl.c
    src/cdc_uart.c
    src/dln2/dln2.c
    src/dln2/driver.c
    src/dln2/dln2-pin.c
    src/dln2/dln2-spi.c
    src/dln2/dln2-gpio.c
    src/dln2/dln2-i2c.c
    src/dln2/dln2-adc.c
)
target_include_directories(${PROJECT_NAME} PUBLIC src src/dln2)
# The DLN2 core comes from pico-usb-io-board and is not -Wextra clean.
set_source_files_properties(
    src/dln2/dln2.c src/dln2/driver.c src/dln2/dln2-pin.c src/dln2/dln2-spi.c src/dln2/dln2-gpio.c src/dln2/dln2-i2c.c src/dln2/dln2-adc.c
    PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter;-Wno-sign-compare;-Wno-unused-function;-Wno-missing-prototypes;-Wno-cast-align;-Wno-unused-variable;-Wno-conversion;-Wno-sign-conversion;-Wno-cast-qual;-Wno-shadow;-Wno-pointer-arith;-Wno-missing-field-initializers;-Wno-unused-but-set-variable;-Wno-strict-prototypes;-Wno-redundant-decls")
family_configure_device_example(${PROJECT_NAME} noos)
