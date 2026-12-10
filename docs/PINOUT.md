# USB IO bridge on NUCLEO-U5A5ZJ-Q: interface pinout (draft v0.1)

Source: UM2861 Rev 10, tables 15-18 (Zio/ARDUINO connectors CN7-CN10).
Rule: everything sits on the ARDUINO Uno V3 part of the Zio connectors, so an
Arduino-format shield (e.g. Semtech SX1262MB2xAS) plugs in directly and a
hand-wired module uses the same labels.

## Fixed board resources (do not use)

| Pin | Use on the board |
|---|---|
| PA11/PA12 | USB (USER USB-C, HS PHY) |
| PA15, PB15, PB5, PC2 | UCPD CC1/CC2, DBn, VBUS_SENSE (SB6/SB46 ON by default) -> A7 (PC2) and D22 (PB5) are not used |
| PA9/PA10 | USART1 -> ST-LINK VCP: firmware debug log |
| PA13/PA14 | SWD |
| PC7 | LD1 green LED (activity) |
| PC13 | B1 user button |

## SPI (DLN2 SPI port 0) -> SPI1, AF5

| Signal | Arduino | Pin | Notes |
|---|---|---|---|
| SCK | D13 | PA5 | |
| MISO | D12 | PA6 | |
| MOSI | D11 | PA7 | |
| CS0 | D10 | PD14 | GPIO-driven CS (no NSS AF on this pin) — generic Arduino CS |
| CS1 | D7 | PF13 | GPIO-driven CS — Semtech SX126x shield NSS |

SPI1 kernel clock = PCLK2 160 MHz, prescaler only /2../256 -> 10 MHz (/16) for SX1262
(max 16 MHz), 5 MHz (/32), ... Exact arbitrary clocks would need PLL2/PLL3 as SPI kernel clock.

## I2C (DLN2 I2C port 0) -> I2C1, AF4

| Signal | Arduino | Pin | Notes |
|---|---|---|---|
| SCL | D15 | PB8 | external pull-ups needed (none on the Nucleo) |
| SDA | D14 | PB9 | |

## GPIO (DLN2 GPIO, one gpiochip)

Line number = Arduino number, so `gpioset <chip> 7=1` means D7.

| Line | Arduino | Pin | EXTI | SX1262 role (Semtech shield map) |
|---|---|---|---|---|
| 0 | D0 | PG8 | 8 | |
| 1 | D1 | PG7 | 7 | |
| 2 | D2 | PF15 | 15 | |
| 3 | D3 | PE13 | 13 | BUSY (input, edge event) |
| 4 | D4 | PF14 | 14 | |
| 5 | D5 | PE11 | 11 | DIO1 (input, edge event) |
| 6 | D6 | PE9 | 9 | |
| 7 | D7 | PF13 | 13 | NSS (CS1, owned by SPI when enabled) |
| 8 | D8 | PF12 | 12 | ANT_SW |
| 9 | D9 | PD15 | 15 | |
| 10 | D10 | PD14 | 14 | (CS0, owned by SPI when enabled) |
| 11-13 | D11-D13 | PA7/PA6/PA5 | | owned by SPI when enabled |
| 14-15 | D14-D15 | PB9/PB8 | | owned by I2C when enabled |
| 16 | A0 | PA3 | 3 | NRESET |
| 17 | A1 | PA2 | 2 | |
| 18 | A2 | PC3 | 3 | |
| 19 | A3 | PB0 | 0 | |
| 20 | A4 | PC1 | 1 | |
| 21 | A5 | PC0 | 0 | |
| 22 | LED | PC7 | 7 | LD1 (output only while not used for activity) |

EXTI constraint (STM32): one EXTI line per pin number across all ports. Two lines with the
same pin number cannot both have edge events at the same time (e.g. D3/PE13 and D7/PF13,
D0/PG8 and D15/PB8). The firmware must return an error on `SET_EVENT_CFG` for the second one.
BUSY (EXTI13) and DIO1 (EXTI11) have no conflict in the SX1262 map.

Lines claimed by SPI/I2C/ADC are rejected by GPIO (`dln2_pin_request` ownership, as on the Pico).

## ADC (DLN2 ADC port 0) -> ADC1 (14 bit, reported as 10 bit like the DLN2 kernel driver expects)

| DLN2 ch | Arduino | Pin | ADC1 input |
|---|---|---|---|
| 0 | A1 | PA2 | IN7 |
| 1 | A2 | PC3 | IN4 |
| 2 | A3 | PB0 | IN15 |
| 3 | A4 | PC1 | IN2 |
| 4 | A5 | PC0 | IN1 |
| 5 | A6 | PB1 | IN16 |
| 6 | A8 | PA1 | IN6 |
| 7 | — | internal | VREFINT / temperature (optional) |

A0 (PA3, IN8) is left to GPIO because the SX126x shield uses it as NRESET.
A1 (PA2) and A3 (PB0) are also OCTOSPI pins on CN10 (D26/D29); OCTOSPI is not used.

## UART (optional, later)

LPUART1 on D0/D1 (PG7/PG8) as a CDC-ACM UART, like the Pico's 2 CDC UARTs.
If enabled, GPIO lines 0/1 are owned by UART.

## SX1262 test bench: Heltec HT-RA62

Module pin numbers from the HT-RA62 datasheet (Rev 1.1, table 2.2). NSS goes to D10 (CS0,
spidev chip select 0, same as the Pico setup). Signal roles follow the Semtech shield map, so a
shield and the module use the same lines.

| Signal | HT-RA62 pin | Nucleo | Connector | gpiochip line |
|---|---|---|---|---|
| 3V3 | 3 | 3V3 | CN8 pin 7 | — |
| GND | 2, 9, 16 | GND | CN8 pin 11/13, CN7 pin 8 | — |
| SCK | 12 | D13 / PA5 | CN7 pin 10 | (SPI) |
| MISO | 13 | D12 / PA6 | CN7 pin 12 | (SPI) |
| MOSI | 14 | D11 / PA7 | CN7 pin 14 | (SPI) |
| NSS | 15 | D10 / PD14 | CN7 pin 16 | (SPI CS0) |
| RST | 4 | A0 / PA3 | CN9 pin 1 | 16 |
| BUSY | 10 | D3 / PE13 | CN10 pin 10 | 3 |
| DIO1 | 6 | D5 / PE11 | CN10 pin 6 | 5 |
| TXEN | 5 | D8 / PF12 | CN7 pin 20 | 8 (optional) |
| RXEN | 11 | D9 / PD15 | CN7 pin 18 | 9 (optional) |

Power the module from 3V3 only, never 5V/VIN. DIO2/DIO3 stay unconnected.

The host tools default to the Pico lines (RST 20, BUSY 21, DIO1 22). On this board pass the
lines explicitly:

```sh
sx126x_probe -s /dev/dln2/spidev-<serial> -g /dev/dln2/gpiochip-<serial> -r 16 -b 3 -d 5
mlrs-tx ... --rst 16 --busy 3 --dio 5
```
