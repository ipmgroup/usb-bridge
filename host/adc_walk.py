#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Interactive ADC walk: wait until the test voltage shows up on each channel.

usage: adc_walk.py VOLTS [CH...]
For every channel in turn it polls until the reading is stable within 2 % of
VOLTS for one second, prints the result and moves to the next channel.
A channel is "stable" when 20 consecutive samples have a spread < 8 LSB
(floating inputs swing by hundreds of LSB, see adc_read.py).
"""
import glob, sys, time

NAMES = ["A1 PA2  CN9 pin 3", "A2 PC3  CN9 pin 5", "A3 PB0  CN9 pin 7", "A4 PC1  CN9 pin 9",
         "A5 PC0  CN9 pin 11", "A6 PB1  CN10 pin 7", "A8 PA1  CN10 pin 11"]
volts = float(sys.argv[1])
chans = [int(c) for c in sys.argv[2:]] or list(range(7))
dev = next(d for d in glob.glob("/sys/bus/iio/devices/iio:device*")
           if open(d + "/name").read().strip() == "dln2-adc")
scale = float(open(dev + "/scale").read())


def sample(ch, n=20):
    return [int(open(f"{dev}/in_voltage{ch}_raw").read()) for _ in range(n)]


for ch in chans:
    print(f"ch{ch} {NAMES[ch]}: waiting for {volts:.3f} V ...", flush=True)
    t0 = time.time()
    while True:
        v = sample(ch)
        m = sum(v) / len(v) * scale
        if max(v) - min(v) < 8 and abs(m - volts) < 0.02 * max(volts, 0.1) + 0.01:
            time.sleep(1)
            v = sample(ch, 50)
            m = sum(v) / len(v) * scale
            if max(v) - min(v) < 8:
                print(f"ch{ch} OK  {m:.3f} V  (raw {sum(v) / len(v):.1f}, {min(v)}..{max(v)}, "
                      f"error {(m - volts) * 1000:+.0f} mV)", flush=True)
                break
        if time.time() - t0 > 600:
            print(f"ch{ch} TIMEOUT, last {m:.3f} V", flush=True)
            break
        time.sleep(0.3)
