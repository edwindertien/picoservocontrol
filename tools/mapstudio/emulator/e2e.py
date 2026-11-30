"""End-to-end check: browser <-> MapStudio <-> emulator.  Start ptydev.py + mapstudio.py first (see ptydev.py), then: python3 e2e.py [http://127.0.0.1:8765] [ap]
(add --ap-sim to mapstudio.py and "ap" here to test the page the way the Pico's Wi-Fi access point serves it)"""
import json, sys, time, urllib.request
from playwright.sync_api import sync_playwright
BASE = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:8765"
def api(path, method="GET", body=None):
    r = urllib.request.Request(BASE + path, method=method, data=None if body is None else json.dumps(body).encode(), headers={"Content-Type": "application/json"})
    return json.load(urllib.request.urlopen(r))
ok = True
def check(name, cond, extra=""):
    global ok; ok &= bool(cond); print(("PASS " if cond else "FAIL ") + name, extra)
with sync_playwright() as p:
    b = p.chromium.launch(); pg = b.new_page(viewport={"width": 1400, "height": 1000})
    errs = []; pg.on("pageerror", lambda e: errs.append(str(e)))
    AP = len(sys.argv) > 2 and sys.argv[2] == "ap"
    pg.goto(BASE); pg.wait_for_selector("#livebar")
    pg.wait_for_function("document.querySelector('#lv-state').textContent.startsWith('Live')", timeout=8000)
    check("connected and live", True)
    if AP: check("AP mode hides the port picker and the PC library", pg.is_hidden("#lv-gport") and pg.is_hidden("#lv-glib"))
    # device had no graph -> editor's graph was pushed on connect
    g = api("/api/graph")["graph"]; n_ed = pg.evaluate("JSON.parse(window.__editor.toJson()).nodes.length")
    check("editor graph pushed on connect", g and len(g["nodes"]) == n_ed, "%s nodes" % n_ed)
    # live values arrive: device frames drive the ports (knob slider -> map set -> out value)
    print("load:", pg.evaluate("window.__editor.loadText(%s)" % json.dumps(json.dumps({
        "format": "anim-mapping", "version": 1, "frameMs": 20, "nodes": [
            {"id": "n1", "type": "in.knob", "x": 20, "y": 40, "p": {"bind": "cc 1", "value": 0.2}},
            {"id": "n2", "type": "fx.scale", "x": 280, "y": 40, "p": {"gain": 1, "offset": 0, "clamp": "off"}},
            {"id": "n3", "type": "out.ch", "x": 540, "y": 40, "p": {"ch": 1, "label": "pan", "min": 0, "max": 4095}}],
        "wires": [["n1.out", "n2.in"], ["n2.out", "n3.in"]]}))))
    time.sleep(1.0)
    g = api("/api/graph")["graph"]; check("structural change uploaded", len(g["nodes"]) == 3)
    pg.evaluate("(()=>{const s=document.querySelector('.node[data-id=n1] input[type=range]');s.value=0.8;s.dispatchEvent(new Event('input'))})()")
    time.sleep(0.8)
    txt = pg.inner_text(".node[data-id=n3]")
    check("slider drives device, value comes back", "800" in txt.replace(".", "") or "3276" in txt, repr(txt.replace("\n", " ")))
    # param-only change goes through 'map param' (graph text patched on the device, no reload)
    t = json.loads(pg.evaluate("window.__editor.toJson()")); t["nodes"][1]["p"]["gain"] = 0.5
    pg.evaluate("window.__editor.loadText(%s)" % json.dumps(json.dumps(t)))
    time.sleep(1.0)
    g = api("/api/graph")["graph"]; check("param change reached device", [x for x in g["nodes"] if x["id"] == "n2"][0]["p"]["gain"] == 0.5)
    time.sleep(0.3)
    txt = pg.inner_text(".node[data-id=n3]"); check("output follows new gain (0.8*0.5=0.4 -> 1638 ticks)", "1638" in txt, repr(txt.replace("\n", " ")))
    # bad graph (cycle) is refused and the old one keeps running
    t = json.loads(pg.evaluate("window.__editor.toJson()")); t["wires"].append(["n2.out", "n2.in"])
    pg.evaluate("window.__editor.loadText(%s)" % json.dumps(json.dumps(t)))
    time.sleep(1.0)
    g = api("/api/graph")["graph"]; check("rejected graph leaves the running one", len(g["wires"]) == 2, "%d wires on device" % len(g["wires"]))
    check("error shown", "refused" in pg.inner_text("#lv-msg") or "loop" in pg.inner_text("#lv-msg").lower(), repr(pg.inner_text("#lv-msg")))
    # save on device / library
    pg.evaluate("window.__editor.loadText(%s)" % json.dumps(json.dumps(json.loads(json.dumps(g)))))
    pg.fill("#lv-name", "e2e1"); pg.click("#lv-dsave"); time.sleep(0.8)
    check("saved on SD", "e2e1" in api("/api/maps")["maps"])
    if not AP: pg.click("#lv-lsave"); time.sleep(0.5); check("saved on PC", "e2e1" in api("/api/library"))
    # every example graph of the editor must be accepted by the firmware's own loader (a wrong parameter type once slipped through)
    for opt in pg.eval_on_selector_all("#preset option", "e=>e.map(x=>x.value)"):
        pg.select_option("#preset", opt); time.sleep(0.4)
        try: r = api("/api/graph", "PUT", json.loads(pg.evaluate("window.__editor.toJson()"))); check("example '%s' accepted by the device" % opt, r.get("ok"), r.get("msg"))
        except Exception as e: check("example '%s' accepted by the device" % opt, False, str(e))
    pg.screenshot(path="/tmp/e2e.png")
    check("no page errors", not errs, errs[:2])
    b.close()
sys.exit(0 if ok else 1)
