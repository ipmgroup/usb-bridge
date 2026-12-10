#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Read gpiochip lines as inputs with pull-up and pull-down (wiring check).

usage: gpio_pull_check.py /dev/gpiochipN LINE [LINE...]
A line tied to GND reads 0/0, tied to 3V3 1/1, floating 1/0.
"""
import ctypes, fcntl, os, sys

GPIO_V2_LINE_FLAG_INPUT = 1 << 2
GPIO_V2_LINE_FLAG_BIAS_PULL_UP = 1 << 8
GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN = 1 << 9


class Attr(ctypes.Structure):
    _fields_ = [("id", ctypes.c_uint32), ("padding", ctypes.c_uint32), ("val", ctypes.c_uint64)]


class CfgAttr(ctypes.Structure):
    _fields_ = [("attr", Attr), ("mask", ctypes.c_uint64)]


class Config(ctypes.Structure):
    _fields_ = [("flags", ctypes.c_uint64), ("num_attrs", ctypes.c_uint32),
                ("padding", ctypes.c_uint32 * 5), ("attrs", CfgAttr * 10)]


class Request(ctypes.Structure):
    _fields_ = [("offsets", ctypes.c_uint32 * 64), ("consumer", ctypes.c_char * 32),
                ("config", Config), ("num_lines", ctypes.c_uint32),
                ("event_buffer_size", ctypes.c_uint32), ("padding", ctypes.c_uint32 * 5),
                ("fd", ctypes.c_int32)]


class Values(ctypes.Structure):
    _fields_ = [("bits", ctypes.c_uint64), ("mask", ctypes.c_uint64)]


def IOWR(nr, size):
    return (3 << 30) | (size << 16) | (0xB4 << 8) | nr


GET_LINE = IOWR(0x07, ctypes.sizeof(Request))
GET_VALUES = IOWR(0x0E, ctypes.sizeof(Values))


def read(chip, line, bias):
    r = Request()
    r.offsets[0] = line
    r.num_lines = 1
    r.consumer = b"pullcheck"
    r.config.flags = GPIO_V2_LINE_FLAG_INPUT | bias
    fcntl.ioctl(chip, GET_LINE, r)
    v = Values(0, 1)
    fcntl.ioctl(r.fd, GET_VALUES, v)
    os.close(r.fd)
    return v.bits & 1


chip = os.open(sys.argv[1], os.O_RDWR)
for line in map(int, sys.argv[2:]):
    up = read(chip, line, GPIO_V2_LINE_FLAG_BIAS_PULL_UP)
    down = read(chip, line, GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN)
    state = {(0, 0): "GND", (1, 1): "3V3", (1, 0): "floating"}.get((up, down), "?")
    print(f"line {line}: pull-up {up} pull-down {down} -> {state}")
