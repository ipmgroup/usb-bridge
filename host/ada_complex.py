#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Complex test of the ADA Pilot carrier on the usb-bridge, all buses at once.

  IMU  ICM-42670-P  SPI CS0, data ready on INT1 -> gpio line 2 (edge events)
  baro DPS310       I2C 0x77, continuous P+T
  mag  BMM150       I2C 0x10, normal mode 10 Hz, Bosch trim compensation
  GPS  SAM-M8Q      uart0 NMEA, read by host/gps_map.py (its /state is polled)

usage: ada_complex.py [SECONDS] [--imu-hz 100|200|400] [--spi-hz 8000000]
Reports rates, errors and latencies per device plus plausibility of the values.
"""
import ctypes, fcntl, glob, json, math, os, select, struct, sys, threading, time, urllib.request

SER = os.path.basename(glob.glob("/dev/dln2/spidev-*")[0]).split("-", 1)[1]
SPI = f"/dev/dln2/spidev-{SER}"
I2C = f"/dev/dln2/i2c-{SER}"
CHIP = f"/dev/dln2/gpiochip-{SER}"
INT1_LINE = 2

args = [a for a in sys.argv[1:] if not a.startswith("--")]
DUR = float(args[0]) if args else 60
opt = {a.split("=")[0]: a.split("=")[1] for a in sys.argv[1:] if a.startswith("--") and "=" in a}
IMU_HZ = int(opt.get("--imu-hz", 100))
SPI_HZ = int(opt.get("--spi-hz", 8000000))
stop = threading.Event()


def pct(v, p):
    if not v:
        return float("nan")
    v = sorted(v)
    return v[min(len(v) - 1, int(p / 100 * len(v)))]


# ---------------------------------------------------------------- SPI / IMU
class Spi:
    def __init__(self, path, hz):
        self.fd = os.open(path, os.O_RDWR)
        fcntl.ioctl(self.fd, 0x40016B01, struct.pack("B", 0))  # mode 0
        self.hz = hz

    def xfer(self, tx):
        tx = bytes(tx)
        rx = ctypes.create_string_buffer(len(tx))
        txb = ctypes.create_string_buffer(tx, len(tx))
        fcntl.ioctl(self.fd, 0x40206B00, struct.pack("QQIIHBBBBBB", ctypes.addressof(txb),
                                                    ctypes.addressof(rx), len(tx), self.hz, 0, 8, 0, 0, 0, 0, 0))
        return rx.raw


def gpio_edge_request(chip, line):
    """GPIO chardev v2: request one line as input with rising-edge events; returns the line fd."""
    req = bytearray(592)
    struct.pack_into("I", req, 0, line)
    req[256:256 + 16] = b"ada_complex".ljust(16, b"\0")
    struct.pack_into("Q", req, 288, (1 << 2) | (1 << 4))  # INPUT | EDGE_RISING
    struct.pack_into("II", req, 560, 1, 64)               # num_lines, event_buffer_size
    fd = os.open(chip, os.O_RDWR)
    ioc = (3 << 30) | (592 << 16) | (0xB4 << 8) | 0x07
    fcntl.ioctl(fd, ioc, req)
    os.close(fd)
    return struct.unpack_from("i", req, 588)[0]


IMU_ODR = {100: 0x09, 200: 0x08, 400: 0x07}
imu = {"samples": 0, "events": 0, "lost_events": 0, "timeouts": 0, "lat_us": [], "evt_to_data_us": [],
       "acc": [], "gyr": [], "temp": [], "whoami_bad": 0}


def imu_thread():
    s = Spi(SPI, SPI_HZ)
    rd = lambda a: s.xfer([0x80 | a, 0])[1]
    wr = lambda a, v: s.xfer([a, v])
    if rd(0x75) != 0x67:
        wr(0x01, 0x04)
        wr(0x02, 0x10)
        time.sleep(0.01)
    wr(0x02, 0x10)                     # soft reset
    time.sleep(0.01)
    assert rd(0x75) == 0x67, "ICM-42670-P WHO_AM_I"
    wr(0x06, 0x03)                     # INT1 push-pull, active high, pulsed
    wr(0x2B, 0x08)                     # INT_SOURCE0: DRDY -> INT1
    wr(0x21, 0x20 | IMU_ODR[IMU_HZ])   # accel +-8 g
    wr(0x20, 0x00 | IMU_ODR[IMU_HZ])   # gyro +-2000 dps
    wr(0x1F, 0x0F)                     # accel + gyro low-noise
    time.sleep(0.05)
    lfd = gpio_edge_request(CHIP, INT1_LINE)
    last_seq = None
    try:
        while not stop.is_set():
            r, _, _ = select.select([lfd], [], [], 0.1)
            if not r:
                imu["timeouts"] += 1
                continue
            buf = os.read(lfd, 48 * 16)
            n = len(buf) // 48
            ts_evt, _, _, seq, line_seq = struct.unpack_from("QIIII", buf, 48 * (n - 1))
            imu["events"] += n
            if last_seq is not None and line_seq - last_seq > n:
                imu["lost_events"] += line_seq - last_seq - n
            last_seq = line_seq
            t0 = time.perf_counter_ns()
            d = s.xfer([0x80 | 0x09] + [0] * 14)[1:]       # TEMP_DATA1 .. GYRO_DATA_Z0
            t1 = time.perf_counter_ns()
            imu["lat_us"].append((t1 - t0) / 1000)
            imu["evt_to_data_us"].append((time.clock_gettime_ns(time.CLOCK_MONOTONIC) - ts_evt) / 1000)
            t, ax, ay, az, gx, gy, gz = struct.unpack(">7h", d)
            imu["samples"] += 1
            imu["acc"].append(math.sqrt(ax * ax + ay * ay + az * az) / 4096)
            imu["gyr"].append(max(abs(gx), abs(gy), abs(gz)) / 16.4)
            imu["temp"].append(t / 128 + 25)
            if imu["samples"] % 500 == 0 and rd(0x75) != 0x67:
                imu["whoami_bad"] += 1
    finally:
        wr(0x1F, 0x00)
        wr(0x2B, 0x00)
        os.close(lfd)


# ---------------------------------------------------------------- I2C
class I2c:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR)

    def rdwr(self, addr, wbuf, rlen):
        msgs, keep = [], []
        w = ctypes.create_string_buffer(bytes(wbuf), len(wbuf))
        keep.append(w)
        msgs.append(struct.pack("HHHxxQ", addr, 0, len(wbuf), ctypes.addressof(w)))
        r = None
        if rlen:
            r = ctypes.create_string_buffer(rlen)
            keep.append(r)
            msgs.append(struct.pack("HHHxxQ", addr, 1, rlen, ctypes.addressof(r)))
        arr = ctypes.create_string_buffer(b"".join(msgs))
        fcntl.ioctl(self.fd, 0x0707, struct.pack("QI", ctypes.addressof(arr), len(msgs)))
        return r.raw if r else b""

    def read(self, addr, reg, n):
        return self.rdwr(addr, [reg], n)

    def write(self, addr, reg, val):
        self.rdwr(addr, [reg, val], 0)


def s_bits(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


baro = {"samples": 0, "errors": 0, "lat_us": [], "p": [], "t": []}
mag = {"samples": 0, "errors": 0, "lat_us": [], "b": [], "xyz": [], "overflow": 0}


def dps310_setup(i2c):
    A = 0x77
    assert i2c.read(A, 0x0D, 1)[0] == 0x10, "DPS310 id"
    i2c.write(A, 0x0C, 0x09)                          # soft reset
    time.sleep(0.05)
    t_end = time.time() + 1
    while (i2c.read(A, 0x08, 1)[0] & 0xC0) != 0xC0:  # COEF_RDY | SENSOR_RDY
        if time.time() > t_end:
            raise RuntimeError("DPS310 not ready")
        time.sleep(0.01)
    for reg, val in ((0x0E, 0xA5), (0x0F, 0x96), (0x62, 0x02), (0x0E, 0x00), (0x0F, 0x00)):
        i2c.write(A, reg, val)                        # Infineon temperature fix sequence
    c = i2c.read(A, 0x10, 18)
    co = {
        "c0": s_bits((c[0] << 4) | (c[1] >> 4), 12), "c1": s_bits(((c[1] & 0x0F) << 8) | c[2], 12),
        "c00": s_bits((c[3] << 12) | (c[4] << 4) | (c[5] >> 4), 20),
        "c10": s_bits(((c[5] & 0x0F) << 16) | (c[6] << 8) | c[7], 20),
        "c01": s_bits((c[8] << 8) | c[9], 16), "c11": s_bits((c[10] << 8) | c[11], 16),
        "c20": s_bits((c[12] << 8) | c[13], 16), "c21": s_bits((c[14] << 8) | c[15], 16),
        "c30": s_bits((c[16] << 8) | c[17], 16),
    }
    src = i2c.read(A, 0x28, 1)[0] & 0x80
    i2c.write(A, 0x06, 0x24)          # PRS_CFG: 4 meas/s, 16x oversampling (kP 253952)
    i2c.write(A, 0x07, src | 0x20)    # TMP_CFG: same sensor as coefficients, 4/s, 1x (kT 524288)
    i2c.write(A, 0x09, 0x04)          # CFG_REG: P_SHIFT
    i2c.write(A, 0x08, 0x07)          # continuous P + T
    return co


def dps310_read(i2c, co):
    d = i2c.read(0x77, 0x00, 6)
    praw = s_bits((d[0] << 16) | (d[1] << 8) | d[2], 24) / 253952
    traw = s_bits((d[3] << 16) | (d[4] << 8) | d[5], 24) / 524288
    t = co["c0"] * 0.5 + co["c1"] * traw
    p = (co["c00"] + praw * (co["c10"] + praw * (co["c20"] + praw * co["c30"]))
         + traw * co["c01"] + traw * praw * (co["c11"] + praw * co["c21"]))
    return p / 100, t


def bmm150_setup(i2c):
    A = 0x10
    i2c.write(A, 0x4B, 0x01)
    time.sleep(0.005)
    assert i2c.read(A, 0x40, 1)[0] == 0x32, "BMM150 id"
    i2c.write(A, 0x4C, 0x00)          # normal mode, 10 Hz
    t = i2c.read(A, 0x5D, 0x72 - 0x5D)
    g = lambda r: t[r - 0x5D]
    s8 = lambda r: s_bits(g(r), 8)
    s16 = lambda r: s_bits(g(r) | (g(r + 1) << 8), 16)
    u16 = lambda r: g(r) | (g(r + 1) << 8)
    return {"x1": s8(0x5D), "y1": s8(0x5E), "z4": s16(0x62), "x2": s8(0x64), "y2": s8(0x65),
            "z2": s16(0x68), "z1": u16(0x6A), "xyz1": u16(0x6C) & 0x7FFF, "z3": s16(0x6E),
            "xy2": s8(0x70), "xy1": g(0x71)}


def bmm150_read(i2c, tr):
    d = i2c.read(0x10, 0x42, 8)
    x = s_bits((d[1] << 8 | d[0]), 16) >> 3
    y = s_bits((d[3] << 8 | d[2]), 16) >> 3
    z = s_bits((d[5] << 8 | d[4]), 16) >> 1
    rh = (d[7] << 8 | d[6]) >> 2
    if x == -4096 or y == -4096 or z == -16384 or rh == 0:
        return None

    def xy(v, k1, k2):
        r = tr["xyz1"] * 16384 / rh - 16384
        p2 = tr["xy2"] * (r * r / 268435456) + r * tr["xy1"] / 16384
        p4 = v * ((p2 + 256) * (k2 + 160))
        return (p4 / 8192 + k1 * 8) / 16

    bx, by = xy(x, tr["x1"], tr["x2"]), xy(y, tr["y1"], tr["y2"])
    z5 = (z - tr["z4"]) * 131072 - tr["z3"] * (rh - tr["xyz1"])
    bz = z5 / ((tr["z2"] + tr["z1"] * rh / 32768) * 4) / 16
    return bx, by, bz


def i2c_thread():
    i2c = I2c(I2C)
    co = dps310_setup(i2c)
    tr = bmm150_setup(i2c)
    nb = nm = time.time() + 1.0       # first DPS310 results need ~0.5 s
    while not stop.is_set():
        now = time.time()
        if now >= nb:
            nb += 0.25
            t0 = time.perf_counter_ns()
            try:
                p, t = dps310_read(i2c, co)
                baro["lat_us"].append((time.perf_counter_ns() - t0) / 1000)
                baro["samples"] += 1
                baro["p"].append(p)
                baro["t"].append(t)
            except OSError:
                baro["errors"] += 1
        if now >= nm:
            nm += 0.1
            t0 = time.perf_counter_ns()
            try:
                b = bmm150_read(i2c, tr)
                mag["lat_us"].append((time.perf_counter_ns() - t0) / 1000)
                if b is None:
                    mag["overflow"] += 1
                else:
                    mag["samples"] += 1
                    mag["xyz"].append(b)
                    mag["b"].append(math.sqrt(sum(c * c for c in b)))
            except OSError:
                mag["errors"] += 1
        time.sleep(max(0, min(nb, nm) - time.time()))
    i2c.write(0x77, 0x08, 0x00)
    i2c.write(0x10, 0x4B, 0x00)


# ---------------------------------------------------------------- GPS (via gps_map.py)
def gps_state():
    try:
        with urllib.request.urlopen("http://127.0.0.1:8765/state", timeout=2) as r:
            return json.load(r)
    except OSError:
        return None


def main():
    t_start = time.strftime("%Y-%m-%d %H:%M:%S")
    g0 = gps_state()
    th = [threading.Thread(target=imu_thread), threading.Thread(target=i2c_thread)]
    for t in th:
        t.start()
    t0 = time.time()
    while time.time() - t0 < DUR and all(t.is_alive() for t in th):
        time.sleep(1)
        el = time.time() - t0
        if int(el) % 10 == 0:
            print(f"  {el:5.0f} s  imu {imu['samples']}  baro {baro['samples']}  mag {mag['samples']}", flush=True)
    el = time.time() - t0
    stop.set()
    for t in th:
        t.join()
    g1 = gps_state()

    mean = lambda v: sum(v) / len(v) if v else float("nan")
    sd = lambda v: math.sqrt(mean([(x - mean(v)) ** 2 for x in v])) if len(v) > 1 else float("nan")
    rows = []
    rows.append(("IMU ICM-42670-P (SPI %g MHz, INT1 events)" % (SPI_HZ / 1e6),
                 f"{imu['samples']} samples = {imu['samples'] / el:.1f}/s (ODR {IMU_HZ})",
                 f"lost events {imu['lost_events']}, 100 ms gaps {imu['timeouts']}, WHO_AM_I rechecks bad {imu['whoami_bad']}",
                 f"read 16 B p50 {pct(imu['lat_us'], 50):.0f} / p99 {pct(imu['lat_us'], 99):.0f} us; "
                 f"INT edge -> data p50 {pct(imu['evt_to_data_us'], 50):.0f} / p99 {pct(imu['evt_to_data_us'], 99):.0f} us",
                 f"|a| {mean(imu['acc']):.3f} g (sd {sd(imu['acc']):.3f}), max gyro {mean(imu['gyr']):.2f} dps, T {mean(imu['temp']):.1f} C"))
    rows.append(("Baro DPS310 (I2C 0x77)", f"{baro['samples']} = {baro['samples'] / el:.2f}/s (4)",
                 f"errors {baro['errors']}",
                 f"read 6 B p50 {pct(baro['lat_us'], 50):.0f} / p99 {pct(baro['lat_us'], 99):.0f} us",
                 f"p {mean(baro['p']):.2f} hPa (sd {sd(baro['p']):.3f}), T {mean(baro['t']):.2f} C"))
    rows.append(("Mag BMM150 (I2C 0x10)", f"{mag['samples']} = {mag['samples'] / el:.2f}/s (10)",
                 f"errors {mag['errors']}, overflow {mag['overflow']}",
                 f"read 8 B p50 {pct(mag['lat_us'], 50):.0f} / p99 {pct(mag['lat_us'], 99):.0f} us",
                 f"|B| {mean(mag['b']):.1f} uT (sd {sd(mag['b']):.2f}), xyz "
                 + " ".join(f"{mean([v[i] for v in mag['xyz']]):.1f}" for i in range(3))))
    if g0 and g1:
        n = g1["sentences"] - g0["sentences"]
        heard = [x["snr"] for x in g1["sats"].values() if x["snr"]]
        rows.append(("GPS SAM-M8Q (uart0 9600)", f"{n} NMEA = {n / el:.1f}/s",
                     f"bad checksum {g1['bad_checksum'] - g0['bad_checksum']}",
                     "—", f"fix {g1['fix_q']} mode {g1['mode']}, used {g1['sats_used']}, heard {len(heard)}, "
                     f"max SNR {max(heard) if heard else '—'} dB-Hz"))
    else:
        rows.append(("GPS SAM-M8Q", "gps_map.py not running", "", "", ""))
    print(f"\nrun {t_start}, {el:.1f} s, all devices at once")
    for r in rows:
        print(f"\n{r[0]}\n  rate: {r[1]}\n  errors: {r[2]}\n  latency: {r[3]}\n  values: {r[4]}")
    print(f"\nKERNEL_SINCE={t_start}")


if __name__ == "__main__":
    main()
