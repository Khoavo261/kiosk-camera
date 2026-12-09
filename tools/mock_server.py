"""
May chu gia lap AI Server de thu firmware kiosk (chi dung thu vien chuan Python).

    python tools/mock_server.py --port 8000

Sau do dat CONFIG_KIOSK_SERVER_URL = http://<IP may tinh>:8000 trong menuconfig.
- POST /api/v1/recognize          : luu anh JPEG vao tools/captures/, tra ket qua gia
- POST|GET /api/v1/devices/heartbeat : in thong tin bo, tra cau hinh Wi-Fi (neu dat --wifi-ssid)
- GET  /tts/beep.pcm              : PCM 16kHz 16-bit mono (tieng bip) de thu loa
"""
import argparse
import collections
import json
import math
import os
import random
import struct
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
CAPTURE_DIR = os.path.join(HERE, "captures")


def make_beep(freq=880, ms=400, rate=16000):
    n = rate * ms // 1000
    return b"".join(
        struct.pack("<h", int(12000 * math.sin(2 * math.pi * freq * i / rate)))
        for i in range(n)
    )


BEEP = make_beep()

EVENTS = collections.deque(maxlen=40)
STATE = {"frames": 0, "last_heartbeat": None, "jpeg": b""}

PAGE = """<!DOCTYPE html><html lang="vi"><head><meta charset="utf-8">
<title>Kiosk test</title><style>
body{font-family:system-ui,sans-serif;margin:0;background:#111;color:#eee;display:flex;gap:16px;padding:16px}
img{width:min(70vh,55vw);border:2px solid #333;border-radius:8px}
#side{flex:1;min-width:0}.ev{padding:6px 8px;border-bottom:1px solid #222;font-size:14px}
.ok{color:#4ade80}.no{color:#999}.hb{color:#60a5fa}h2{margin:0 0 8px}small{color:#888}
</style></head><body>
<div><img id="cam" src="/last.jpg"><div><small id="stat"></small></div></div>
<div id="side"><h2>Ket qua tu bo kiosk</h2><div id="ev"></div></div>
<script>
async function tick(){
  document.getElementById('cam').src='/last.jpg?t='+Date.now();
  try{const r=await fetch('/events');const d=await r.json();
    document.getElementById('stat').textContent=
      'Khung hinh da nhan: '+d.frames+' | Heartbeat cuoi: '+(d.last_heartbeat||'chua co');
    document.getElementById('ev').innerHTML=d.events.map(e=>
      '<div class="ev '+e.cls+'">'+e.time+'  '+e.text+'</div>').join('');
  }catch(e){}
}
setInterval(tick,300);tick();
</script></body></html>"""


def add_event(cls, text):
    EVENTS.appendleft({"time": time.strftime("%H:%M:%S"), "cls": cls, "text": text})


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"  # cho phep keep-alive nhu firmware

    def _send(self, code, body, ctype="application/json"):
        if isinstance(body, (dict, list)):
            body = json.dumps(body, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _read_body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def do_GET(self):
        url = urlparse(self.path)
        if url.path == "/":
            return self._send(200, PAGE.encode(), "text/html; charset=utf-8")
        if url.path == "/last.jpg":
            return self._send(200, STATE["jpeg"], "image/jpeg")
        if url.path == "/events":
            return self._send(200, {"frames": STATE["frames"], "last_heartbeat": STATE["last_heartbeat"],
                                    "events": list(EVENTS)})
        if url.path == "/tts/beep.pcm":
            return self._send(200, BEEP, "application/octet-stream")
        if url.path == "/api/v1/devices/heartbeat":
            return self._heartbeat(url, b"")
        self._send(404, {"detail": "not found"})

    def do_POST(self):
        url = urlparse(self.path)
        body = self._read_body()
        if url.path == "/api/v1/recognize":
            return self._recognize(url, body)
        if url.path == "/api/v1/devices/heartbeat":
            return self._heartbeat(url, body)
        self._send(404, {"detail": "not found"})

    def _recognize(self, url, jpg):
        q = parse_qs(url.query)
        os.makedirs(CAPTURE_DIR, exist_ok=True)
        path = os.path.join(CAPTURE_DIR, "last.jpg")
        with open(path, "wb") as f:
            f.write(jpg)
        STATE["jpeg"] = jpg
        STATE["frames"] += 1
        matched = random.random() < self.server.match_rate
        res = {
            "matched": matched,
            "is_real": True,
            "cooldown_hit": False,
            "similarity": round(random.uniform(0.75, 0.95) if matched else random.uniform(0.1, 0.4), 3),
            "liveness_score": round(random.uniform(0.85, 0.99), 3),
            "elapsed_ms": round(random.uniform(40, 120), 1),
            "student_code": "HS001" if matched else "",
            "full_name": "Nguyen Van A" if matched else "",
            "class_name": "10A1" if matched else "",
            "attendance_status": "CO_MAT" if matched else "",
            "led_color": "green" if matched else "red",
            "tts_pcm_url": "/tts/beep.pcm" if matched else "",
        }
        if matched:
            add_event("ok", f"DIEM DANH: {res['full_name']} ({res['student_code']}, {res['class_name']}) "
                            f"- khop {res['similarity'] * 100:.1f}%")
        print(f"[recognize] {q.get('device_id', ['?'])[0]} fw={q.get('firmware_version', ['?'])[0]} "
              f"jpeg={len(jpg)}B -> {'MATCH' if matched else 'no match'}  (anh: {path})")
        self._send(200, res)

    def _heartbeat(self, url, body):
        q = parse_qs(url.query)
        try:
            info = json.loads(body) if body else {}
        except ValueError:
            info = {}
        print(f"[heartbeat] {time.strftime('%H:%M:%S')} {q.get('device_id', ['?'])[0]} {info}")
        STATE["last_heartbeat"] = time.strftime("%H:%M:%S")
        add_event("hb", f"Heartbeat: {info.get('network', '?')} ip={info.get('ip', '?')} "
                        f"camera_ok={info.get('camera_ok')} uptime={info.get('uptime_s')}s")
        resp = {"ok": True}
        if self.server.wifi_ssid:
            resp.update(wifi_rev=self.server.wifi_rev, wifi_ssid=self.server.wifi_ssid,
                        wifi_password=self.server.wifi_password)
        self._send(200, resp)

    def log_message(self, fmt, *args):
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8000)
    ap.add_argument("--match-rate", type=float, default=0.3)
    ap.add_argument("--wifi-ssid", default="")
    ap.add_argument("--wifi-password", default="")
    ap.add_argument("--wifi-rev", type=int, default=1)
    a = ap.parse_args()
    srv = ThreadingHTTPServer(("0.0.0.0", a.port), Handler)
    srv.match_rate = a.match_rate
    srv.wifi_ssid, srv.wifi_password, srv.wifi_rev = a.wifi_ssid, a.wifi_password, a.wifi_rev
    print(f"Mock AI Server dang chay tai http://0.0.0.0:{a.port}")
    srv.serve_forever()


if __name__ == "__main__":
    main()
