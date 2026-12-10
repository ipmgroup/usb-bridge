#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Read every channel of the DLN2 ADC through IIO sysfs.

usage: adc_read.py [N]    N samples per channel (default 20)

Prints mean/min/max raw and volts (raw * scale) per channel, so a channel
wired to GND / 3V3 stands out against the floating ones.
"""
import glob, sys

N = int(sys.argv[1]) if len(sys.argv) > 1 else 20
NAMES = ["A1 PA2  CN9-3", "A2 PC3  CN9-5", "A3 PB0  CN9-7", "A4 PC1  CN9-9",
         "A5 PC0  CN9-11", "A6 PB1  CN10-7", "A8 PA1  CN10-11", "temp sensor"]

dev = next(d for d in glob.glob("/sys/bus/iio/devices/iio:device*")
           if open(d + "/name").read().strip() == "dln2-adc")
scale = float(open(dev + "/scale").read())
for ch, name in enumerate(NAMES):
    v = [int(open(f"{dev}/in_voltage{ch}_raw").read()) for _ in range(N)]
    m = sum(v) / N
    print(f"ch{ch} {name:16s} raw {m:7.1f} ({min(v):4d}..{max(v):4d})  {m * scale:6.3f} V")
