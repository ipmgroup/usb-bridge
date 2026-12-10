#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Full I2C check of the DLN2 bridge with a BME280/BMP280 on the bus.

usage: i2c_full_check.py /dev/i2c-N [ADDR]

Tests (each prints PASS/FAIL):
  scan          only the expected address answers
  id            chip id register
  combined      write reg + read N with repeated START, N = 1..32, 200x each,
                compared with a reference read
  rw            write/read back ctrl_meas/config registers, restore afterwards
  nack          read/write to an empty address -> error, bus still works
  nack-mixed    batch where the 2nd message NACKs -> error, bus still works
  long-read     reads of 64/128/255/256 bytes (register auto-increment wraps)
  long-write    write messages of 64/255/256 bytes to an empty address -> error
                (no ACK, so nothing is written), then a valid write of 1+N bytes
                to the sensor's reset-safe register range
  multi-msg     3-5 messages in one I2C_RDWR (write, read, write, read)
  oversize      257-byte read -> rejected by the adapter quirks
  stress        2000 back-to-back register reads, error count and timing
  measure       forced measurement -> temperature/pressure in range
"""
import ctypes, fcntl, os, struct, sys, time

I2C_RDWR, I2C_M_RD = 0x0707, 0x0001


class Msg(ctypes.Structure):
    _fields_ = [("addr", ctypes.c_uint16), ("flags", ctypes.c_uint16),
                ("len", ctypes.c_uint16), ("buf", ctypes.c_void_p)]


class Ioctl(ctypes.Structure):
    _fields_ = [("msgs", ctypes.POINTER(Msg)), ("nmsgs", ctypes.c_uint32)]


class Bus:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR)

    def rdwr(self, ops):
        """ops: list of (addr, 'w', bytes) or (addr, 'r', n). Returns read results."""
        bufs, msgs = [], []
        for addr, kind, arg in ops:
            if kind == "w":
                b = ctypes.create_string_buffer(bytes(arg), max(len(arg), 1))
                msgs.append(Msg(addr, 0, len(arg), ctypes.addressof(b)))
            else:
                b = ctypes.create_string_buffer(max(arg, 1))
                msgs.append(Msg(addr, I2C_M_RD, arg, ctypes.addressof(b)))
            bufs.append((kind, b, arg))
        arr = (Msg * len(msgs))(*msgs)
        fcntl.ioctl(self.fd, I2C_RDWR, Ioctl(arr, len(msgs)))
        return [b.raw[:n] for kind, b, n in bufs if kind == "r"]

    def read_reg(self, addr, reg, n):
        return self.rdwr([(addr, "w", [reg]), (addr, "r", n)])[0]

    def write_reg(self, addr, reg, val):
        self.rdwr([(addr, "w", [reg, val])])

    def probe(self, addr):
        try:
            self.rdwr([(addr, "r", 1)])
            return True
        except OSError:
            return False


results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(f"{'PASS' if ok else 'FAIL'}  {name:11s} {detail}", flush=True)


def expect_error(fn):
    try:
        fn()
        return None
    except OSError as e:
        return e.errno


def main():
    bus = Bus(sys.argv[1])
    A = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x76
    EMPTY = 0x50 if A != 0x50 else 0x51

    found = [a for a in range(0x08, 0x78) if bus.probe(a)]
    check("scan", found == [A], f"found {[hex(a) for a in found]}")

    chip = bus.read_reg(A, 0xD0, 1)[0]
    check("id", chip in (0x58, 0x60), f"0x{chip:02x}")

    # reference: the 0x80..0xFF register window in one read, then compare reads
    # of every length 1..32 starting at 0x88 (calibration, constant)
    ref = bus.read_reg(A, 0x88, 32)
    bad = 0
    t0 = time.perf_counter()
    for n in range(1, 33):
        for _ in range(200):
            if bus.read_reg(A, 0x88, n) != ref[:n]:
                bad += 1
    dt = time.perf_counter() - t0
    check("combined", bad == 0, f"32 lengths x 200, mismatches {bad}, {dt:.1f} s")

    # register write/read back (ctrl_meas 0xF4, config 0xF5), sleep mode keeps it safe
    saved = bus.read_reg(A, 0xF4, 2)
    errs = 0
    for v in (0x00, 0x24, 0x48, 0x6C, 0x90, 0xB4, 0xFC):   # mode bits 00 = sleep
        bus.write_reg(A, 0xF4, v)
        if bus.read_reg(A, 0xF4, 1)[0] != v:
            errs += 1
    for v in (0x00, 0x1C, 0xA0, 0xE0):   # t_sb/filter, spi3w_en = 0
        bus.write_reg(A, 0xF5, v)
        if bus.read_reg(A, 0xF5, 1)[0] != v:
            errs += 1
    bus.rdwr([(A, "w", [0xF4, saved[0] & 0xFC, 0xF5, saved[1]])])
    check("rw", errs == 0, f"11 values written/read back, mismatches {errs}")

    e1 = expect_error(lambda: bus.rdwr([(EMPTY, "r", 1)]))
    e2 = expect_error(lambda: bus.rdwr([(EMPTY, "w", [0x00, 0x11])]))
    e3 = expect_error(lambda: bus.rdwr([(EMPTY, "w", [])]))   # zero-length write
    after = bus.read_reg(A, 0xD0, 1)[0] == chip
    check("nack", e1 is not None and e2 is not None and after,
          f"read errno {e1}, write errno {e2}, empty write errno {e3}, bus ok after: {after}")

    e4 = expect_error(lambda: bus.rdwr([(A, "w", [0xD0]), (EMPTY, "r", 2)]))
    e5 = expect_error(lambda: bus.rdwr([(A, "w", [0xD0]), (A, "r", 1), (EMPTY, "w", [0])]))
    after = bus.read_reg(A, 0xD0, 1)[0] == chip
    check("nack-mixed", e4 is not None and e5 is not None and after,
          f"errnos {e4}/{e5}, bus ok after: {after}")

    # long reads: the BME280 auto-increments and wraps at 0xFF, so reading N bytes
    # from 0x80 must match a stitched reference of 0x80..0xFF repeated? It does not
    # wrap in a defined way, so compare repeated long reads with each other and the
    # first 32 bytes at 0x88 with the calibration reference.
    long_ok, info = True, []
    for n in (64, 128, 255, 256):
        try:
            a = bus.read_reg(A, 0x88, n)
            b = bus.read_reg(A, 0x88, n)
            same_cal = a[:24] == ref[:24]
            ok = len(a) == n and a[:24] == b[:24] and same_cal
            info.append(f"{n}:{'ok' if ok else 'bad'}")
            long_ok &= ok
        except OSError as e:
            info.append(f"{n}:errno {e.errno}")
            long_ok = False
    check("long-read", long_ok, " ".join(info))

    lw_ok, info = True, []
    for n in (64, 255, 256):
        e = expect_error(lambda: bus.rdwr([(EMPTY, "w", [0] * n)]))
        info.append(f"{n}->empty errno {e}")
        lw_ok &= e is not None
    # valid long-ish write: config + ctrl_meas pairs repeated (burst write format
    # reg,val,reg,val is what BME280 expects); 64 pairs = 128 bytes
    pairs = []
    for _ in range(64):
        pairs += [0xF5, 0x00, 0xF4, 0x00]
    try:
        bus.rdwr([(A, "w", pairs[:254])])
        got = bus.read_reg(A, 0xF4, 2)
        info.append(f"254 B burst -> F4/F5 {got.hex()}")
        lw_ok &= got == b"\x00\x00"
    except OSError as e:
        info.append(f"254 B burst errno {e.errno}")
        lw_ok = False
    bus.rdwr([(A, "w", [0xF4, saved[0] & 0xFC, 0xF5, saved[1]])])
    check("long-write", lw_ok, ", ".join(info))

    try:
        r = bus.rdwr([(A, "w", [0xD0]), (A, "r", 1), (A, "w", [0x88]), (A, "r", 6),
                      (A, "w", [0xF4]), (A, "r", 2)])
        ok = r[0][0] == chip and r[1] == ref[:6] and len(r[2]) == 2
        check("multi-msg", ok, f"6 msgs: id {r[0].hex()} cal {r[1].hex()} ctrl {r[2].hex()}")
    except OSError as e:
        check("multi-msg", False, f"errno {e.errno}")

    e = expect_error(lambda: bus.rdwr([(A, "w", [0x88]), (A, "r", 257)]))
    after = bus.read_reg(A, 0xD0, 1)[0] == chip
    check("oversize", e is not None and after, f"257 B read errno {e}, bus ok after: {after}")

    n, fails, ts = 2000, 0, []
    for _ in range(n):
        t = time.perf_counter()
        try:
            if bus.read_reg(A, 0x88, 6) != ref[:6]:
                fails += 1
        except OSError:
            fails += 1
        ts.append((time.perf_counter() - t) * 1e6)
    ts.sort()
    check("stress", fails == 0,
          f"{n} reads, fails {fails}, avg {sum(ts) / n:.0f} us p99 {ts[n * 99 // 100]:.0f} max {ts[-1]:.0f}")

    T1, T2, T3, P1, P2, P3, P4, P5, P6, P7, P8, P9 = struct.unpack("<HhhHhhhhhhhh", ref[:24])
    bus.write_reg(A, 0xF5, 0x00)
    bus.write_reg(A, 0xF4, (1 << 5) | (1 << 2) | 1)
    time.sleep(0.02)
    d = bus.read_reg(A, 0xF7, 6)
    adc_p = (d[0] << 12) | (d[1] << 4) | (d[2] >> 4)
    adc_t = (d[3] << 12) | (d[4] << 4) | (d[5] >> 4)
    v1 = (adc_t / 16384.0 - T1 / 1024.0) * T2
    v2 = ((adc_t / 131072.0 - T1 / 8192.0) ** 2) * T3
    t_fine = v1 + v2
    temp = t_fine / 5120.0
    v1 = t_fine / 2.0 - 64000.0
    v2 = v1 * v1 * P6 / 32768.0 + v1 * P5 * 2.0
    v2 = v2 / 4.0 + P4 * 65536.0
    v1 = (P3 * v1 * v1 / 524288.0 + P2 * v1) / 524288.0
    v1 = (1.0 + v1 / 32768.0) * P1
    p = (1048576.0 - adc_p - v2 / 4096.0) * 6250.0 / v1
    p += (P9 * p * p / 2147483648.0 + p * P8 / 32768.0 + P7) / 16.0
    check("measure", -40 < temp < 85 and 300 < p / 100 < 1100, f"{temp:.2f} C {p / 100:.2f} hPa")
    bus.rdwr([(A, "w", [0xF4, saved[0] & 0xFC, 0xF5, saved[1]])])

    nfail = sum(1 for _, ok in results if not ok)
    print(f"\n{len(results) - nfail}/{len(results)} passed")
    return 1 if nfail else 0


if __name__ == "__main__":
    sys.exit(main())
