# STM32U5 USB I/O Bridge

This project turns the ST [NUCLEO-U5A5ZJ-Q](https://www.st.com/en/evaluation-tools/nucleo-u5a5zj-q.html)
board into a USB high-speed (480 Mbit/s) I/O board.

It implements the USB protocol used by the dln2 Linux drivers, so the
interfaces show up as standard `spidev`, `i2c-dev` and `gpiochip` devices,
and in addition it supports 2 CDC UARTs. The DLN2 core is a port of
[pico-usb-io-board](https://github.com/ipmgroup/pico-usb-io-board), including
its batch commands (one USB exchange per `spi_message` / `i2c_msg[]`).

| Interface | Linux device | Status |
|---|---|---|
| SPI | `/dev/dln2/spidev-<serial>` | tested, SX1262 up to 16 MHz |
| I2C | `/dev/dln2/i2c-<serial>` | tested, BME280 at 400 kHz |
| GPIO | `/dev/dln2/gpiochip-<serial>` | tested, edge events |
| UART x2 | `/dev/dln2/uart0-<serial>`, `uart1-<serial>` | not tested yet |
| ADC | `/dev/dln2/iio-<serial>` | tested, 7 inputs, buffered up to 1 kHz |
| DAC | — | not implemented, see [Wishlist](#wishlist) |

## Pinout

All signals are on the ARDUINO Uno V3 part of the Zio connectors (CN7-CN10),
so an Arduino-format shield plugs in directly. Full table with connector pin
numbers: [docs/PINOUT.md](docs/PINOUT.md).

### SPI — SPI1, 3.3 V

| Signal | Arduino | STM32 | Connector |
|---|---|---|---|
| SCK | D13 | PA5 | CN7 pin 10 |
| MISO | D12 | PA6 | CN7 pin 12 |
| MOSI | D11 | PA7 | CN7 pin 14 |
| CS0 | D10 | PD14 | CN7 pin 16 |
| CS1 | D7 | PF13 | CN10 pin 2 |

- Mode 0-3, 4-16 bits per word, CS driven by firmware (active low).
- Clock: the fastest available one not above the request. Sources are PCLK2
  160 MHz, MSIK 24 MHz and HSI16 16 MHz with dividers 1 (bypass) to 256:
  40, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2.5, 2 MHz ... 62.5 kHz.
- Set it like on any spidev: `SPI_IOC_WR_MAX_SPEED_HZ` or `speed_hz` per transfer.

### I2C — I2C1, 400 kHz

| Signal | Arduino | STM32 | Connector |
|---|---|---|---|
| SCL | D15 | PB8 | CN7 pin 2 |
| SDA | D14 | PB9 | CN7 pin 4 |

- Repeated START between the messages of one `I2C_RDWR`, up to 256 bytes per message.
- The internal pull-ups (~40 kOhm) are enabled; use external 4.7 kOhm for 400 kHz.
- No SMBus quick command / block transfers (limit of the dln2 kernel driver).

### GPIO — one gpiochip, 23 lines

The line number is the Arduino pin number: `gpioset <chip> 7=1` drives D7.

| Line | Arduino | STM32 | Connector | Line | Arduino | STM32 | Connector |
|---|---|---|---|---|---|---|---|
| 0 | D0 | PG8 | CN10 pin 16 | 12 | D12 | PA6 | CN7 pin 12 |
| 1 | D1 | PG7 | CN10 pin 14 | 13 | D13 | PA5 | CN7 pin 10 |
| 2 | D2 | PF15 | CN10 pin 12 | 14 | D14 | PB9 | CN7 pin 4 |
| 3 | D3 | PE13 | CN10 pin 10 | 15 | D15 | PB8 | CN7 pin 2 |
| 4 | D4 | PF14 | CN10 pin 8 | 16 | A0 | PA3 | CN9 pin 1 |
| 5 | D5 | PE11 | CN10 pin 6 | 17 | A1 | PA2 | CN9 pin 3 |
| 6 | D6 | PE9 | CN10 pin 4 | 18 | A2 | PC3 | CN9 pin 5 |
| 7 | D7 | PF13 | CN10 pin 2 | 19 | A3 | PB0 | CN9 pin 7 |
| 8 | D8 | PF12 | CN7 pin 20 | 20 | A4 | PC1 | CN9 pin 9 |
| 9 | D9 | PD15 | CN7 pin 18 | 21 | A5 | PC0 | CN9 pin 11 |
| 10 | D10 | PD14 | CN7 pin 16 | 22 | LD1 green LED | PC7 | on board |
| 11 | D11 | PA7 | CN7 pin 14 | | | | |

- Lines used by an enabled SPI, I2C or UART are reported busy.
- Edge events (rising, falling, both) use the STM32 EXTI lines. EXTI is shared by
  pin number across ports, so two lines with the same pin number cannot both
  have events at the same time (e.g. D3/PE13 and D7/PF13): the second request
  fails with "pin in use".

### UART — USB CDC-ACM

| Port | Signal | Arduino | STM32 | Connector |
|---|---|---|---|---|
| UART0 (interface 1, LPUART1) | TX | D1 | PG7 | CN10 pin 14 |
| | RX | D0 | PG8 | CN10 pin 16 |
| UART1 (interface 3, USART2) | TX | D53 | PD5 | CN9 pin 6 |
| | RX | D52 | PD6 | CN9 pin 4 |

5-8 data bits, parity none/odd/even, 1 or 2 stop bits, baud rate set by the host.
UART0 takes GPIO lines 0/1 while the port is open. D0/D1 are LPUART1 in the
default solder bridge setting (SB25, SB27 ON); USART1 stays on the ST-LINK VCP.

### Power and ground

| Signal | Connector |
|---|---|
| 3V3 (3.3 V logic level of all signals) | CN8 pin 7 |
| 5V | CN8 pin 9 |
| GND | CN8 pin 11, 13; CN7 pin 8; CN9 pin 12, 23; CN10 pin 5, 17 |
| IOREF | CN8 pin 3 |
| NRST | CN8 pin 5 |

CN7 and CN10 carry D0-D15, CN8 power, CN9 A0-A5 and UART1, laid out like an
Arduino Uno. Pin numbers are from UM2861 (tables 15-18).

### ADC — ADC1, IIO device `dln2-adc`

| Channel | Arduino | STM32 | ADC1 input | Connector |
|---|---|---|---|---|
| 0 | A1 | PA2 | IN7 | CN9 pin 3 |
| 1 | A2 | PC3 | IN4 | CN9 pin 5 |
| 2 | A3 | PB0 | IN15 | CN9 pin 7 |
| 3 | A4 | PC1 | IN2 | CN9 pin 9 |
| 4 | A5 | PC0 | IN1 | CN9 pin 11 |
| 5 | A6 | PB1 | IN16 | CN10 pin 7 |
| 6 | A8 | PA1 | IN6 | CN10 pin 11 |
| 7 | — | internal | IN19 | temperature sensor (volts, not °C) |

- Range 0-3.3 V. `in_voltageN_raw * scale` is the pin voltage in volts.
- The Linux driver fixes the scale at 3.3 V / 1024. The firmware converts each
  14-bit result with VDDA measured on VREFINT, so readings stay correct when
  VDDA is not exactly 3.3 V. Measured: 0.000 V at GND, 1.297-1.305 V at 1.30 V
  on all 7 inputs, 3.295 V at 3.3 V.
- Buffered capture (`buffer0`, `scan_elements`, `sampling_frequency`) up to
  1 kHz for all enabled channels at once: `host/adc_stream.py 1000 3`.
- A0 is not an ADC channel here; it stays a GPIO (SX126x NRESET in the examples).
- Channels 0-4 share their pins with GPIO lines 17-21: an enabled ADC channel
  makes the GPIO line busy.

### Reserved on the Nucleo

USB (PA11/PA12, USER USB-C connector), USB-C controller (PA15, PB15, PB5, PC2),
ST-LINK VCP (PA9/PA10), SWD (PA13/PA14), user button (PC13).

### Example: SX1262 (Heltec HT-RA62)

| HT-RA62 pin | Signal | Arduino | Connector | Linux |
|---|---|---|---|---|
| 12 | SCK | D13 | CN7 pin 10 | spidev |
| 13 | MISO | D12 | CN7 pin 12 | spidev |
| 14 | MOSI | D11 | CN7 pin 14 | spidev |
| 15 | NSS | D10 | CN7 pin 16 | chip select 0 |
| 4 | RST | A0 | CN9 pin 1 | gpio line 16 |
| 10 | BUSY | D3 | CN10 pin 10 | gpio line 3 |
| 6 | DIO1 | D5 | CN10 pin 6 | gpio line 5 (edge events) |
| 3 | 3V3 | 3V3 | CN8 pin 7 | |
| 2, 9, 16 | GND | GND | CN8 pin 11 | |

### Example: BME280 / BMP280

| Module | Arduino | Connector |
|---|---|---|
| SCL | D15 | CN7 pin 2 |
| SDA | D14 | CN7 pin 4 |
| VCC | 3V3 | CN8 pin 7 |
| GND | GND | CN8 pin 13 |

SDO to GND gives address 0x76, to 3V3 0x77.

## Wishlist

### DAC output (not implemented)

The STM32U5A5 has one DAC (DAC1) with two 12-bit voltage output channels
(datasheet DS13543, section 3.32 and table 107). Neither the DLN2 protocol nor
the Linux `dln2` drivers have a DAC module, so this needs a protocol extension.

**Pins**

| Channel | STM32 | Arduino | Connector | Conflict |
|---|---|---|---|---|
| DAC1_OUT1 | PA4 | D20 / D24 | CN7 pin 9 and pin 17 | none, free today |
| DAC1_OUT2 | PA5 | D13 | CN7 pin 10 | SPI1 SCK: only usable while SPI is disabled |

So in practice one DAC channel (PA4) is available next to SPI. PA4 would also
need a GPIO line number (23) or stay a DAC-only pin.

**Hardware limits (DS13543 table 107)**

| | Output buffer ON | Output buffer OFF |
|---|---|---|
| Output range | 0.2 V to VDDA - 0.2 V | 0 V to VREF+ |
| Load | ≥ 5 kΩ, ≤ 50 pF | output impedance 10-16 kΩ, ≤ 50 pF |
| Settling, full-scale step to ±1 LSB | typ 1.9 µs, max 3 µs | typ 1.7 µs, max 3 µs (10 pF) |

Reference is VDDA (3.3 V) or VREF+; 8- or 12-bit data; hardware triangle,
noise and sawtooth generators; DMA per channel; sample-and-hold low-power mode.

**Proposed design** (same pattern as the SPI/I2C batch commands)

1. Firmware: new DLN2 module id (not used by Diolan), commands
   `GET_CHANNEL_COUNT`, `ENABLE`/`DISABLE` per channel (claims the pin like
   ADC/GPIO do), `SET_VALUE` (u16, 12-bit), `GET_VALUE`, optional
   `SET_BUFFER` (output buffer on/off) and later `SET_WAVEFORM` for the
   hardware generators or a DMA-fed buffer for streaming.
2. Kernel: out-of-tree `dln2-dac` platform driver in
   [dln2-spidev](https://github.com/ipmgroup/dln2-spidev) registering an IIO
   output device: `out_voltage0_raw` (0-4095), `out_voltage0_scale`
   (VDDA / 4096 in mV, using the VREFINT-measured VDDA), `out_voltage0_powerdown`.
   The `dln2` MFD only creates its fixed cell list, so the driver needs the MFD
   cell added (patched `dln2` module) or a probe hook on the existing device.
3. Without a kernel driver: the same commands from user space over libusb on
   the vendor interface, at the cost of no standard `/dev` node.

**Open questions**

- Is one channel (PA4) enough, or should SPI move so PA5 is free too?
- Static levels only, or waveforms / streaming (DMA, sample rate)?
- Output buffer on (drives 5 kΩ, 0.2 V margins) or off (rail-to-rail, high impedance)?

## Build

Needs an `arm-none-eabi` GCC, CMake, Ninja and a
[TinyUSB](https://github.com/hathach/tinyusb) checkout with the STM32U5
dependencies (`python3 tools/get_deps.py stm32u5`).

```
$ cd usb-bridge/fw
$ cmake -B build -G Ninja -DBOARD=stm32u5a5nucleo -DTINYUSB_ROOT=$HOME/src/tinyusb
$ cmake --build build
```

Flash `build/usb_bridge.hex` over the on-board ST-LINK:

```
$ STM32_Programmer_CLI -c port=SWD mode=UR -w build/usb_bridge.hex -v -rst
```

Connect the **USER USB-C** connector to the host. The ST-LINK cable only
flashes and powers the board.

## Linux setup

The in-tree `dln2` driver only matches the Diolan USB id. The udev rule
registers this board's id and loads the drivers; the batching `spi-dln2x` /
`i2c-dln2x` modules come from
[dln2-spidev](https://github.com/ipmgroup/dln2-spidev).

```
$ sudo cp udev/99-dln2-usb-bridge.rules /etc/udev/rules.d/
$ sudo udevadm control --reload
```

Replug the board. Users in `plugdev` get SPI, I2C, GPIO and the batch switch,
users in `dialout` get the UARTs; no root is needed afterwards.

## Tests

| Tool | What it checks |
|---|---|
| `host/i2c_full_check.py /dev/dln2/i2c-<serial>` | 12 I2C checks against a BME280/BMP280 |
| `host/bmp280_check.py /dev/dln2/i2c-<serial>` | scan, chip id, temperature and pressure |
| `host/adc_read.py` | all ADC channels, mean/min/max |
| `host/adc_walk.py VOLTS` | interactive: waits for a test voltage on each channel |
| `host/adc_stream.py HZ SECS` | buffered IIO capture, achieved rate and jitter |
| `host/gpio_pull_check.py /dev/dln2/gpiochip-<serial> LINE...` | wiring check: GND / 3V3 / floating via pull-up and pull-down |
| `sx126x_probe` (mLRS `tools/linux`) | SX1262 reset, BUSY, TCXO, SPI/GPIO/DIO1 latencies |
| `spi_bench`, `i2c_bench` (dln2-spidev `tests/bench`) | round-trip latency and lengths 1..256 |

Measured with an x86 host (`spi_bench`, SX1262 register reads, batching on):

| | Pico (USB FS, 5.68 MHz) | this board (USB HS, 16 MHz) |
|---|---|---|
| 1 transfer, 6 B | 114 us | 67 us |
| 2 transfers, 4 + 14 B | 146 us | 76 us |

I2C at 400 kHz (`i2c_bench`, BME280, register address write + read with
repeated START), `i2c-dln2x` batch on / off:

| | batch=1 | batch=0 |
|---|---|---|
| read 1 B | 146 us | 195 us |
| read 6 B | 256 us | 305 us |
| 4 register reads in one `I2C_RDWR` (8 msgs) | 438 us | 780 us |

## License

Unless otherwise stated, all code and data is licensed under a
[CC0 license](https://creativecommons.org/publicdomain/zero/1.0/).
The DLN2 core in `fw/src/dln2` is derived from
[pico-usb-io-board](https://github.com/notro/pico-usb-io-board) by Noralf Trønnes (CC0).

The USB id is `1d50:6171` from the
[Openmoko range](https://github.com/openmoko/openmoko-usb-oui). **Note:** in the
Openmoko registry 0x6171 is assigned to another project; this id is a
placeholder until a product id is requested for this board.
