# ADA Pilot carrier on the usb-bridge (instead of Feather STM32F405, U4 = Adafruit 4382)

Source: [ipmgroup/ada_pilot_hw](https://github.com/ipmgroup/ada_pilot_hw), `ada_pilot_hw.kicad_sch` (netlist exported with
`kicad-cli sch export netlist`, KiCad 10.0.8). U4 pad numbers are the pads of the
Feather footprint `ADA_FEATHER_STM32F405_SMD`: pads 1-16 = long Feather header,
pads 17-28 = short header (Feather labels from the Adafruit pinout).
Nucleo pins and connector numbers as in `README.md` / `docs/PINOUT.md`.

## Wiring

| U4 pad | Feather label | F405 pin | Net on carrier | Goes to | Nucleo pin | Connector | Linux |
|---|---|---|---|---|---|---|---|
| 2, 3 | 3V | 3V3 | 3V3 | U5, U6, U7 supply | 3V3 | CN8 pin 7 | — |
| 4 | GND | GND | GND | | GND | CN8 pin 11 | — |
| 26 | USB | VBUS | 5V | U2 (3V3_GPS for SAM-M8Q), U3 CAN, P4/P5 pin 1 | 5V | CN8 pin 9 | — |
| 6 | A1 | PA5 | /SPI1_SCK | U5 ICM-42670-P SCLK | D13 PA5 | CN7 pin 10 | spidev |
| 7 | A2 | PA6 | /SPI1_MISO | U5 SDO | D12 PA6 | CN7 pin 12 | spidev |
| 8 | A3 | PA7 | /SPI1_MOSI | U5 SDI | D11 PA7 | CN7 pin 14 | spidev |
| 5 | A0 | PA4 | /SPI1_CS | U5 CS | D10 PD14 | CN7 pin 16 | spidev chip select 0 |
| 9 | A4 | PC4 | /MPU_DRDY | U5 INT1 (68 Ω) | D2 PF15 | CN10 pin 12 | gpio line 2 |
| 10 | A5 | PC5 | /MPU_DRDY1 | U5 INT2 (68 Ω) | D4 PF14 | CN10 pin 8 | gpio line 4 (optional) |
| 18 | SCL | PB6 | /SCL1 | U6 DPS310, U7 BMM150, U8 SAM-M8Q (68 Ω), P4 pin 2 | D15 PB8 | CN7 pin 2 | i2c |
| 17 | SDA | PB7 | /SDA1 | U6, U7, U8 (68 Ω), P4 pin 3 | D14 PB9 | CN7 pin 4 | i2c |
| 20 | 6 | PC6 | /TX6 | U8 SAM-M8Q RX (470 Ω) | D1 PG7 (UART0 TX) | CN10 pin 14 | uart0 |
| 19 | 5 | PC7 | /RX6 | U8 SAM-M8Q TX (470 Ω) | D0 PG8 (UART0 RX) | CN10 pin 16 | uart0 |
| 15 | TX | PB10 | /TX3 | P5 pin 2 (telemetry) | D53 PD5 (UART1 TX) | CN9 pin 6 | uart1 (optional) |
| 14 | RX | PB11 | /RX3 | P5 pin 3 | D52 PD6 (UART1 RX) | CN9 pin 4 | uart1 (optional) |
| 24 | 12 | PC2 | /VSENSE2 | P6 pin 3 (68 Ω, 1 MΩ to GND) | A1 PA2 | CN9 pin 3 | ADC ch0 (optional) |
| 23 | 11 | PC3 | /VSENSE3 | P6 pin 4 (68 Ω, 1 MΩ to GND) | A2 PC3 | CN9 pin 5 | ADC ch1 (optional) |

Not connected / not supported by the bridge:

| U4 pad | F405 pin | Net | Why |
|---|---|---|---|
| 21, 22 | PB8, PB9 | /CAN1_RX, /CAN1_TX → U3 MCP2551 | no CAN in DLN2 / usb-bridge |
| 11, 13, 12 | PB13, PB14, PB15 | /ESC1, /ESC2, /RCIN → P3 | PWM/RC capture not in DLN2 (could be plain GPIO lines) |
| 25 | PC1 | /LED | only the Feather's own LED, nothing on the carrier |
| 1, 16, 27, 28 | RESET, BOOT, EN, VBAT | unconnected | |

## Devices and expected identity

| Ref | Part | Bus | Address / CS | Identity check | Straps on the carrier |
|---|---|---|---|---|---|
| U5 | ICM-42670-P | SPI, mode 0/3, ≤ 24 MHz | CS0 (D10) | WHO_AM_I reg 0x75 = 0x67 | FSYNC to net tie J2 |
| U6 | DPS310 | I2C | 0x77 | PRODUCT_ID reg 0x0D = 0x10 | SDO open (internal pull-up → 0x77), CSB open |
| U7 | BMM150 | I2C | 0x10 | CHIP_ID reg 0x40 = 0x32, after power bit reg 0x4B = 0x01 | PS = 3V3 (I2C), CSB = GND, SDO (C1) = GND |
| U8 | SAM-M8Q | UART 9600 8N1 (NMEA) and I2C/DDC | DDC 0x42 | NMEA `$GNRMC`/`$GNGGA` on uart0; DDC bytes-available regs 0xFD/0xFE | RST 100 kΩ pull-up, SAFEBOOT open, TIMEPULSE → blue LED D3 |

Addresses: DPS310 and BMM150 from the strap pins in the schematic plus the
datasheets (DPS310 SDO internal pull-up = 0x77; BMM150 CSB = 0, SDO = 0 →
0x10); confirm with an I2C scan before relying on them.

## Things to watch

1. **I2C pull-ups.** The 10 kΩ SDA/SCL pull-ups are on the Feather, not on the
   carrier (R4, R5, R12, R14 are 68 Ω series resistors). Without the Feather
   only the Nucleo's internal ~40 kΩ pull-ups remain, too weak for 400 kHz with
   four devices. Add 4.7 kΩ from SDA and SCL to 3V3 (e.g. at the Feather pads
   17/18 or P4).
2. **Power from one source only.** The carrier's 5 V rail (pad 26) is also fed by
   the CAN connectors (U1, via 5V_CAN) and P6 (U9). Power the carrier only from
   the Nucleo (CN8 pin 9), with nothing on P1/P2/P6. The sensors (U5-U7) run from
   the Feather 3V3 pin, so pad 2/3 must get the Nucleo 3V3; the GPS has its own
   AP2112 from 5 V and needs pad 26.
3. **GPS on two buses.** SAM-M8Q is on uart0 (D0/D1, 470 Ω series) and on the I2C
   bus (DDC 0x42). With NMEA on UART it still answers on I2C; that is expected in
   a scan.
4. **UART0 takes GPIO lines 0/1** while the port is open.
5. **IMU interrupt** INT1 → D2 = gpio line 2 (EXTI 15). INT2 → D4 = line 4
   (EXTI 14), different EXTI lines, so both can have edge events.
