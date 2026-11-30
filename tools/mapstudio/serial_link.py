"""Serial link to the Pico: line protocol of Anim::MapLink (src/anim/anim_map_link.h).

Every machine reply is one line containing '@{...json...}'.  Everything else the device prints (echo, prompt,
log lines) is passed to on_log.  Watch frames ({"w":1,...}) go to on_frame, everything else is the reply to
the request in flight.  One request at a time (a lock), so replies cannot be mixed up.
"""
import json
import queue
import threading
import time

import serial


class LinkError(Exception):
    pass


class DeviceLink:
    MAX_JSON = 8191          # device limit for "map put"

    def __init__(self, on_frame=None, on_log=None, on_state=None):
        self.on_frame = on_frame or (lambda f: None)
        self.on_log = on_log or (lambda s: None)
        self.on_state = on_state or (lambda s: None)
        self.ser = None
        self.port = None
        self._lock = threading.Lock()       # one request at a time
        self._wlock = threading.Lock()
        self._replies = queue.Queue()
        self._thread = None
        self._stop = threading.Event()
        self.info = None

    # ---- connection -------------------------------------------------------
    @property
    def connected(self):
        return self.ser is not None and self.ser.is_open

    def open(self, port, baud=115200):
        self.close()
        try:
            self.ser = serial.serial_for_url(port, baudrate=baud, timeout=0.05, write_timeout=2)
        except (serial.SerialException, OSError, ValueError) as e:
            self.ser = None
            raise LinkError("cannot open %s: %s" % (port, e))
        self.port = port
        self._stop.clear()
        self._thread = threading.Thread(target=self._read_loop, daemon=True)
        self._thread.start()
        try:
            self._write(b"\r")                                # end whatever half-typed line the CLI may hold
            time.sleep(0.15)
            for attempt in range(3):
                try:
                    self.info = self.request("map info", timeout=1.2)
                    break
                except LinkError:
                    if attempt == 2:
                        raise
            if self.info.get("proto") != 1:
                raise LinkError("device speaks protocol %r, this tool needs 1" % self.info.get("proto"))
        except LinkError:
            self.close()
            raise
        self.on_state(True)
        return self.info

    def close(self):
        was = self.connected
        self._stop.set()
        if self.ser is not None:
            try:
                self.ser.close()
            except Exception:
                pass
        if self._thread and self._thread is not threading.current_thread():
            self._thread.join(timeout=1)
        self.ser = None
        self.info = None
        if was:
            self.on_state(False)

    # ---- low level ----------------------------------------------------------
    def _write(self, data):
        if not self.connected:
            raise LinkError("not connected")
        try:
            with self._wlock:
                self.ser.write(data)
                self.ser.flush()
        except (serial.SerialException, OSError) as e:
            raise LinkError("write failed: %s" % e)

    def _read_loop(self):
        buf = b""
        while not self._stop.is_set():
            try:
                chunk = self.ser.read(512)
            except (serial.SerialException, OSError, AttributeError, TypeError):
                break
            if not chunk:
                if self.ser is None or not self.ser.is_open:
                    break
                continue
            buf += chunk
            while True:
                i = buf.find(b"\n")
                if i < 0:
                    break
                line, buf = buf[:i], buf[i + 1:]
                self._line(line.decode("utf-8", "replace").strip("\r "))
            if len(buf) > 65536:
                buf = b""
        if not self._stop.is_set():                           # cable pulled / device reset
            self.ser = None
            self.info = None
            self.on_state(False)

    def _line(self, line):
        k = line.find("@{")
        if k >= 0:
            try:
                obj = json.loads(line[k + 1:])
            except ValueError:
                self.on_log(line)
                return
            if "w" in obj:
                self.on_frame(obj)
            else:
                self._replies.put(obj)
            return
        if line.strip(" >"):
            self.on_log(line)

    # ---- requests -------------------------------------------------------------
    def request(self, cmd, payload=None, timeout=3.0):
        """Send one command line (and an optional raw payload for 'map put'); return the reply object."""
        with self._lock:
            while not self._replies.empty():
                self._replies.get_nowait()
            self._write(cmd.encode() + b"\r")
            if payload is not None:
                time.sleep(0.02)
                for i in range(0, len(payload), 256):
                    self._write(payload[i:i + 256])
                    time.sleep(0.004)
            try:
                return self._replies.get(timeout=timeout)
            except queue.Empty:
                raise LinkError("no reply to '%s' within %.1f s" % (cmd, timeout))

    def _ok(self, r):
        if not r.get("ok", False) and "err" in r:
            raise LinkError(r["err"])
        return r

    # ---- commands ---------------------------------------------------------------
    def get_info(self):
        self.info = self.request("map info")
        return self.info

    def get_graph(self):
        return self.request("map get", timeout=4).get("graph")

    def put_graph(self, graph):
        text = json.dumps(graph, separators=(",", ":")).encode()
        if len(text) > self.MAX_JSON:
            raise LinkError("graph is %d bytes, the device accepts %d" % (len(text), self.MAX_JSON))
        return self._ok(self.request("map put %d" % len(text), payload=text, timeout=5))

    def watch(self, on, hz=20):
        return self._ok(self.request("map watch on %d" % hz if on else "map watch off"))

    def set_input(self, id_, v):
        return self._ok(self.request("map set %s %.4f" % (id_, v), timeout=1.5))

    def set_param(self, id_, key, value):
        return self._ok(self.request("map param %s %s %s" % (id_, key, value), timeout=1.5))

    def get_robot(self):
        return self.request("map robot").get("robot")

    def set_robot(self, name):
        self._ok(self.request("map robot %s" % name, timeout=4))
        return self.get_robot()

    def enable(self, on):
        return self._ok(self.request("map on" if on else "map off"))

    def list_maps(self):
        return self.request("map ls").get("maps", [])

    def save_map(self, name):
        return self._ok(self.request("map save %s" % name, timeout=5))

    def load_map(self, name):
        return self._ok(self.request("map load %s" % name, timeout=5))
