#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Live GPS map: NMEA from a bridge UART -> web page with OpenStreetMap.

usage: gps_map.py [--port /dev/dln2/uart0-<serial>] [--baud 9600] [--http 8765] [--log FILE]

Open http://localhost:8765 . Shows fix status, position and track on the map,
satellites with signal strength, DOP and the raw NMEA tail. Standard library
only; the page loads Leaflet and the map tiles from the internet.
"""
import argparse, glob, json, os, termios, threading, time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BAUD = {4800: termios.B4800, 9600: termios.B9600, 19200: termios.B19200,
        38400: termios.B38400, 57600: termios.B57600, 115200: termios.B115200}

state = {
    "time": None, "date": None, "fix": 0, "fix_q": 0, "mode": 1, "lat": None, "lon": None,
    "alt": None, "speed_kmh": None, "course": None, "sats_used": 0, "hdop": None,
    "pdop": None, "vdop": None, "sats": {}, "track": [], "nmea": [], "sentences": 0,
    "bad_checksum": 0, "first_fix_s": None, "started": time.time(), "port": "",
}
lock = threading.Lock()
gsv_acc = {}


def checksum_ok(line):
    if not line.startswith("$") or "*" not in line:
        return False
    body, _, cs = line[1:].partition("*")
    x = 0
    for c in body:
        x ^= ord(c)
    try:
        return x == int(cs[:2], 16)
    except ValueError:
        return False


def coord(v, hemi):
    if not v:
        return None
    dot = v.index(".")
    deg = float(v[:dot - 2]) + float(v[dot - 2:]) / 60
    return -deg if hemi in ("S", "W") else deg


def fnum(v):
    try:
        return float(v)
    except ValueError:
        return None


def handle(line):
    f = line[1:line.index("*")].split(",")
    t = f[0][2:]
    talker = f[0][:2]
    s = state
    if t == "RMC":
        s["time"] = f[1][:6] or s["time"]
        s["date"] = f[9] or s["date"]
        if f[2] == "A":
            s["lat"], s["lon"] = coord(f[3], f[4]), coord(f[5], f[6])
            kn = fnum(f[7])
            s["speed_kmh"] = kn * 1.852 if kn is not None else None
            s["course"] = fnum(f[8])
    elif t == "GGA":
        s["fix_q"] = int(f[6] or 0)
        s["sats_used"] = int(f[7] or 0)
        s["hdop"] = fnum(f[8])
        s["alt"] = fnum(f[9])
        if s["fix_q"] > 0:
            s["lat"], s["lon"] = coord(f[2], f[3]), coord(f[4], f[5])
            if s["first_fix_s"] is None:
                s["first_fix_s"] = round(time.time() - s["started"], 1)
            p = [round(s["lat"], 7), round(s["lon"], 7)]
            if not s["track"] or s["track"][-1] != p:
                s["track"].append(p)
                del s["track"][:-2000]
    elif t == "GSA":
        s["mode"] = int(f[2] or 1)
        s["pdop"], s["hdop"], s["vdop"] = fnum(f[15]), fnum(f[16]), fnum(f[17])
        s["fix"] = s["mode"]
    elif t == "GSV":
        total, idx = int(f[1] or 1), int(f[2] or 1)
        acc = gsv_acc.setdefault(talker, {})
        if idx == 1:
            acc.clear()
        for i in range(4, len(f) - 3, 4):
            prn = f[i]
            if prn:
                acc[f"{talker}{prn}"] = {"sys": {"GP": "GPS", "GL": "GLONASS", "GA": "Galileo",
                                                 "GB": "BeiDou", "BD": "BeiDou", "GQ": "QZSS"}.get(talker, talker),
                                         "prn": prn, "elev": fnum(f[i + 1]), "az": fnum(f[i + 2]),
                                         "snr": fnum(f[i + 3])}
        if idx == total:
            sats = {k: v for k, v in s["sats"].items() if not k.startswith(talker)}
            sats.update(acc)
            s["sats"] = sats


def reader(port, baud):
    fd = os.open(port, os.O_RDONLY | os.O_NOCTTY)
    a = termios.tcgetattr(fd)
    a[0] = a[1] = a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[4] = a[5] = BAUD[baud]
    a[6][termios.VMIN], a[6][termios.VTIME] = 1, 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    buf = b""
    log = open(args.log, "a") if args.log else None
    while True:
        buf += os.read(fd, 512)
        *lines, buf = buf.split(b"\n")
        for raw in lines:
            line = raw.decode("ascii", "replace").strip()
            if not line.startswith("$"):
                continue
            with lock:
                if not checksum_ok(line):
                    state["bad_checksum"] += 1
                    continue
                state["sentences"] += 1
                state["nmea"].append(line)
                del state["nmea"][:-12]
                try:
                    handle(line)
                except (ValueError, IndexError):
                    pass
            if log:
                log.write(f"{time.time():.3f} {line}\n")
                log.flush()


PAGE = r"""<!doctype html><html><head><meta charset="utf-8"><title>GPS — usb-bridge</title>
<link rel="stylesheet" href="https://unpkg.com/leaflet@1.9.4/dist/leaflet.css">
<script src="https://unpkg.com/leaflet@1.9.4/dist/leaflet.js"></script>
<style>
body{margin:0;font:14px system-ui,sans-serif;display:grid;grid-template-columns:1fr 380px;height:100vh;background:#111;color:#ddd}
#map{height:100vh} #side{overflow:auto;padding:12px;border-left:1px solid #333}
h2{margin:4px 0 8px;font-size:16px} table{border-collapse:collapse;width:100%} td{padding:2px 4px}
td:first-child{color:#999} .badge{display:inline-block;padding:2px 8px;border-radius:10px;font-weight:600}
.nofix{background:#a33} .fix2{background:#a80} .fix3{background:#2a6}
.bar{height:12px;background:#2a6;display:inline-block;vertical-align:middle}
.sat td{font-size:12px} pre{font-size:11px;color:#8c8;white-space:pre-wrap;word-break:break-all}
#sky{display:block;margin:6px auto}
</style></head><body><div id="map"></div><div id="side">
<h2>GPS <span id="badge" class="badge nofix">no fix</span></h2>
<table id="info"></table>
<h2>Sky</h2><canvas id="sky" width="220" height="220"></canvas>
<h2>Satellites <span id="nsat"></span></h2><table id="sats"></table>
<h2>NMEA</h2><pre id="nmea"></pre></div>
<script>
const map=L.map('map').setView([52.52,13.40],3);
L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png',{maxZoom:19,attribution:'© OpenStreetMap'}).addTo(map);
const track=L.polyline([],{color:'#e33'}).addTo(map); let marker=null, circle=null, centered=false;
function fmtT(t,d){if(!t)return'—';let s=t.slice(0,2)+':'+t.slice(2,4)+':'+t.slice(4,6)+' UTC';if(d)s='20'+d.slice(4)+'-'+d.slice(2,4)+'-'+d.slice(0,2)+' '+s;return s}
function v(x,u,n=1){return x==null?'—':(+x).toFixed(n)+(u||'')}
function sky(sats){const c=document.getElementById('sky').getContext('2d'),R=100,cx=110,cy=110;
 c.clearRect(0,0,220,220);c.strokeStyle='#444';for(const r of[R,R*2/3,R/3]){c.beginPath();c.arc(cx,cy,r,0,7);c.stroke()}
 c.beginPath();c.moveTo(cx-R,cy);c.lineTo(cx+R,cy);c.moveTo(cx,cy-R);c.lineTo(cx,cy+R);c.stroke();
 c.fillStyle='#999';c.font='10px sans-serif';c.fillText('N',cx-3,cy-R-2);
 for(const s of sats){if(s.elev==null||s.az==null)continue;const r=R*(90-s.elev)/90,a=(s.az-90)*Math.PI/180;
  const x=cx+r*Math.cos(a),y=cy+r*Math.sin(a);c.fillStyle=s.snr?(s.snr>30?'#2c6':s.snr>20?'#ca3':'#c44'):'#666';
  c.beginPath();c.arc(x,y,6,0,7);c.fill();c.fillStyle='#ddd';c.fillText(s.prn,x+7,y+3)}}
async function tick(){try{const s=await (await fetch('/state')).json();
 const b=document.getElementById('badge');
 if(s.fix_q>0){b.className='badge '+(s.mode==3?'fix3':'fix2');b.textContent=(s.mode==3?'3D':'2D')+' fix'}else{b.className='badge nofix';b.textContent='no fix'}
 const up=Math.round(Date.now()/1000-s.started);
 document.getElementById('info').innerHTML=[
  ['Port',s.port],['Time',fmtT(s.time,s.date)],['Latitude',v(s.lat,'°',7)],['Longitude',v(s.lon,'°',7)],
  ['Altitude',v(s.alt,' m')],['Speed',v(s.speed_kmh,' km/h')],['Course',v(s.course,'°')],
  ['Sats used',s.sats_used],['HDOP / VDOP / PDOP',v(s.hdop,'',2)+' / '+v(s.vdop,'',2)+' / '+v(s.pdop,'',2)],
  ['Time to first fix',s.first_fix_s==null?'— (running '+up+' s)':s.first_fix_s+' s'],
  ['NMEA sentences / bad checksum',s.sentences+' / '+s.bad_checksum],['Track points',s.track.length]
 ].map(r=>`<tr><td>${r[0]}</td><td>${r[1]}</td></tr>`).join('');
 const sats=Object.values(s.sats).sort((a,b)=>(b.snr||0)-(a.snr||0));
 document.getElementById('nsat').textContent='('+sats.filter(x=>x.snr).length+' heard / '+sats.length+' in view)';
 document.getElementById('sats').innerHTML='<tr><td>sys</td><td>PRN</td><td>elev</td><td>az</td><td>SNR dB-Hz</td></tr>'+
  sats.map(x=>`<tr class="sat"><td>${x.sys}</td><td>${x.prn}</td><td>${v(x.elev,'',0)}</td><td>${v(x.az,'',0)}</td><td><span class="bar" style="width:${(x.snr||0)*2}px"></span> ${x.snr??'—'}</td></tr>`).join('');
 sky(sats); document.getElementById('nmea').textContent=s.nmea.join('\n');
 if(s.lat!=null&&s.fix_q>0){const p=[s.lat,s.lon];
  if(!marker){marker=L.marker(p).addTo(map);circle=L.circle(p,{radius:5,color:'#38f'}).addTo(map)}
  marker.setLatLng(p).bindPopup(`${s.lat.toFixed(7)}, ${s.lon.toFixed(7)}<br>alt ${v(s.alt,' m')}`);
  circle.setLatLng(p).setRadius(Math.max(3,(s.hdop||1)*2.5)); track.setLatLngs(s.track);
  if(!centered){map.setView(p,18);centered=true}}
}catch(e){} setTimeout(tick,1000)} tick();
</script></body></html>"""


class H(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/state":
            with lock:
                body = json.dumps(state).encode()
            ctype = "application/json"
        elif self.path == "/":
            body, ctype = PAGE.encode(), "text/html; charset=utf-8"
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=(sorted(glob.glob("/dev/dln2/uart0-*")) or [""])[0])
    ap.add_argument("--baud", type=int, default=9600, choices=sorted(BAUD))
    ap.add_argument("--http", type=int, default=8765)
    ap.add_argument("--log")
    args = ap.parse_args()
    state["port"] = args.port
    threading.Thread(target=reader, args=(args.port, args.baud), daemon=True).start()
    print(f"reading {args.port} at {args.baud}, open http://localhost:{args.http}", flush=True)
    ThreadingHTTPServer(("127.0.0.1", args.http), H).serve_forever()
