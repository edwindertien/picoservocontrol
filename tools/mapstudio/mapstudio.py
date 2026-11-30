#!/usr/bin/env python3
"""MapStudio — the mapping editor with a live serial link to the animation station (Pico 2W).

    pip install -r requirements.txt
    python mapstudio.py                      # then open http://127.0.0.1:8765 and pick the serial port
    python mapstudio.py --port COM5          # or /dev/ttyACM0: connect at start-up

The browser only talks to this program (HTTP); this program owns the serial port.  Graphs you save on the PC go
to ./graphs/*.json; "Save to device" writes /maps/<name>.json on the SD card.
"""
import argparse
import json
import os
import queue
import re
import sys
import threading
import time

from flask import Flask, Response, jsonify, request, send_from_directory, stream_with_context
from serial.tools import list_ports

from serial_link import DeviceLink, LinkError

HERE = os.path.dirname(os.path.abspath(__file__))
EDITOR = os.path.join(HERE, "..", "mapping_editor.html")
NAME_OK = re.compile(r"^[A-Za-z0-9_-]{1,20}$")

app = Flask(__name__, static_folder=os.path.join(HERE, "static"), static_url_path="/static")
GRAPHS = os.path.join(HERE, "graphs")
AP_SIM = False            # --ap-sim: serve the page exactly as the Pico's Wi-Fi access point does (polling, no port picker); for testing

# ---- fan-out of device events to all open browser tabs (server-sent events) -----------------------
clients = []
clients_lock = threading.Lock()
log_ring = []


def publish(kind, data):
    msg = "event: %s\ndata: %s\n\n" % (kind, json.dumps(data, separators=(",", ":")))
    with clients_lock:
        for q in clients:
            try:
                q.put_nowait((kind, msg))
            except queue.Full:                                   # slow tab: drop old events, newest frame wins
                try:
                    q.get_nowait()
                    q.put_nowait((kind, msg))
                except Exception:
                    pass


last_frame = [None]


def on_frame(f):
    last_frame[0] = f
    publish("frame", f)


def on_log(line):
    log_ring.append(line)
    del log_ring[:-200]
    publish("log", line)


def status():
    return {"connected": link.connected, "port": link.port, "info": link.info}


link = DeviceLink(on_frame=on_frame, on_log=on_log,
                  on_state=lambda s: publish("status", status()))


def api(fn):
    """JSON in/out, LinkError -> 502 with the device's message."""
    def wrapper(*a, **kw):
        try:
            r = fn(*a, **kw)
            return jsonify(r if r is not None else {"ok": True})
        except LinkError as e:
            return jsonify({"ok": False, "err": str(e)}), 502
    wrapper.__name__ = fn.__name__
    return wrapper


# ---- pages ------------------------------------------------------------------------------------------
@app.route("/")
def index():
    with open(EDITOR, encoding="utf-8") as f:
        html = f.read()
    tag = ('<script>window.MAPSTUDIO_AP=true;</script>' if AP_SIM else '') + '<script src="/live.js"></script>'
    html = html.replace("</body>", tag + "</body>") if "</body>" in html else html + tag
    return Response(html, mimetype="text/html")


@app.route("/live.js")
def live_js():
    return send_from_directory(app.static_folder, "live.js", mimetype="text/javascript", max_age=0)


# ---- device ------------------------------------------------------------------------------------------
@app.get("/api/ports")
def ports():
    return jsonify([{"device": p.device, "desc": p.description} for p in sorted(list_ports.comports())])


@app.get("/api/status")
def get_status():
    return jsonify(status())


@app.post("/api/connect")
@api
def connect():
    port = (request.get_json(force=True) or {}).get("port", "")
    if not port:
        raise LinkError("no port given")
    link.open(port)
    publish("status", status())
    return status()


@app.post("/api/disconnect")
@api
def disconnect():
    try:
        if link.connected:
            link.watch(False)
    except LinkError:
        pass
    link.close()
    return status()


@app.get("/api/graph")
@api
def get_graph():
    return {"graph": link.get_graph()}


@app.put("/api/graph")
@api
def put_graph():
    r = link.put_graph(request.get_json(force=True))
    link.get_info()
    publish("status", status())
    return r


@app.post("/api/watch")
@api
def watch():
    b = request.get_json(force=True) or {}
    return link.watch(bool(b.get("on", True)), int(b.get("hz", 20)))


@app.post("/api/set")
@api
def set_input():
    b = request.get_json(force=True)
    return link.set_input(str(b["id"]), float(b["v"]))


@app.post("/api/param")
@api
def set_param():
    b = request.get_json(force=True)
    return link.set_param(str(b["id"]), str(b["key"]), b["value"])


@app.get("/api/robot")
@api
def robot_get():
    return link.get_robot()


@app.post("/api/robot")
@api
def robot_set():
    return link.set_robot(str((request.get_json(force=True) or {}).get("name", "")))


@app.post("/api/enable")
@api
def enable():
    r = link.enable(bool((request.get_json(force=True) or {}).get("on", True)))
    link.get_info()
    publish("status", status())
    return r


@app.get("/api/maps")
@api
def device_maps():
    return {"maps": link.list_maps()}


@app.post("/api/maps/save")
@api
def device_save():
    n = (request.get_json(force=True) or {}).get("name", "")
    if not NAME_OK.match(n):
        raise LinkError("name: letters, digits, _ and - (max 20)")
    return link.save_map(n)


@app.post("/api/maps/load")
@api
def device_load():
    n = (request.get_json(force=True) or {}).get("name", "")
    if not NAME_OK.match(n):
        raise LinkError("bad name")
    r = link.load_map(n)
    link.get_info()
    publish("status", status())
    return r


@app.post("/api/console")
@api
def console():
    """Send one raw CLI line and return what the device printed meanwhile (diagnostics)."""
    cmd = str((request.get_json(force=True) or {}).get("cmd", "")).strip()
    if not cmd or len(cmd) > 100 or not link.connected:
        raise LinkError("need a connected device and a command under 100 characters")
    mark = len(log_ring)
    with link._lock:
        link._write(cmd.encode() + b"\r")
    time.sleep(0.5)
    return {"lines": log_ring[mark:]}


# ---- PC-side library --------------------------------------------------------------------------------
@app.get("/api/library")
def library():
    os.makedirs(GRAPHS, exist_ok=True)
    return jsonify(sorted(f[:-5] for f in os.listdir(GRAPHS) if f.endswith(".json")))


@app.get("/api/library/<name>")
def library_get(name):
    if not NAME_OK.match(name):
        return jsonify({"ok": False, "err": "bad name"}), 400
    p = os.path.join(GRAPHS, name + ".json")
    if not os.path.exists(p):
        return jsonify({"ok": False, "err": "not found"}), 404
    with open(p, encoding="utf-8") as f:
        return jsonify({"graph": json.load(f)})


@app.put("/api/library/<name>")
def library_put(name):
    if not NAME_OK.match(name):
        return jsonify({"ok": False, "err": "name: letters, digits, _ and - (max 20)"}), 400
    os.makedirs(GRAPHS, exist_ok=True)
    with open(os.path.join(GRAPHS, name + ".json"), "w", encoding="utf-8") as f:
        json.dump(request.get_json(force=True), f, indent=1)
    return jsonify({"ok": True})


@app.get("/api/frame")
def frame():
    """What the Pico's Wi-Fi page polls (only used with --ap-sim here)."""
    f = last_frame[0]
    return jsonify(f) if f else ("", 204)


# ---- live stream ------------------------------------------------------------------------------------
@app.get("/api/stream")
def stream():
    q = queue.Queue(maxsize=60)
    with clients_lock:
        clients.append(q)

    def gen():
        try:
            yield "event: status\ndata: %s\n\n" % json.dumps(status())
            while True:
                try:
                    _, msg = q.get(timeout=15)
                    yield msg
                except queue.Empty:
                    yield ": keepalive\n\n"
        finally:
            with clients_lock:
                if q in clients:
                    clients.remove(q)

    return Response(stream_with_context(gen()), mimetype="text/event-stream",
                    headers={"Cache-Control": "no-cache", "X-Accel-Buffering": "no"})


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port to connect at start-up (COM5, /dev/ttyACM0, spawn://./mapdev)")
    ap.add_argument("--ap-sim", action="store_true", help="test mode: behave like the Pico's Wi-Fi page (needs --port)")
    ap.add_argument("--host", default="127.0.0.1", help="bind address (default: this computer only)")
    ap.add_argument("--http-port", type=int, default=8765)
    a = ap.parse_args()
    global AP_SIM
    AP_SIM = a.ap_sim
    if a.port:
        try:
            link.open(a.port)
            print("connected to", a.port, link.info)
            if AP_SIM:
                link.watch(True, 20)
        except LinkError as e:
            print("could not connect:", e, file=sys.stderr)
    print("MapStudio: http://%s:%d" % (a.host, a.http_port))
    app.run(host=a.host, port=a.http_port, threaded=True, debug=False)


if __name__ == "__main__":
    main()
