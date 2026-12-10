// SPDX-License-Identifier: CC0-1.0
// USB IO bridge firmware for NUCLEO-U5A5ZJ-Q: DLN2 (SPI, GPIO, ...) + 2 CDC UARTs.
// Pin map: docs/PINOUT.md.
#include "bsp/board_api.h"
#include "tusb.h"
#include "board_io.h"
#include "cdc_uart.h"
#include "dln2/dln2.h"

int main(void)
{
    board_init();
    io_init();

    // every Arduino line is usable; the LED line is output-only (checked in dln2-gpio.c)
    dln2_pin_set_available((1u << IO_NUM_PINS) - 1);
    dln2_gpio_init();
    dln2_spi_init();
    cdc_uart_init();

    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO};
    tusb_init(BOARD_TUD_RHPORT, &dev_init);
    board_init_after_tusb();

    while (1) {
        tud_task();
        dln2_gpio_task();
        dln2_adc_task();
        cdc_uart_task();
    }
}
