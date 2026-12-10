#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""AHRS check with 3D view: ICM-42670-P (+ BMM150) through the usb-bridge.

usage: ahrs_view.py [--http 8766] [--odr 200] [--beta 0.05] [--spi-hz 8000000]
Open http://localhost:8766 in a browser.

- IMU data on INT1 events (gpio line 2), Madgwick filter in the board frame of
  the ICM-42670-P (x, y, z right-handed, z up when the board lies flat).
- Gyro bias is measured for 2 s at start (and on "Reset"): keep the board
  still. If any axis moves more than 2 dps from its mean the measurement is
  repeated, so a bias taken while the board was moving cannot make the view spin.
- 6-axis by default (roll/pitch from gravity, yaw from the gyro, drifts slowly).
  The BMM150 heading is shown separately; after a hard-iron calibration (button
  "Mag calibrate", turn the board in all directions for 20 s) it can be fused
  ("Use mag"). The BMM150 axes are mapped to the IMU frame with --mag-map
  (default "x,y,z", e.g. "y,-x,z"); check it with the mag vector in the view.
"""
import argparse, glob, json, math, os, select, struct, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import ada_complex as ac  # SPI/I2C/GPIO helpers and BMM150 driver

ap = argparse.ArgumentParser()
ap.add_argument("--http", type=int, default=8766)
ap.add_argument("--odr", type=int, default=200, choices=(100, 200, 400))
ap.add_argument("--beta", type=float, default=0.05)
ap.add_argument("--spi-hz", type=int, default=8000000)
ap.add_argument("--mag-map", default="x,y,z")
args = ap.parse_args()

ACC_LSB, GYR_LSB = 4096.0, 16.4                # +-8 g, +-2000 dps
STILL_DPS = 2.0                                # max gyro deviation while measuring the bias
lock = threading.Lock()
st = {"q": [1, 0, 0, 0], "euler": [0, 0, 0], "acc": [0, 0, 0], "gyr": [0, 0, 0], "mag": [0, 0, 0],
      "mag_heading": None, "rate": 0, "lat_us": 0, "evt_us": 0, "samples": 0, "lost": 0,
      "bias_dps": [0, 0, 0], "phase": "starting", "use_mag": False, "mag_cal": None,
      "mag_cal_left": 0, "temp": 0, "beta": args.beta, "mag_map": args.mag_map}
ctl = {"reset": False, "mag_cal_start": False}


# ------------------------------------------------------------------ Madgwick
def madgwick(q, g, a, m, beta, dt):
    q0, q1, q2, q3 = q
    gx, gy, gz = g
    qd0 = 0.5 * (-q1 * gx - q2 * gy - q3 * gz)
    qd1 = 0.5 * (q0 * gx + q2 * gz - q3 * gy)
    qd2 = 0.5 * (q0 * gy - q1 * gz + q3 * gx)
    qd3 = 0.5 * (q0 * gz + q1 * gy - q2 * gx)
    an = math.sqrt(a[0] ** 2 + a[1] ** 2 + a[2] ** 2)
    if an > 0:
        ax, ay, az = (v / an for v in a)
        if m is None:
            f1 = 2 * (q1 * q3 - q0 * q2) - ax
            f2 = 2 * (q0 * q1 + q2 * q3) - ay
            f3 = 2 * (0.5 - q1 * q1 - q2 * q2) - az
            s0 = -2 * q2 * f1 + 2 * q1 * f2
            s1 = 2 * q3 * f1 + 2 * q0 * f2 - 4 * q1 * f3
            s2 = -2 * q0 * f1 + 2 * q3 * f2 - 4 * q2 * f3
            s3 = 2 * q1 * f1 + 2 * q2 * f2
        else:
            mn = math.sqrt(sum(v * v for v in m))
            mx, my, mz = (v / mn for v in m)
            # reference direction of the earth field
            hx = 2 * mx * (0.5 - q2 * q2 - q3 * q3) + 2 * my * (q1 * q2 - q0 * q3) + 2 * mz * (q1 * q3 + q0 * q2)
            hy = 2 * mx * (q1 * q2 + q0 * q3) + 2 * my * (0.5 - q1 * q1 - q3 * q3) + 2 * mz * (q2 * q3 - q0 * q1)
            bx = math.sqrt(hx * hx + hy * hy)
            bz = 2 * mx * (q1 * q3 - q0 * q2) + 2 * my * (q2 * q3 + q0 * q1) + 2 * mz * (0.5 - q1 * q1 - q2 * q2)
            f1 = 2 * (q1 * q3 - q0 * q2) - ax
            f2 = 2 * (q0 * q1 + q2 * q3) - ay
            f3 = 2 * (0.5 - q1 * q1 - q2 * q2) - az
            f4 = 2 * bx * (0.5 - q2 * q2 - q3 * q3) + 2 * bz * (q1 * q3 - q0 * q2) - mx
            f5 = 2 * bx * (q1 * q2 - q0 * q3) + 2 * bz * (q0 * q1 + q2 * q3) - my
            f6 = 2 * bx * (q0 * q2 + q1 * q3) + 2 * bz * (0.5 - q1 * q1 - q2 * q2) - mz
            s0 = -2 * q2 * f1 + 2 * q1 * f2 - 2 * bz * q2 * f4 + (-2 * bx * q3 + 2 * bz * q1) * f5 + 2 * bx * q2 * f6
            s1 = 2 * q3 * f1 + 2 * q0 * f2 - 4 * q1 * f3 + 2 * bz * q3 * f4 + (2 * bx * q2 + 2 * bz * q0) * f5 \
                + (2 * bx * q3 - 4 * bz * q1) * f6
            s2 = -2 * q0 * f1 + 2 * q3 * f2 - 4 * q2 * f3 + (-4 * bx * q2 - 2 * bz * q0) * f4 \
                + (2 * bx * q1 + 2 * bz * q3) * f5 + (2 * bx * q0 - 4 * bz * q2) * f6
            s3 = 2 * q1 * f1 + 2 * q2 * f2 + (-4 * bx * q3 + 2 * bz * q1) * f4 + (-2 * bx * q0 + 2 * bz * q2) * f5 \
                + 2 * bx * q1 * f6
        sn = math.sqrt(s0 * s0 + s1 * s1 + s2 * s2 + s3 * s3)
        if sn > 0:
            qd0 -= beta * s0 / sn
            qd1 -= beta * s1 / sn
            qd2 -= beta * s2 / sn
            qd3 -= beta * s3 / sn
    q0 += qd0 * dt
    q1 += qd1 * dt
    q2 += qd2 * dt
    q3 += qd3 * dt
    n = math.sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3)
    return [q0 / n, q1 / n, q2 / n, q3 / n]


def euler(q):
    w, x, y, z = q
    roll = math.degrees(math.atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)))
    pitch = math.degrees(math.asin(max(-1, min(1, 2 * (w * y - z * x)))))
    yaw = math.degrees(math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)))
    return [roll, pitch, yaw]


def map_axes(v, spec):
    out = []
    for t in spec.split(","):
        t = t.strip()
        s = -1 if t.startswith("-") else 1
        out.append(s * v["xyz".index(t[-1])])
    return out


# ------------------------------------------------------------------ mag thread (I2C)
mag_raw = [None]


def mag_thread():
    i2c = ac.I2c(ac.I2C)
    tr = ac.bmm150_setup(i2c)
    while True:
        try:
            b = ac.bmm150_read(i2c, tr)
            if b:
                mag_raw[0] = map_axes(b, args.mag_map)
        except OSError:
            pass
        time.sleep(0.1)


# ------------------------------------------------------------------ IMU thread (SPI + GPIO)
def imu_thread():
    s = ac.Spi(ac.SPI, args.spi_hz)
    rd = lambda a: s.xfer([0x80 | a, 0])[1]
    wr = lambda a, v: s.xfer([a, v])
    if rd(0x75) != 0x67:
        wr(0x01, 0x04)
    wr(0x02, 0x10)
    time.sleep(0.01)
    assert rd(0x75) == 0x67, "ICM-42670-P not found"
    odr = ac.IMU_ODR[args.odr]
    wr(0x06, 0x03)
    wr(0x2B, 0x08)
    wr(0x21, 0x20 | odr)
    wr(0x20, 0x00 | odr)
    wr(0x23, 0x01)          # gyro LPF 180 Hz
    wr(0x24, 0x01)          # accel LPF 180 Hz
    wr(0x1F, 0x0F)
    time.sleep(0.1)
    lfd = ac.gpio_edge_request(ac.CHIP, ac.INT1_LINE)

    q = [1.0, 0, 0, 0]
    bias = [0.0, 0.0, 0.0]
    cal, t_cal_end, cal_try = [], time.time() + 2, 1
    last_ts = None
    n_rate, t_rate = 0, time.time()
    mag_min, mag_max, mag_cal_end = None, None, 0
    with lock:
        st["phase"] = "gyro bias: keep still"
    while True:
        r, _, _ = select.select([lfd], [], [], 0.2)
        if not r:
            continue
        buf = os.read(lfd, 48 * 16)
        nev = len(buf) // 48
        ts = struct.unpack_from("Q", buf, 48 * (nev - 1))[0]
        t0 = time.perf_counter_ns()
        d = s.xfer([0x80 | 0x09] + [0] * 14)[1:]
        t1 = time.perf_counter_ns()
        t, ax, ay, az, gx, gy, gz = struct.unpack(">7h", d)
        a = [ax / ACC_LSB, ay / ACC_LSB, az / ACC_LSB]
        g = [gx / GYR_LSB, gy / GYR_LSB, gz / GYR_LSB]
        dt = (ts - last_ts) / 1e9 if last_ts else 1 / args.odr
        last_ts = ts
        dt = min(max(dt, 0.2 / args.odr), 0.1)

        if ctl["reset"]:
            ctl["reset"] = False
            q, cal, t_cal_end, cal_try = [1.0, 0, 0, 0], [], time.time() + 2, 1
            with lock:
                st["phase"] = "gyro bias: keep still"
        if ctl["mag_cal_start"]:
            ctl["mag_cal_start"] = False
            mag_min, mag_max, mag_cal_end = [1e9] * 3, [-1e9] * 3, time.time() + 20

        if time.time() < t_cal_end:
            cal.append(g)
            continue
        if cal:
            # accept the bias only if the board was still: every axis within
            # +-STILL_DPS of its mean; otherwise measure again
            mean = [sum(v[i] for v in cal) / len(cal) for i in range(3)]
            spread = max(abs(v[i] - mean[i]) for v in cal for i in range(3))
            cal = []
            if spread > STILL_DPS:
                cal_try += 1
                t_cal_end = time.time() + 2
                with lock:
                    st["phase"] = f"board moved ({spread:.1f} dps), keep still: try {cal_try}"
                continue
            bias = mean
            with lock:
                st["bias_dps"] = bias
                st["phase"] = "running"
            # start from the attitude given by gravity
            roll = math.atan2(a[1], a[2])
            pitch = math.atan2(-a[0], math.hypot(a[1], a[2]))
            cr, sr, cp, sp = math.cos(roll / 2), math.sin(roll / 2), math.cos(pitch / 2), math.sin(pitch / 2)
            q = [cr * cp, sr * cp, cr * sp, -sr * sp]

        m = mag_raw[0]
        if m and mag_cal_end:
            if time.time() < mag_cal_end:
                mag_min = [min(x, y) for x, y in zip(mag_min, m)]
                mag_max = [max(x, y) for x, y in zip(mag_max, m)]
            else:
                mag_cal_end = 0
                with lock:
                    st["mag_cal"] = [(x + y) / 2 for x, y in zip(mag_min, mag_max)]
        with lock:
            off = st["mag_cal"] or [0, 0, 0]
            use_mag = st["use_mag"] and st["mag_cal"] is not None
            beta = st["beta"]
        mc = [x - o for x, o in zip(m, off)] if m else None

        gr = [math.radians(v - b) for v, b in zip(g, bias)]
        q = madgwick(q, gr, a, mc if (use_mag and mc) else None, beta, dt)

        heading = None
        if mc:
            e = euler(q)
            r_, p_ = math.radians(e[0]), math.radians(e[1])
            xh = mc[0] * math.cos(p_) + mc[1] * math.sin(r_) * math.sin(p_) + mc[2] * math.cos(r_) * math.sin(p_)
            yh = mc[1] * math.cos(r_) - mc[2] * math.sin(r_)
            heading = (math.degrees(math.atan2(-yh, xh)) + 360) % 360

        n_rate += nev
        if time.time() - t_rate >= 1:
            rate = n_rate / (time.time() - t_rate)
            n_rate, t_rate = 0, time.time()
        else:
            rate = None
        with lock:
            st["q"], st["euler"], st["acc"], st["gyr"] = q, euler(q), a, [v - b for v, b in zip(g, bias)]
            st["mag"] = mc or [0, 0, 0]
            st["mag_heading"] = heading
            st["lat_us"] = (t1 - t0) / 1000
            st["evt_us"] = (time.clock_gettime_ns(time.CLOCK_MONOTONIC) - ts) / 1000
            st["samples"] += 1
            st["temp"] = t / 128 + 25
            st["mag_cal_left"] = max(0, round(mag_cal_end - time.time())) if mag_cal_end else 0
            if rate is not None:
                st["rate"] = rate


PAGE = r"""<!doctype html><html><head><meta charset="utf-8"><title>AHRS — usb-bridge</title>
<style>
body{margin:0;font:14px system-ui,sans-serif;background:#111;color:#ddd;display:grid;grid-template-columns:1fr 360px;height:100vh}
#view{position:relative} #side{padding:12px;border-left:1px solid #333;overflow:auto}
table{width:100%;border-collapse:collapse} td{padding:2px 4px} td:first-child{color:#999}
.big{font-size:22px;font-variant-numeric:tabular-nums} button{margin:4px 4px 0 0;padding:6px 10px;background:#333;color:#ddd;border:1px solid #555;border-radius:4px;cursor:pointer}
canvas.plot{width:100%;height:110px;background:#181818;margin-top:6px} .lg span{margin-right:10px}
#hud{position:absolute;left:12px;top:10px;font-size:13px;color:#aaa}
</style></head><body><div id="view"><div id="hud">drag = rotate view, wheel = zoom</div></div><div id="side">
<h3 style="margin:4px 0">AHRS <span id="phase" style="font-size:13px;color:#ca3"></span></h3>
<table><tr><td>Roll</td><td class="big" id="roll"></td></tr><tr><td>Pitch</td><td class="big" id="pitch"></td></tr>
<tr><td>Yaw</td><td class="big" id="yaw"></td></tr><tr><td>Mag heading</td><td class="big" id="hdg"></td></tr></table>
<div class="lg"><span style="color:#e44">■ roll</span><span style="color:#4c4">■ pitch</span><span style="color:#48f">■ yaw</span></div>
<canvas class="plot" id="pe"></canvas>
<div class="lg"><span style="color:#e44">■ gx</span><span style="color:#4c4">■ gy</span><span style="color:#48f">■ gz</span> dps</div>
<canvas class="plot" id="pg"></canvas>
<table id="info"></table>
<button onclick="cmd('reset')">Reset + gyro bias</button>
<button onclick="cmd('magcal')">Mag calibrate (20 s)</button>
<button id="usemag" onclick="cmd('usemag')">Use mag</button>
<p style="color:#888;font-size:12px">Axes: red X, green Y, blue Z of the ICM-42670-P. Yellow arrow = gravity
measured by the accelerometer, cyan = magnetic field (BMM150, after --mag-map and calibration).</p>
</div>
<script type="importmap">{"imports":{"three":"https://unpkg.com/three@0.160.0/build/three.module.js","three/addons/":"https://unpkg.com/three@0.160.0/examples/jsm/"}}</script>
<script type="module">
import * as THREE from 'three'; import {OrbitControls} from 'three/addons/controls/OrbitControls.js';
const el=document.getElementById('view'), R=new THREE.WebGLRenderer({antialias:true});
R.setPixelRatio(devicePixelRatio); el.appendChild(R.domElement);
const S=new THREE.Scene(); S.background=new THREE.Color(0x15171a);
const C=new THREE.PerspectiveCamera(45,1,0.1,1000); C.position.set(70,60,90);
const ctl=new OrbitControls(C,R.domElement);
S.add(new THREE.HemisphereLight(0xffffff,0x334455,1.2)); const dl=new THREE.DirectionalLight(0xffffff,1.2); dl.position.set(30,80,40); S.add(dl);
const grid=new THREE.GridHelper(160,16,0x444444,0x2a2a2a); grid.position.y=-30; S.add(grid);
// world: sensor frame (x,y,z with z up) -> three (x, z, -y)
const board=new THREE.Group(); S.add(board);
const pcb=new THREE.Mesh(new THREE.BoxGeometry(51,1.6,23),new THREE.MeshStandardMaterial({color:0x1d5e2c,roughness:.6})); board.add(pcb);
const chip=new THREE.Mesh(new THREE.BoxGeometry(3,1,2.5),new THREE.MeshStandardMaterial({color:0x222222})); chip.position.set(-19,1.2,-3); board.add(chip);
const gps=new THREE.Mesh(new THREE.BoxGeometry(15.5,6,15.5),new THREE.MeshStandardMaterial({color:0xbbbbbb,metalness:.5})); gps.position.set(0,-3.8,0); board.add(gps);
function arrow(dir,col,len){const a=new THREE.ArrowHelper(dir,new THREE.Vector3(0,0,0),len,col,5,3);return a}
board.add(arrow(new THREE.Vector3(1,0,0),0xee4444,40)); board.add(arrow(new THREE.Vector3(0,0,-1),0x44cc44,30)); board.add(arrow(new THREE.Vector3(0,1,0),0x4488ff,30));
const gArr=arrow(new THREE.Vector3(0,-1,0),0xffcc00,25); S.add(gArr); const mArr=arrow(new THREE.Vector3(1,0,0),0x00dddd,25); S.add(mArr);
function resize(){const w=el.clientWidth,h=el.clientHeight;R.setSize(w,h);C.aspect=w/h;C.updateProjectionMatrix()} addEventListener('resize',resize); resize();
const toT=v=>new THREE.Vector3(v[0],v[2],-v[1]);
let s=null; const hist={e:[],g:[]};
function plot(id,data,range){const c=document.getElementById(id),w=c.width=c.clientWidth,h=c.height=c.clientHeight,x=c.getContext('2d');
 x.strokeStyle='#333';x.beginPath();x.moveTo(0,h/2);x.lineTo(w,h/2);x.stroke();
 ['#e44','#4c4','#48f'].forEach((col,k)=>{x.strokeStyle=col;x.beginPath();data.forEach((d,i)=>{const px=i*w/300,py=h/2-d[k]/range*h/2;i?x.lineTo(px,py):x.moveTo(px,py)});x.stroke()});
 x.fillStyle='#777';x.fillText('±'+range,4,10)}
window.cmd=c=>fetch('/cmd?'+c);
const es=new EventSource('/events'); es.onmessage=ev=>{s=JSON.parse(ev.data);
 const [w,qx,qy,qz]=s.q; board.quaternion.set(qx,qz,-qy,w);
 const a=s.acc,an=Math.hypot(...a)||1; gArr.setDirection(toT(a.map(v=>-v/an)).applyQuaternion(board.quaternion));
 const m=s.mag,mn=Math.hypot(...m); mArr.visible=mn>0; if(mn>0)mArr.setDirection(toT(m.map(v=>v/mn)).applyQuaternion(board.quaternion));
 const f=v=>(v>=0?'+':'')+v.toFixed(1)+'°';
 roll.textContent=f(s.euler[0]);pitch.textContent=f(s.euler[1]);yaw.textContent=f(s.euler[2]);
 hdg.textContent=s.mag_heading==null?'—':s.mag_heading.toFixed(0)+'°'+(s.mag_cal?'':' (uncal.)');
 phase.textContent=s.phase=='running'?'':s.phase; usemag.textContent=s.use_mag?'Use mag: ON':'Use mag: OFF';
 hist.e.push(s.euler);hist.g.push(s.gyr);if(hist.e.length>300){hist.e.shift();hist.g.shift()}
 info.innerHTML=[['IMU rate',s.rate.toFixed(1)+' Hz'],['SPI read 14 B',s.lat_us.toFixed(0)+' us'],['INT edge → data',s.evt_us.toFixed(0)+' us'],
  ['|a|',Math.hypot(...s.acc).toFixed(3)+' g'],['|B|',mn.toFixed(1)+' uT'],['Gyro bias',s.bias_dps.map(v=>v.toFixed(2)).join(' ')+' dps'],
  ['Mag map',s.mag_map],['Mag offset',s.mag_cal?s.mag_cal.map(v=>v.toFixed(1)).join(' ')+' uT':(s.mag_cal_left?'calibrating… '+s.mag_cal_left+' s':'not calibrated')],
  ['Temperature',s.temp.toFixed(1)+' °C'],['Samples',s.samples]].map(r=>`<tr><td>${r[0]}</td><td>${r[1]}</td></tr>`).join('')};
(function loop(){ctl.update();R.render(S,C);if(s&&hist.e.length){plot('pe',hist.e,180);plot('pg',hist.g,250)}requestAnimationFrame(loop)})();
</script></body></html>"""


class H(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/":
            body = PAGE.encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/events":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            try:
                while True:
                    with lock:
                        msg = json.dumps(st)
                    self.wfile.write(f"data: {msg}\n\n".encode())
                    self.wfile.flush()
                    time.sleep(1 / 30)
            except (BrokenPipeError, ConnectionResetError):
                pass
        elif self.path.startswith("/cmd?"):
            c = self.path[5:]
            if c == "reset":
                ctl["reset"] = True
            elif c == "magcal":
                ctl["mag_cal_start"] = True
            elif c == "usemag":
                with lock:
                    st["use_mag"] = not st["use_mag"]
            self.send_response(204)
            self.end_headers()
        else:
            self.send_error(404)

    def log_message(self, *a):
        pass


if __name__ == "__main__":
    threading.Thread(target=imu_thread, daemon=True).start()
    threading.Thread(target=mag_thread, daemon=True).start()
    print(f"AHRS view on http://localhost:{args.http}", flush=True)
    ThreadingHTTPServer(("127.0.0.1", args.http), H).serve_forever()
