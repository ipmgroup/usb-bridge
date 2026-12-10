// SPDX-License-Identifier: CC0-1.0
// Board I/O map for the NUCLEO-U5A5ZJ-Q bridge, see docs/PINOUT.md.
#include "board_io.h"

const io_pin_t io_pins[IO_NUM_PINS] = {
    [0]  = { GPIOG, 8,  IO_NO_ADC },  // D0
    [1]  = { GPIOG, 7,  IO_NO_ADC },  // D1
    [2]  = { GPIOF, 15, IO_NO_ADC },  // D2
    [3]  = { GPIOE, 13, IO_NO_ADC },  // D3  SX126x BUSY
    [4]  = { GPIOF, 14, IO_NO_ADC },  // D4
    [5]  = { GPIOE, 11, IO_NO_ADC },  // D5  SX126x DIO1
    [6]  = { GPIOE, 9,  IO_NO_ADC },  // D6
    [7]  = { GPIOF, 13, IO_NO_ADC },  // D7  CS1
    [8]  = { GPIOF, 12, IO_NO_ADC },  // D8  TXEN / ANT_SW
    [9]  = { GPIOD, 15, IO_NO_ADC },  // D9  RXEN
    [10] = { GPIOD, 14, IO_NO_ADC },  // D10 CS0
    [11] = { GPIOA, 7,  IO_NO_ADC },  // D11 MOSI
    [12] = { GPIOA, 6,  IO_NO_ADC },  // D12 MISO
    [13] = { GPIOA, 5,  IO_NO_ADC },  // D13 SCK
    [14] = { GPIOB, 9,  IO_NO_ADC },  // D14 SDA
    [15] = { GPIOB, 8,  IO_NO_ADC },  // D15 SCL
    [16] = { GPIOA, 3,  8 },          // A0  SX126x NRESET
    [17] = { GPIOA, 2,  7 },          // A1
    [18] = { GPIOC, 3,  4 },          // A2
    [19] = { GPIOB, 0,  15 },         // A3
    [20] = { GPIOC, 1,  2 },          // A4
    [21] = { GPIOC, 0,  1 },          // A5
    [22] = { GPIOC, 7,  IO_NO_ADC },  // LD1 green LED
};

void io_set_mode(uint pin, enum io_mode mode)
{
    const io_pin_t *p = &io_pins[pin];
    uint32_t sh = 2u * p->pin;
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    p->port->MODER = (p->port->MODER & ~(3u << sh)) | ((uint32_t)mode << sh);
    __set_PRIMASK(primask);
}

void io_set_af(uint pin, uint af, bool open_drain)
{
    const io_pin_t *p = &io_pins[pin];
    volatile uint32_t *afr = &p->port->AFR[p->pin >> 3];
    uint32_t sh = 4u * (p->pin & 7u);
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    *afr = (*afr & ~(0xfu << sh)) | ((uint32_t)af << sh);
    if (open_drain)
        p->port->OTYPER |= 1u << p->pin;
    else
        p->port->OTYPER &= ~(1u << p->pin);
    __set_PRIMASK(primask);
    io_set_mode(pin, IO_MODE_AF);
}

void io_set_pull(uint pin, enum io_pull pull)
{
    const io_pin_t *p = &io_pins[pin];
    uint32_t sh = 2u * p->pin;
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    p->port->PUPDR = (p->port->PUPDR & ~(3u << sh)) | ((uint32_t)pull << sh);
    __set_PRIMASK(primask);
}

void io_set_speed(uint pin, uint speed)
{
    const io_pin_t *p = &io_pins[pin];
    uint32_t sh = 2u * p->pin;
    p->port->OSPEEDR = (p->port->OSPEEDR & ~(3u << sh)) | ((speed & 3u) << sh);
}

uint32_t io_uid32(void)
{
    volatile uint32_t *uid = (volatile uint32_t *)UID_BASE;
    return uid[0] ^ uid[1] ^ uid[2];
}

void io_init(void)
{
    // GPIO clocks are enabled by the BSP board_init(); VddIO2 too (port G).
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    RCC->APB3ENR |= RCC_APB3ENR_SYSCFGEN;

    // Every user line starts as a high-impedance input, like after reset.
    for (uint i = 0; i < IO_NUM_PINS; i++) {
        if (i == IO_PIN_LED)
            continue;
        io_set_pull(i, IO_PULL_NONE);
        io_set_mode(i, IO_MODE_INPUT);
    }
}
