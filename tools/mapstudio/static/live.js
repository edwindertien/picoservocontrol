/* MapStudio live layer: connects the mapping editor (window.__editor) to the Pico through the Python server. */
(function () {
  'use strict';
  var E = window.__editor;
  if (!E) return;

  var AP = !!window.MAPSTUDIO_AP;   // served by the Pico's own Wi-Fi access point: no serial port, no PC library, values are polled
  var st = { connected: false, info: null, live: false };
  var lastSent = null;          // canonical form of the graph the device is running
  var auto = true, busy = false, pending = false, timer = 0, ports = [];
  var $ = function (s, r) { return (r || document).querySelector(s); };

  /* ---------- UI ---------- */
  var css = document.createElement('style');
  css.textContent =
    '#livebar{display:flex;flex-wrap:wrap;gap:8px 12px;align-items:center;padding:8px 10px;margin-bottom:10px;background:var(--panel);border:1px solid var(--line);border-radius:8px;font-size:12.5px}' +
    '#livebar .grp{display:flex;gap:6px;align-items:center}#livebar [hidden]{display:none!important}' +
    '#livebar select,#livebar input[type=text]{max-width:210px}' +
    '#livebar input[type=text]{width:110px}' +
    '#livebar .dot{width:9px;height:9px;border-radius:50%;background:var(--mute);flex:none}' +
    '#livebar.on .dot{background:var(--s5)}' +
    '#livebar .msg{font-family:var(--mono);color:var(--mute);min-width:0;overflow-wrap:anywhere}' +
    '#livebar .msg.err{color:var(--err)}' +
    '#lv-pbox{flex:1 1 100%;display:grid;gap:8px;min-width:0}#lv-pbox .grp{flex-wrap:wrap}' +
    '#lv-ptext{width:100%;box-sizing:border-box;resize:vertical;font:12px/1.45 var(--mono);color:inherit;background:transparent;border:1px solid var(--line);border-radius:6px;padding:8px;white-space:pre;overflow:auto}' +
    '#livebar button[disabled]{opacity:.45;cursor:default}';
  document.head.appendChild(css);

  var bar = document.createElement('div');
  bar.id = 'livebar';
  bar.innerHTML =
    '<div class="grp"><i class="dot"></i><b id="lv-state">Not connected</b></div>' +
    '<div class="grp" id="lv-gport"><select id="lv-port" aria-label="serial port"></select>' +
    '<button type="button" id="lv-refresh" title="rescan serial ports">Rescan</button>' +
    '<button type="button" id="lv-conn">Connect</button></div>' +
    '<div class="grp live-only"><label><input type="checkbox" id="lv-auto" checked> send changes live</label>' +
    '<button type="button" id="lv-push" title="send the whole graph to the device now">Send to device</button>' +
    '<button type="button" id="lv-pull" title="replace the editor with the graph running on the device">Read from device</button>' +
    '<button type="button" id="lv-en">Mapping on/off</button></div>' +
    '<div class="grp live-only"><label>Robot <select id="lv-robot" aria-label="robot / protocol"></select></label></div>' +
    '<div class="grp live-only"><input type="text" id="lv-name" placeholder="name" aria-label="map name" maxlength="20">' +
    '<button type="button" id="lv-dsave" title="write /maps/&lt;name&gt;.json on the station (SD card, or its flash without a card)">Save on station</button>' +
    '<select id="lv-dmaps" aria-label="maps on the station"></select>' +
    '<button type="button" id="lv-dload">Load from station</button></div>' +
    '<div class="grp" id="lv-glib"><select id="lv-lib" aria-label="graphs on this computer"></select>' +
    '<button type="button" id="lv-lload">Open</button>' +
    '<button type="button" id="lv-lsave" title="save to the graphs folder next to mapstudio.py">Save on PC</button></div>' +
    '<div class="grp" id="lv-gpanel" hidden><button type="button" id="lv-panels" aria-expanded="false" aria-controls="lv-pbox">Control panels</button></div>' +
    '<span class="msg" id="lv-msg" role="status"></span>' +
    '<div id="lv-pbox" hidden>' +
    '<div class="grp"><select id="lv-psel" aria-label="control-panel profile"></select>' +
    '<button type="button" id="lv-puse" title="make this the active panel">Use</button>' +
    '<button type="button" id="lv-pdel" title="delete this file from the station">Delete file</button></div>' +
    '<textarea id="lv-ptext" spellcheck="false" aria-label="profile text" rows="16"></textarea>' +
    '<div class="grp"><label>File <input type="text" id="lv-pname" maxlength="19" placeholder="name">.map</label>' +
    '<button type="button" id="lv-psave">Save on station</button>' +
    '<label>Open a .map file <input type="file" id="lv-pfile" accept=".map,.txt,text/plain"></label></div>' +
    '<div class="msg" id="lv-pinfo"></div></div>';
  var top = $('.top');
  (top ? top.parentNode : document.body).insertBefore(bar, top || document.body.firstChild);

  var msgT = 0;
  function say(t, bad) {
    var m = $('#lv-msg'); m.textContent = t; m.className = 'msg' + (bad ? ' err' : '');
    clearTimeout(msgT); if (!bad) msgT = setTimeout(function () { m.textContent = ''; }, 5000);
  }

  function http(method, url, body) {
    return fetch(url, {
      method: method, headers: { 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body)
    }).then(function (r) {
      return r.json().catch(function () { return {}; }).then(function (j) {
        if (!r.ok || j.ok === false) throw new Error(j.err || ('HTTP ' + r.status));
        return j;
      });
    });
  }

  $('#lv-robot').addEventListener('change', function () {
    var n = this.value; say('Selecting ' + n + ' ...');
    http('POST', '/api/robot', { name: n }).then(function () { say('Robot: ' + n); return scanRobot(); })
      .catch(function (e) { say(e.message, true); scanRobot(); });
  });

  function refreshUi() {
    bar.classList.toggle('on', st.connected);
    var info = st.info;
    $('#lv-state').textContent = st.connected
      ? 'Live · ' + (info && info.name ? info.name : 'no graph') + (info ? (info.on ? ' · mapping on' : ' · mapping off') : '')
      : 'Not connected';
    $('#lv-conn').textContent = st.connected ? 'Disconnect' : 'Connect';
    $('#lv-port').disabled = st.connected;
    bar.querySelectorAll('.live-only').forEach(function (g) {
      g.querySelectorAll('button,input,select').forEach(function (x) { x.disabled = !st.connected; });
    });
  }

  function fill(sel, items, keep) {
    var cur = sel.value; sel.innerHTML = '';
    items.forEach(function (it) {
      var o = document.createElement('option'); o.value = it.v; o.textContent = it.t; sel.appendChild(o);
    });
    if (keep && items.some(function (i) { return i.v === cur; })) sel.value = cur;
  }

  function scanPorts() {
    return http('GET', '/api/ports').then(function (p) {
      ports = p;
      fill($('#lv-port'), p.length ? p.map(function (x) { return { v: x.device, t: x.device + (x.desc && x.desc !== 'n/a' ? ' – ' + x.desc : '') }; })
        : [{ v: '', t: '(no serial ports found)' }], true);
    }).catch(function (e) { say(e.message, true); });
  }
  function scanLib() {
    return http('GET', '/api/library').then(function (l) {
      fill($('#lv-lib'), l.length ? l.map(function (n) { return { v: n, t: n }; }) : [{ v: '', t: '(no saved graphs)' }], true);
    }).catch(function () {});
  }
  function scanRobot() {
    return http('GET', '/api/robot').then(function (r) {
      st.robot = r;
      fill($('#lv-robot'), (r.presets || []).map(function (n) { return { v: n, t: n }; }));
      $('#lv-robot').value = r.name;
      if (E.setRobot) E.setRobot(r);
    }).catch(function () {});
  }
  function scanDev() {
    if (!st.connected) return;
    scanRobot();
    return http('GET', '/api/maps').then(function (r) {
      fill($('#lv-dmaps'), r.maps.length ? r.maps.map(function (n) { return { v: n, t: n }; }) : [{ v: '', t: '(none saved)' }], true);
    }).catch(function () {});
  }

  /* ---------- graph diff: what has to be re-sent, and how ---------- */
  function strip(g) {   // positions and the live value of knobs / channel blocks are not part of what the device runs
    return {
      nodes: g.nodes.map(function (n) {
        var p = Object.assign({}, n.p);
        if (n.type === 'in.knob' || n.type === 'in.chan') delete p.value;
        return { id: n.id, type: n.type, p: p };
      }),
      wires: g.wires
    };
  }
  function diff(oldG, newG) {          // -> {full:true} or {params:[[id,key,value],...]} (may be empty)
    if (!oldG) return { full: true };
    var a = strip(oldG), b = strip(newG);
    if (a.nodes.length !== b.nodes.length || JSON.stringify(a.wires) !== JSON.stringify(b.wires)) return { full: true };
    var out = [];
    for (var i = 0; i < a.nodes.length; i++) {
      var x = a.nodes[i], y = b.nodes[i];
      if (x.id !== y.id || x.type !== y.type) return { full: true };
      var keys = Object.keys(y.p);
      if (keys.length !== Object.keys(x.p).length) return { full: true };
      for (var k = 0; k < keys.length; k++) {
        var key = keys[k];
        if (x.p[key] === undefined) return { full: true };
        if (x.p[key] !== y.p[key]) out.push([x.id, key, y.p[key]]);
      }
    }
    return { params: out };
  }

  function current() { return JSON.parse(E.toJson()); }

  function pushFull(g) {
    return http('PUT', '/api/graph', g).then(function (r) {
      lastSent = g; say('Sent: ' + (r.msg || 'ok'));
    });
  }

  function sync() {
    if (!st.connected || !auto) return Promise.resolve();
    if (busy) { pending = true; return Promise.resolve(); }
    var g = current(), d = diff(lastSent, g);
    if (!d.full && !d.params.length) return Promise.resolve();
    busy = true;
    var p;
    if (d.full) p = pushFull(g);
    else {
      p = d.params.reduce(function (c, q) {
        return c.then(function () { return http('POST', '/api/param', { id: q[0], key: q[1], value: q[2] }); });
      }, Promise.resolve()).then(function () { lastSent = g; })
        .catch(function () { return pushFull(g); });         // e.g. "needs a full upload"
    }
    return p.catch(function (e) { say('Device refused the graph: ' + e.message + ' (still running the previous one)', true); })
      .then(function () { busy = false; if (pending) { pending = false; sync(); } });
  }

  E.onChange = function () { clearTimeout(timer); timer = setTimeout(sync, 60); };
  var inT = {};
  E.onInput = function (id, v) {
    if (!st.connected) return;
    var t = performance.now(), last = inT[id] || 0;
    if (t - last < 25) { clearTimeout(inT[id + '#']); inT[id + '#'] = setTimeout(function () { E.onInput(id, v); }, 30); return; }
    inT[id] = t;
    http('POST', '/api/set', { id: id, v: v }).catch(function () {});
  };

  /* ---------- connection ---------- */
  function goLive() {
    E.setLive(true); st.live = true;
    return http('POST', '/api/watch', { on: true, hz: 20 });
  }
  function leaveLive() { E.setLive(false); st.live = false; }

  function pull(quiet) {
    return http('GET', '/api/graph').then(function (r) {
      if (!r.graph) { if (!quiet) say('The device has no graph yet.'); return false; }
      lastSent = r.graph;
      var m = E.loadText(JSON.stringify(r.graph));
      if (m.indexOf('Loaded') !== 0) throw new Error(m);
      if (!quiet) say('Read the graph from the device.');
      return true;
    });
  }

  function adopt() {          // device has a graph -> show it; device is empty -> give it the editor's graph
    return pull(true).then(function (had) { if (!had) { lastSent = null; return sync(); } });
  }

  function connect() {
    var port = $('#lv-port').value;
    if (!port) { say('Pick a serial port first.', true); return; }
    say('Connecting…');
    http('POST', '/api/connect', { port: port }).then(function (s) {
      st.connected = true; st.info = s.info; refreshUi();
      return adopt();
    }).then(goLive).then(function () { say('Connected.'); scanDev(); refreshUi(); })
      .catch(function (e) { st.connected = false; leaveLive(); refreshUi(); say(e.message, true); });
  }
  function disconnect() {
    http('POST', '/api/disconnect').catch(function () {}).then(function () { st.connected = false; st.info = null; leaveLive(); refreshUi(); say('Disconnected.'); });
  }

  /* ---------- device events (server-sent) ---------- */
  function openStream() {
    var es = new EventSource('/api/stream');
    es.addEventListener('frame', function (ev) { try { E.feed(JSON.parse(ev.data)); } catch (e) {} });
    es.addEventListener('status', function (ev) {
      var s = JSON.parse(ev.data), was = st.connected;
      st.connected = s.connected; st.info = s.info; refreshUi();
      if (was && !s.connected) { leaveLive(); say('Connection to the device lost.', true); }
      if (!was && s.connected && !st.live) {            // server was started with --port, or another tab connected
        adopt().then(goLive).then(scanDev).catch(function () {});
      }
    });
  }

  /* ---------- buttons ---------- */
  $('#lv-refresh').onclick = scanPorts;
  $('#lv-conn').onclick = function () { st.connected ? disconnect() : connect(); };
  $('#lv-auto').onchange = function (e) { auto = e.target.checked; if (auto) sync(); };
  $('#lv-push').onclick = function () { busy = false; pushFull(current()).catch(function (e) { say('Device refused the graph: ' + e.message, true); }); };
  $('#lv-pull').onclick = function () { pull(false).catch(function (e) { say(e.message, true); }); };
  $('#lv-en').onclick = function () {
    http('POST', '/api/enable', { on: !(st.info && st.info.on) }).then(function () { }).catch(function (e) { say(e.message, true); });
  };
  $('#lv-dsave').onclick = function () {
    var n = $('#lv-name').value.trim();
    if (!n) { say('Type a name first.', true); return; }
    sync().then(function () { return http('POST', '/api/maps/save', { name: n }); })
      .then(function (r) { say(r.msg || 'saved'); scanDev(); }).catch(function (e) { say(e.message, true); });
  };
  $('#lv-dload').onclick = function () {
    var n = $('#lv-dmaps').value; if (!n) return;
    http('POST', '/api/maps/load', { name: n }).then(function () { return pull(true); })
      .then(function () { $('#lv-name').value = n; say('Loaded ' + n + ' from the station.'); }).catch(function (e) { say(e.message, true); });
  };
  $('#lv-lsave').onclick = function () {
    var n = $('#lv-name').value.trim() || prompt_name();
    if (!n) { say('Type a name first.', true); return; }
    http('PUT', '/api/library/' + encodeURIComponent(n), current()).then(function () { say('Saved ' + n + ' on this computer.'); scanLib(); })
      .catch(function (e) { say(e.message, true); });
  };
  function prompt_name() { return ''; }
  $('#lv-lload').onclick = function () {
    var n = $('#lv-lib').value; if (!n) return;
    http('GET', '/api/library/' + encodeURIComponent(n)).then(function (r) {
      var m = E.loadText(JSON.stringify(r.graph));
      if (m.indexOf('Loaded') !== 0) throw new Error(m);
      $('#lv-name').value = n; say('Opened ' + n + '.'); E.onChange();
    }).catch(function (e) { say(e.message, true); });
  };

  /* ---------- control-panel profiles (/panels/*.map): served by the station only, not by the PC tool ---------- */
  var panels = [], pDirty = false, pShown = '';
  function pcur() { var v = $('#lv-psel').value; return panels.filter(function (p) { return p.id === v; })[0]; }
  function scanPanels(sel) {
    return http('GET', '/api/panels').then(function (r) {
      panels = r.panels;
      fill($('#lv-psel'), panels.map(function (p) { return { v: p.id, t: p.name + (p.builtin ? ' (built-in)' : ' – ' + p.id) + (p.active ? ' · active' : '') }; }), true);
      if (sel && panels.some(function (p) { return p.id === sel; })) $('#lv-psel').value = sel;
      var c = pcur(); $('#lv-pdel').disabled = !c || c.builtin;
      $('#lv-pinfo').textContent = 'Disk: ' + r.disk + '. Plugged in: ' + (r.usb.length ? r.usb.map(function (u) { return 'usb,' + u; }).join('  ') : 'nothing') + '.' +
        (r.locked ? ' Unplug the USB panel before saving: the flash cannot be written while it is connected. Your text stays here.' : '');
      $('#lv-gpanel').hidden = false;
    });
  }
  function showPanel() {
    var c = pcur(); if (!c) return Promise.resolve();
    return fetch('/api/panel?id=' + encodeURIComponent(c.id), { cache: 'no-store' }).then(function (r) {
      if (!r.ok) throw new Error('cannot read ' + c.name);
      return r.text();
    }).then(function (t) {
      $('#lv-ptext').value = t; pDirty = false; pShown = c.id;
      $('#lv-pname').value = c.builtin ? c.name.toLowerCase().replace(/[^a-z0-9]+/g, '_').replace(/^_+|_+$/g, '').slice(0, 19) : c.id.replace(/\.map$/i, '');
      $('#lv-pdel').disabled = c.builtin;
    });
  }
  function perr(e) { say(e.message, true); }
  function dropOk() { return !pDirty || window.confirm('Discard the changes to this profile?'); }
  $('#lv-panels').onclick = function () {
    var b = $('#lv-pbox'), open = b.hidden; b.hidden = !open; this.setAttribute('aria-expanded', String(open));
    if (open) scanPanels(pShown || (panels.filter(function (p) { return p.active; })[0] || {}).id).then(function () { if (!pDirty) return showPanel(); }).catch(perr);
  };
  $('#lv-psel').onchange = function () { if (dropOk()) showPanel().catch(perr); else this.value = pShown; };
  $('#lv-ptext').oninput = function () { pDirty = true; };
  $('#lv-pfile').onchange = function () {
    var f = this.files[0], inp = this; if (!f || !dropOk()) { inp.value = ''; return; }
    f.text().then(function (t) {
      $('#lv-ptext').value = t; pDirty = true; inp.value = '';
      $('#lv-pname').value = f.name.replace(/\.[^.]*$/, '').replace(/[^A-Za-z0-9_-]+/g, '_').slice(0, 19);
      say('Opened ' + f.name + '. Not saved on the station yet.');
    }).catch(perr);
  };
  $('#lv-psave').onclick = function () {
    var n = $('#lv-pname').value.trim(); if (!n) { say('Type a file name first.', true); return; }
    fetch('/api/panel?name=' + encodeURIComponent(n), { method: 'PUT', headers: { 'Content-Type': 'text/plain' }, body: $('#lv-ptext').value.replace(/\r\n?/g, '\n') })
      .then(function (r) { return r.json().catch(function () { return {}; }).then(function (j) { if (!r.ok || j.ok === false) throw new Error(j.err || 'HTTP ' + r.status); return j; }); })
      .then(function (j) { pDirty = false; pShown = n + '.map'; say(j.msg, / ignored,/.test(j.msg)); return scanPanels(pShown); }).catch(perr);
  };
  $('#lv-puse').onclick = function () {
    var c = pcur(); if (!c) return;
    http('POST', '/api/panels/use', { id: c.id }).then(function () { say('Active panel: ' + c.name + (pDirty ? ' (as saved; your edits are not saved yet)' : '')); return scanPanels(c.id); }).catch(perr);
  };
  $('#lv-pdel').onclick = function () {
    var c = pcur(); if (!c || c.builtin || !window.confirm('Delete ' + c.id + ' from the station?')) return;
    http('POST', '/api/panels/delete', { id: c.id }).then(function (r) { say(r.msg); pDirty = false; pShown = ''; return scanPanels(); }).then(showPanel).catch(perr);
  };

  /* ---------- access-point mode: the device is the web server ---------- */
  function startAp() {
    $('#lv-gport').hidden = true; $('#lv-glib').hidden = true;
    st.connected = true;
    var fails = 0, n = 0;
    function poll() {
      fetch('/api/frame', { cache: 'no-store' }).then(function (r) { return r.status === 200 ? r.json() : null; })
        .then(function (f) {
          if (f) E.feed(f);
          if (fails >= 4) say('Connection restored.');
          fails = 0;
          if (++n % 25 === 0) return http('GET', '/api/status').then(function (s) { st.info = s.info; refreshUi(); });
        })
        .catch(function () { if (++fails === 4) say('No answer from the station (is this device still on its Wi-Fi?)', true); })
        .then(function () { setTimeout(poll, fails ? 600 : 66); });
    }
    http('GET', '/api/status').then(function (s) { st.info = s.info; refreshUi(); return adopt(); })
      .then(function () { E.setLive(true); st.live = true; poll(); scanDev(); scanPanels().catch(function () {}); })
      .catch(function (e) { say(e.message, true); });
  }

  refreshUi();
  if (AP) startAp(); else { scanPorts(); scanLib(); openStream(); }
  window.__mapstudio = { state: st, sync: sync, diff: diff, pull: pull };
})();
