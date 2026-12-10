#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Scan an I2C bus and read a BMP280 (id, calibration, temperature, pressure).

usage: bmp280_check.py /dev/i2c-N
Uses I2C_RDWR so a register read is one write + one read with repeated START.
"""
import ctypes, fcntl, os, struct, sys, time

I2C_RDWR, I2C_M_RD = 0x0707, 0x0001


class Msg(ctypes.Structure):
    _fields_ = [("addr", ctypes.c_uint16), ("flags", ctypes.c_uint16),
                ("len", ctypes.c_uint16), ("buf", ctypes.c_void_p)]


class Ioctl(ctypes.Structure):
    _fields_ = [("msgs", ctypes.POINTER(Msg)), ("nmsgs", ctypes.c_uint32)]


def xfer(fd, msgs):
    arr = (Msg * len(msgs))(*msgs)
    fcntl.ioctl(fd, I2C_RDWR, Ioctl(arr, len(msgs)))


def read_reg(fd, addr, reg, n):
    w = ctypes.create_string_buffer(bytes([reg]), 1)
    r = ctypes.create_string_buffer(n)
    xfer(fd, [Msg(addr, 0, 1, ctypes.addressof(w)), Msg(addr, I2C_M_RD, n, ctypes.addressof(r))])
    return r.raw


def write_reg(fd, addr, reg, val):
    w = ctypes.create_string_buffer(bytes([reg, val]), 2)
    xfer(fd, [Msg(addr, 0, 2, ctypes.addressof(w))])


def probe(fd, addr):
    r = ctypes.create_string_buffer(1)
    try:
        xfer(fd, [Msg(addr, I2C_M_RD, 1, ctypes.addressof(r))])
        return True
    except OSError:
        return False


def main():
    fd = os.open(sys.argv[1], os.O_RDWR)
    t0 = time.perf_counter()
    found = [a for a in range(0x08, 0x78) if probe(fd, a)]
    print(f"scan 0x08..0x77: {[hex(a) for a in found]}  ({(time.perf_counter() - t0) * 1e3:.1f} ms)")
    bmp = next((a for a in (0x76, 0x77) if a in found), None)
    if bmp is None:
        print("FAIL: no device at 0x76/0x77")
        return 1
    chip = read_reg(fd, bmp, 0xD0, 1)[0]
    print(f"0x{bmp:02x} chip id 0x{chip:02x} ({'BMP280' if chip == 0x58 else 'BME280' if chip == 0x60 else 'unexpected'})")
    if chip not in (0x58, 0x60):
        return 1

    c = struct.unpack("<HhhHhhhhhhhh", read_reg(fd, bmp, 0x88, 24))
    T1, T2, T3, P1, P2, P3, P4, P5, P6, P7, P8, P9 = c
    print(f"calibration T1={T1} T2={T2} T3={T3} P1={P1} P2={P2} ... P9={P9}")

    write_reg(fd, bmp, 0xF5, 0x00)            # config: no filter, 0.5 ms standby
    write_reg(fd, bmp, 0xF4, (1 << 5) | (1 << 2) | 1)  # osrs_t x1, osrs_p x1, forced
    time.sleep(0.02)
    d = read_reg(fd, bmp, 0xF7, 6)
    adc_p = (d[0] << 12) | (d[1] << 4) | (d[2] >> 4)
    adc_t = (d[3] << 12) | (d[4] << 4) | (d[5] >> 4)

    # Bosch datasheet floating-point compensation
    v1 = (adc_t / 16384.0 - T1 / 1024.0) * T2
    v2 = ((adc_t / 131072.0 - T1 / 8192.0) ** 2) * T3
    t_fine = v1 + v2
    temp = t_fine / 5120.0
    v1 = t_fine / 2.0 - 64000.0
    v2 = v1 * v1 * P6 / 32768.0 + v1 * P5 * 2.0
    v2 = v2 / 4.0 + P4 * 65536.0
    v1 = (P3 * v1 * v1 / 524288.0 + P2 * v1) / 524288.0
    v1 = (1.0 + v1 / 32768.0) * P1
    p = 1048576.0 - adc_p
    p = (p - v2 / 4096.0) * 6250.0 / v1
    v1 = P9 * p * p / 2147483648.0
    v2 = p * P8 / 32768.0
    p = p + (v1 + v2 + P7) / 16.0
    print(f"raw T={adc_t} P={adc_p}  ->  {temp:.2f} C  {p / 100:.2f} hPa")
    ok = -40 < temp < 85 and 300 < p / 100 < 1100
    print("PASSED" if ok else "FAIL: values out of range")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
