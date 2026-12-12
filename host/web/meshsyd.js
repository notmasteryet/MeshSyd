// MeshSyd web: the page around the wasm app (meshsyd-web.js, built from host/app/main_sdl.cpp).
// The node link is here: Web Serial (USB) or Web Bluetooth (Nordic UART, like the Android app's BleLink).
// The app speaks the serial companion framing: '<' len16 payload to the node, '>' len16 payload from it.
// Saved data (history, prefs, node snapshots) lives in /meshsyd, kept in IndexedDB.
'use strict';

var Module = window.Module = {
  canvas: document.getElementById('canvas'),
  print: (t) => console.log(t),
  printErr: (t) => console.log(t),
  onRuntimeInitialized() { Module.callMain(['web']); },
};

const NUS = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const NUS_RX = '6e400002-b5a3-f393-e0a9-e50e24dcca9e';   // app -> node (write)
const NUS_TX = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';   // node -> app (notify)

const $ = (id) => document.getElementById(id);
let link = null;   // { send(bytes), close() }

function toApp(bytes) {   // bytes from the node, in the serial framing
  const p = Module._malloc(bytes.length);
  HEAPU8.set(bytes, p);
  Module._meshsyd_web_rx(p, bytes.length);
  Module._free(p);
}
function linkClosed() {
  if (!link) return;
  link = null;
  Module._meshsyd_web_rx(0, -1);
}

async function openSerial() {
  const port = await navigator.serial.requestPort();
  await port.open({ baudRate: 115200 });
  const writer = port.writable.getWriter();
  const reader = port.readable.getReader();
  let chain = Promise.resolve();
  const l = {
    send(b) { chain = chain.then(() => writer.write(b)).catch((e) => { console.warn('serial write', e); }); },
    async close() {
      try { await reader.cancel(); } catch (e) {}
      try { reader.releaseLock(); writer.releaseLock(); await port.close(); } catch (e) {}
    },
  };
  (async () => {
    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value && value.length) toApp(value);
      }
    } catch (e) { console.warn('serial read', e); }
    if (link === l) linkClosed();
  })();
  return l;
}

// Developer / Wi-Fi link: a WebSocket that carries the serial framing as is (host/tools/ws_bridge.py in
// front of tools/fake_node.py --tcp, or of a Wi-Fi companion node). Page URL: ?ws=localhost:8765
function openWs(target) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket((/^wss?:/.test(target) ? '' : 'ws://') + target);
    ws.binaryType = 'arraybuffer';
    const l = { send(b) { ws.send(b); }, close() { ws.close(); } };
    ws.onopen = () => resolve(l);
    ws.onerror = () => reject(new Error('could not reach ' + target));
    ws.onmessage = (ev) => toApp(new Uint8Array(ev.data));
    ws.onclose = () => { if (link === l) linkClosed(); };
  });
}

async function openBle() {
  const dev = await navigator.bluetooth.requestDevice({
    filters: [{ services: [NUS] }, { namePrefix: 'MeshCore' }],
    optionalServices: [NUS],
  });
  setMsg('Connecting to ' + (dev.name || 'the node') + '…');
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  let gatt, rx, tx, l = null;
  let answered = false;   // the node has sent something: the link is good (until then a drop is reconnected)
  const onValue = (ev) => {
    const v = new Uint8Array(ev.target.value.buffer, ev.target.value.byteOffset, ev.target.value.byteLength);
    if (!v.length) return;
    answered = true;
    const f = new Uint8Array(v.length + 3);   // one notification = one frame: to the serial framing
    f[0] = 0x3e; f[1] = v.length & 0xff; f[2] = v.length >> 8;
    f.set(v, 3);
    toApp(f);
  };
  // First connect after pairing: the link can drop or refuse while it is being encrypted. One more try.
  const setup = async () => {
    for (let t = 0; ; t++) {
      try {
        gatt = await dev.gatt.connect();
        const svc = await gatt.getPrimaryService(NUS);
        rx = await svc.getCharacteristic(NUS_RX);
        tx = await svc.getCharacteristic(NUS_TX);
        tx.removeEventListener('characteristicvaluechanged', onValue);   // (again after a reconnect)
        tx.addEventListener('characteristicvaluechanged', onValue);
        await tx.startNotifications();   // the node asks for its PIN here if not paired yet
        break;
      } catch (e) {
        if (t >= 1) throw e;
        console.warn('ble setup', e);
        setMsg('Connecting to ' + (dev.name || 'the node') + ' again…');
        try { dev.gatt.disconnect(); } catch (e2) {}
        await sleep(1000);
      }
    }
    await sleep(300);   // just paired: let encryption settle before the first command
  };
  await setup();
  let ready = Promise.resolve();   // writes wait for it while the link is being set up again
  // a write refused while the link isn't encrypted yet is sent again (else the app's first command is lost)
  const write = async (frame) => {
    for (let t = 0; ; t++) {
      await ready;
      try { return await rx.writeValueWithResponse(frame); }
      catch (e) {
        if (t >= 5 || (!gatt.connected && answered)) throw e;
        console.warn('ble write, resending', e);
        await sleep(400);
      }
    }
  };
  // Pairing often drops the link right after the first connect (Chrome on Android, Windows): until the node
  // has answered, connect again (twice at most) instead of telling the app the link is gone; the app's own
  // retries resend its first command.
  let reconnects = 0;
  dev.addEventListener('gattserverdisconnected', () => {
    if (link !== l) return;
    if (answered || reconnects >= 2) { linkClosed(); return; }
    reconnects++;
    console.warn('ble dropped before the node answered: reconnecting', reconnects);
    ready = (async () => {
      try { await sleep(1000); await setup(); }
      catch (e) { console.warn('ble reconnect', e); if (link === l) linkClosed(); }
    })();
  });
  let pending = new Uint8Array(0);
  let chain = Promise.resolve();
  l = {
    send(b) {   // the app's '<' stream -> one GATT write per frame, in order
      const all = new Uint8Array(pending.length + b.length);
      all.set(pending); all.set(b, pending.length);
      let i = 0;
      while (all.length - i >= 3) {
        if (all[i] !== 0x3c) { i++; continue; }
        const n = all[i + 1] | (all[i + 2] << 8);
        if (all.length - i - 3 < n) break;
        const frame = all.slice(i + 3, i + 3 + n);
        chain = chain.then(() => write(frame)).catch((e) => console.warn('ble write', e));
        i += 3 + n;
      }
      pending = all.slice(i);
    },
    async close() { try { gatt.disconnect(); } catch (e) {} },
  };
  return l;
}

const WS = new URLSearchParams(location.search).get('ws');
function setMsg(t, err) { $('msg').textContent = t || ''; $('msg').className = err ? 'err' : ''; }
function buttons(on) {
  $('bt-ws').style.display = WS ? 'block' : 'none';
  $('bt-ws').disabled = !on;
  $('bt-usb').disabled = !on || !('serial' in navigator);
  $('bt-ble').disabled = !on || !('bluetooth' in navigator);
  $('bt-off').disabled = !on;
}

async function connect(kind) {
  buttons(false);
  setMsg(kind === 'usb' ? 'Pick the node’s USB port…' : 'Pick the node…');
  try {
    link = kind === 'usb' ? await openSerial() : kind === 'ws' ? await openWs(WS) : await openBle();
    Module._meshsyd_web_choose(1);
  } catch (e) {
    link = null;
    setMsg(e && e.name === 'NotFoundError' ? '' : String(e && e.message || e), true);
    buttons(true);
  }
}

// The browser's Back (and Android's back gesture) = the app's back: one extra history entry stands in front of
// the page; Back pops it, the app goes back, the entry is pushed again. With nothing to go back to in the app
// (Home, or the connect screen), Back leaves the page as usual.
history.pushState({ meshsyd: 1 }, '');
addEventListener('popstate', () => {
  const running = $('connect').style.display === 'none';
  if (running && Module._meshsyd_web_back && Module._meshsyd_web_back()) history.pushState({ meshsyd: 1 }, '');
  else history.back();
});

// ---- called by the app (EM_JS in main_sdl.cpp) ----
Module.meshsydLinkWrite = (bytes) => { if (!link) return false; link.send(bytes); return true; };
Module.meshsydStatus = (code, msg) => {
  // 0 connect screen · 1 connecting · 2 failed, back to the connect screen · 3 stopped (reload) · 4 running
  if (code === 0) { $('connect').style.display = 'flex'; buttons(true); if ($('msg').className !== 'err') setMsg(''); }
  if (code === 1) setMsg(msg);
  if (code === 2) { const l = link; link = null; if (l) l.close(); setMsg(msg, true); buttons(true); }
  if (code === 3) {
    syncNow();
    $('connect').style.display = 'flex'; buttons(false);
    $('bt-reload').style.display = 'block';
    setMsg(msg, true);
  }
  if (code === 4) { $('connect').style.display = 'none'; document.title = 'MeshSyd — ' + msg; $('canvas').focus(); }
};
let syncing = false, mounted = false;
function syncNow() {
  if (!mounted || syncing) return;
  syncing = true;
  FS.syncfs(false, (e) => { syncing = false; if (e) console.warn('save', e); });
}
Module.meshsydMount = () => new Promise((resolve) => {
  FS.mkdir('/meshsyd');
  FS.mount(IDBFS, {}, '/meshsyd');
  FS.syncfs(true, (e) => {
    if (e) console.warn('load', e);
    mounted = true;
    setInterval(syncNow, 5000);
    resolve();
  });
});
$('bt-usb').onclick = () => connect('usb');
$('bt-ble').onclick = () => connect('ble');
$('bt-ws').onclick = () => connect('ws');
$('bt-off').onclick = () => { buttons(false); setMsg('Opening…'); Module._meshsyd_web_choose(2); };
$('bt-reload').onclick = () => location.reload();
if (!('serial' in navigator) && !('bluetooth' in navigator))
  $('note').textContent = 'This browser can’t reach a node over USB or Bluetooth. Use Chrome or Edge on a computer or Android.';
// A node's picture: the file chooser, then the centre square at 160 x 160 (low resolution on purpose: enough for
// the biggest avatar), written as host/app/Pictures.cpp reads it: "MSP1", width, height (u16 LE), then RGB.
const PIC = 160;
Module.meshsydPickPicture = (path) => {
  const inp = document.createElement('input');
  inp.type = 'file'; inp.accept = 'image/*';
  inp.onchange = async () => {
    const f = inp.files && inp.files[0];
    if (!f) return;
    try {
      const bm = await createImageBitmap(f, { imageOrientation: 'from-image' });
      const side = Math.min(bm.width, bm.height);
      const c = document.createElement('canvas'); c.width = c.height = PIC;
      const g = c.getContext('2d');
      g.imageSmoothingQuality = 'high';
      g.drawImage(bm, (bm.width - side) / 2, (bm.height - side) / 2, side, side, 0, 0, PIC, PIC);
      const px = g.getImageData(0, 0, PIC, PIC).data;
      const out = new Uint8Array(8 + PIC * PIC * 3);
      out.set([77, 83, 80, 49, PIC & 255, PIC >> 8, PIC & 255, PIC >> 8]);
      for (let i = 0, o = 8; i < PIC * PIC; i++, o += 3) { out[o] = px[i * 4]; out[o + 1] = px[i * 4 + 1]; out[o + 2] = px[i * 4 + 2]; }
      FS.writeFile(path, out);
      Module._meshsyd_web_pictures_changed();
      syncNow();
    } catch (e) { console.warn('picture', e); }
  };
  inp.click();
};

// Clipboard in text fields. SDL swallows Cmd/Ctrl+C/X/V (it cancels the key's default), so those keys skip it
// and the browser's own copy/cut/paste events follow, with the clipboard data and no permission prompt.
// The app takes them only while a text field is open (copy/cut: the whole field; LVGL has no selection here).
addEventListener('keydown', (e) => {
  if ((e.metaKey || e.ctrlKey) && !e.altKey && ['c', 'x', 'v'].includes(e.key.toLowerCase())) e.stopImmediatePropagation();
}, true);
document.addEventListener('paste', (e) => {
  const t = e.clipboardData && e.clipboardData.getData('text/plain');
  if (!t || !Module._meshsyd_web_paste) return;
  e.preventDefault();
  const n = new TextEncoder().encode(t + '\0'), p = Module._malloc(n.length);
  HEAPU8.set(n, p); Module._meshsyd_web_paste(p); Module._free(p);
});
for (const kind of ['copy', 'cut']) {
  document.addEventListener(kind, (e) => {
    if (!Module._meshsyd_web_copy) return;
    const p = Module._meshsyd_web_copy(kind === 'cut' ? 1 : 0);
    if (!p) return;
    e.clipboardData.setData('text/plain', UTF8ToString(p));
    e.preventDefault();
  });
}
addEventListener('pagehide', syncNow);

// The app needs WebAssembly JS Promise Integration (JSPI): Chrome/Edge 137+, Firefox 153+.
if (typeof WebAssembly.Suspending !== 'function') {
  setMsg('This browser is too old for MeshSyd. Use Chrome or Edge (137 or newer) or Firefox (153 or newer).', true);
} else {
  const sc = document.createElement('script');
  sc.src = 'meshsyd-web.js';
  sc.onerror = () => setMsg('Could not load the app.', true);
  document.body.appendChild(sc);
}
