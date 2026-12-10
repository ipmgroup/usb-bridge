#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Buffered ADC capture through IIO (triggered buffer of dln2-adc).

usage: adc_stream.py HZ SECONDS [CH...]
Enables the channels (default 0..6) and the timestamp, sets the sampling
frequency, uses the device's own trigger (DLN2 ADC events from the firmware),
reads the scans from /dev/iio:deviceN and reports the achieved rate, timing
jitter and per-channel mean.
"""
import glob, os, struct, sys, time

hz = float(sys.argv[1])
secs = float(sys.argv[2])
chans = [int(c) for c in sys.argv[3:]] or list(range(7))

dev = next(d for d in glob.glob("/sys/bus/iio/devices/iio:device*")
           if open(d + "/name").read().strip() == "dln2-adc")
node = "/dev/" + os.path.basename(dev)
scale = float(open(dev + "/scale").read())


def w(path, val):
    with open(f"{dev}/{path}", "w") as f:
        f.write(str(val))


trig = next(t for t in glob.glob("/sys/bus/iio/devices/trigger*")
            if open(t + "/name").read().strip().startswith("dln2-adc"))
w("buffer0/enable", 0)
for ch in range(8):
    w(f"scan_elements/in_voltage{ch}_en", 1 if ch in chans else 0)
w("scan_elements/in_timestamp_en", 1)
tname = open(trig + "/name").read().strip()
if open(f"{dev}/trigger/current_trigger").read().strip() != tname:
    w("trigger/current_trigger", tname)   # dln2-adc sets its own trigger read-only
w("sampling_frequency", hz)
w("buffer0/length", 1024)

# scan layout: enabled u16 channels in index order, padded to 8, then s64 timestamp
n = len(chans)
data_bytes = 2 * n
pad = (8 - data_bytes % 8) % 8
scan = data_bytes + pad + 8
fmt = f"<{n}H{pad}x q"

fd = os.open(node, os.O_RDONLY | os.O_NONBLOCK)
w("buffer0/enable", 1)
t_end = time.time() + secs
raw = b""
try:
    while time.time() < t_end:
        try:
            raw += os.read(fd, scan * 256)
        except BlockingIOError:
            time.sleep(0.005)
finally:
    w("buffer0/enable", 0)
    os.close(fd)

scans = [struct.unpack(fmt, raw[i:i + scan]) for i in range(0, len(raw) - scan + 1, scan)]
if len(scans) < 2:
    print(f"FAIL: {len(scans)} scans in {secs} s")
    sys.exit(1)
ts = [s[-1] for s in scans]
dt = [(b - a) / 1e6 for a, b in zip(ts, ts[1:])]
dt.sort()
rate = (len(scans) - 1) / ((ts[-1] - ts[0]) / 1e9)
print(f"requested {hz:g} Hz, got {len(scans)} scans, {rate:.2f} Hz; "
      f"interval ms p50 {dt[len(dt) // 2]:.2f} min {dt[0]:.2f} max {dt[-1]:.2f}")
for i, ch in enumerate(chans):
    v = [s[i] for s in scans]
    m = sum(v) / len(v)
    print(f"  ch{ch}: mean raw {m:7.1f} ({min(v)}..{max(v)})  {m * scale:.3f} V")
