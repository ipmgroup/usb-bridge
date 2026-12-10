// SPDX-License-Identifier: CC0-1.0
// Board I/O map and low-level helpers for the NUCLEO-U5A5ZJ-Q bridge.
// DLN2 pin / gpiochip line number = Arduino number (D0..D15 = 0..15, A0..A5 = 16..21, LED = 22).
// See docs/PINOUT.md.
#ifndef BOARD_IO_H_
#define BOARD_IO_H_

#include <stdbool.h>
#include <stdint.h>
#include "stm32u5xx.h"

#ifndef DLN2_UINT_DEFINED
#define DLN2_UINT_DEFINED
typedef unsigned int uint;
#endif

typedef struct {
    GPIO_TypeDef *port;
    uint8_t pin;     // 0..15
    uint8_t adc_ch;  // ADC1 channel, 0xff = none
} io_pin_t;

#define IO_NUM_PINS   23
#define IO_PIN_LED    22
#define IO_NO_ADC     0xff

extern const io_pin_t io_pins[IO_NUM_PINS];

// SPI1 pins (Arduino D13/D12/D11) and chip selects
#define IO_SPI_SCK    13
#define IO_SPI_MISO   12
#define IO_SPI_MOSI   11
#define IO_SPI_CS0    10   // D10 / PD14
#define IO_SPI_CS1    7    // D7 / PF13 (Semtech shield NSS)
#define IO_SPI_NUM_CS 2

// I2C1 pins (Arduino D15/D14)
#define IO_I2C_SCL    15
#define IO_I2C_SDA    14

enum io_mode { IO_MODE_INPUT = 0, IO_MODE_OUTPUT = 1, IO_MODE_AF = 2, IO_MODE_ANALOG = 3 };
enum io_pull { IO_PULL_NONE = 0, IO_PULL_UP = 1, IO_PULL_DOWN = 2 };

void io_init(void);
void io_set_mode(uint pin, enum io_mode mode);
void io_set_af(uint pin, uint af, bool open_drain);
void io_set_pull(uint pin, enum io_pull pull);
void io_set_speed(uint pin, uint speed);  // 0 low .. 3 very high

static inline void io_put(uint pin, bool v)
{
    const io_pin_t *p = &io_pins[pin];
    p->port->BSRR = v ? (1u << p->pin) : (1u << (p->pin + 16));
}

static inline bool io_get(uint pin)
{
    const io_pin_t *p = &io_pins[pin];
    return (p->port->IDR >> p->pin) & 1u;
}

static inline bool io_get_out(uint pin)
{
    const io_pin_t *p = &io_pins[pin];
    return (p->port->ODR >> p->pin) & 1u;
}

static inline bool io_is_output(uint pin)
{
    const io_pin_t *p = &io_pins[pin];
    return ((p->port->MODER >> (2 * p->pin)) & 3u) == IO_MODE_OUTPUT;
}

// cycle counter delays (DWT), SystemCoreClock = 160 MHz
static inline uint32_t io_cycles(void) { return DWT->CYCCNT; }
static inline void io_delay_cycles(uint32_t n)
{
    uint32_t t0 = DWT->CYCCNT;
    while ((DWT->CYCCNT - t0) < n) {}
}
static inline void io_delay_us(uint32_t us) { io_delay_cycles(us * (SystemCoreClock / 1000000u)); }

uint32_t io_uid32(void);

#endif
