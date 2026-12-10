#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Loop test: DAC1 OUT1 (PA4, CN7 pin 9) wired to ADC channel N (default 0 = A1, CN9 pin 3).

usage: dac_adc_loop.py [ADC_CH] [--unbuffered]
Sets a list of DAC voltages and reads them back through the IIO ADC.
"""
import glob, os, sys, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "python"))
from dac import Dac

args = [a for a in sys.argv[1:] if not a.startswith("--")]
ch = int(args[0]) if args else 0
buffered = "--unbuffered" not in sys.argv

dev = next(d for d in glob.glob("/sys/bus/iio/devices/iio:device*")
           if open(d + "/name").read().strip() == "dln2-adc")
scale = float(open(dev + "/scale").read())


def adc(n=20):
    v = [int(open(f"{dev}/in_voltage{ch}_raw").read()) for _ in range(n)]
    return sum(v) / n * scale


d = Dac()
d.enable(buffered)
vdda = d.info()["vdda_mv"] / 1000
print(f"DAC {'buffered' if buffered else 'unbuffered'}, VDDA {vdda:.3f} V, ADC channel {ch}")
print(f"{'set V':>7} {'code':>5} {'ADC V':>7} {'error mV':>9}")
worst = 0.0
lo, hi = (0.2, vdda - 0.2) if buffered else (0.0, vdda)
for target in (0.0, 0.1, 0.2, 0.5, 1.0, 1.5, 1.65, 2.0, 2.5, 3.0, 3.1, vdda):
    code, v = d.set_volts(target, vdda * 1000)
    time.sleep(0.01)
    m = adc()
    err = (m - v) * 1000
    inside = lo <= v <= hi
    if inside:
        worst = max(worst, abs(err))
    print(f"{v:7.3f} {code:5d} {m:7.3f} {err:+9.1f}{'' if inside else '   (outside buffer range)'}")
d.set_code(0)
d.disable()
print(f"worst error inside {lo:.1f}..{hi:.2f} V: {worst:.1f} mV")
