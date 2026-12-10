#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""DAC1 channel 1 (PA4, CN7 pin 9) of the USB IO bridge over libusb.

Uses vendor control requests on EP0 (see fw/src/vendor_ctrl.h), so the kernel
dln2 driver keeps working on interface 0. No pip package needed: libusb-1.0 is
called through ctypes. With pyusb installed the same requests are
dev.ctrl_transfer(0x40, 0x13, code, 0) etc.

usage:
  dac.py info
  dac.py on [--unbuffered]
  dac.py off
  dac.py set VOLTS            e.g. dac.py set 1.65
  dac.py code N               raw 0..4095
  dac.py ramp [STEPS] [MS]    0 V -> VDDA and back
"""
import ctypes, ctypes.util, struct, sys, time

VID, PID = 0x1D50, 0x6171
REQ_INFO, REQ_ENABLE, REQ_DISABLE, REQ_SET, REQ_GET = 0x10, 0x11, 0x12, 0x13, 0x14
OUT, IN = 0x40, 0xC0            # vendor request to the device
TIMEOUT_MS = 1000

lib = ctypes.CDLL(ctypes.util.find_library("usb-1.0") or "libusb-1.0.so.0")
lib.libusb_open_device_with_vid_pid.restype = ctypes.c_void_p
lib.libusb_open_device_with_vid_pid.argtypes = [ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint16]
lib.libusb_control_transfer.argtypes = [ctypes.c_void_p, ctypes.c_uint8, ctypes.c_uint8, ctypes.c_uint16,
                                        ctypes.c_uint16, ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint]
lib.libusb_close.argtypes = [ctypes.c_void_p]
lib.libusb_error_name.restype = ctypes.c_char_p


class Dac:
    def __init__(self):
        if lib.libusb_init(None) != 0:
            raise OSError("libusb_init failed")
        self.h = lib.libusb_open_device_with_vid_pid(None, VID, PID)
        if not self.h:
            raise OSError(f"{VID:04x}:{PID:04x} not found or no permission (plugdev?)")

    def _ctrl(self, rtype, req, value=0, index=0, length=0):
        buf = ctypes.create_string_buffer(max(length, 1))
        n = lib.libusb_control_transfer(self.h, rtype, req, value, index, buf, length, TIMEOUT_MS)
        if n < 0:
            raise OSError(f"request 0x{req:02x}: {lib.libusb_error_name(n).decode()}")
        return buf.raw[:n]

    def info(self):
        ver, ch, bits, flags, mv, code, trim, pin = struct.unpack("<BBBBHHBB2x", self._ctrl(IN, REQ_INFO, length=12))
        return dict(version=ver, channels=ch, bits=bits, enabled=bool(flags & 1),
                    buffered=bool(flags & 2), vdda_mv=mv, code=code, trim=trim, pin=f"PA{pin}")

    def enable(self, buffered=True):
        self._ctrl(OUT, REQ_ENABLE, 1 if buffered else 0)

    def disable(self):
        self._ctrl(OUT, REQ_DISABLE)

    def set_code(self, code):
        self._ctrl(OUT, REQ_SET, int(code))

    def get_code(self):
        return struct.unpack("<H", self._ctrl(IN, REQ_GET, length=2))[0]

    def set_volts(self, volts, vdda_mv=None):
        vdda = (vdda_mv or self.info()["vdda_mv"]) / 1000
        code = max(0, min(4095, round(volts / vdda * 4095)))
        self.set_code(code)
        return code, code * vdda / 4095

    def close(self):
        lib.libusb_close(self.h)


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    d = Dac()
    cmd = argv[0]
    if cmd == "info":
        print(d.info())
    elif cmd == "on":
        d.enable("--unbuffered" not in argv)
        print(d.info())
    elif cmd == "off":
        d.disable()
    elif cmd == "code":
        d.set_code(int(argv[1], 0))
        print(f"code {d.get_code()}")
    elif cmd == "set":
        code, v = d.set_volts(float(argv[1]))
        print(f"code {code} -> {v:.3f} V (readback {d.get_code()})")
    elif cmd == "ramp":
        steps = int(argv[1]) if len(argv) > 1 else 64
        ms = float(argv[2]) if len(argv) > 2 else 5
        t0 = time.perf_counter()
        for i in list(range(steps + 1)) + list(range(steps, -1, -1)):
            d.set_code(i * 4095 // steps)
            time.sleep(ms / 1000)
        n = 2 * (steps + 1)
        print(f"{n} updates in {time.perf_counter() - t0:.2f} s")
    else:
        print(__doc__)
        return 2
    d.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
