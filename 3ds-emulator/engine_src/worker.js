/*
 * Nintendo 3DS engine thread. GPL-3.0-or-later, source: see SOURCE.txt in this folder.
 * Based on gaemboy3ds-worker.js from GAEMBOY 3DS Web (Domenico Gonnelli, LetLutraCook and contributors).
 * Hosts the WebAssembly module, runs the frames and draws into the OffscreenCanvas of the player frame. Nothing is stored
 * here: the console's memory card lives in memory and is handed to the page, which keeps it in the visitor's browser.
 */
import createCore from '__CORE__';

const SAVES = '/console/saves', CARD = `${SAVES}/Azahar`, SD = `${CARD}/sdmc`, STATE = '/console/moment.bin';
// Programs made with libctru start their sound only if this file exists; its contents are ignored, so an empty one is enough.
const DSP_MARK = `${SD}/3ds/dspfirm.cdc`;
const FRAME_MS = 16.715, LATE_FRAMES = 6, ROM_BLOCK = 1 << 20, ROM_BLOCKS = 64, CARD_MS = 2000, THUMB_W = 200;
const post = (m, tr) => self.postMessage(m, tr || []);

let mod = null, canvas = null, view = null, paused = false, speed = 1, dead = false, hidden = false;
let stateAt = 0, msgSeen = 0;
const i32 = () => new Int32Array(mod.wasmMemory.buffer);
const status = () => Atomics.load(i32(), stateAt >> 2);

// ---- log -------------------------------------------------------------------------------------------
let log = [];
const line = (s) => { log.push(s); if (log.length > 800) log.splice(0, 400); };

// ---- game file -------------------------------------------------------------------------------------

// Reading a picked file costs the same for 1 byte and for 1 MB, so the game is read in large blocks and the recent ones are kept.
function cacheReads(WORKERFS) {
  const caches = new WeakMap(), wait = new Int32Array(new SharedArrayBuffer(4));
  const load = (blob) => {
    for (let n = 0; ; n++) {
      try { return new Uint8Array(new FileReaderSync().readAsArrayBuffer(blob)); } catch (e) {
        if (n >= 6) { post({ type: 'dead', code: 'read' }); dead = true; throw e; }
        Atomics.wait(wait, 0, 0, 20 << n);      // Safari sometimes refuses a large file for a moment
      }
    }
  };
  const block = (blob, i) => {
    let c = caches.get(blob);
    if (!c) caches.set(blob, (c = new Map()));
    let d = c.get(i);
    if (d) c.delete(i);
    else {
      d = load(blob.slice(i * ROM_BLOCK, Math.min(blob.size, (i + 1) * ROM_BLOCK)));
      if (c.size >= ROM_BLOCKS) c.delete(c.keys().next().value);
    }
    c.set(i, d);
    return d;
  };
  WORKERFS.stream_ops.read = (stream, buffer, offset, length, position) => {
    const blob = stream.node.contents, end = Math.min(blob.size, position + length);
    let pos = position;
    while (pos < end) {
      const i = Math.floor(pos / ROM_BLOCK), d = block(blob, i), from = pos - i * ROM_BLOCK, n = Math.min(d.length - from, end - pos);
      buffer.set(d.subarray(from, from + n), offset + (pos - position));
      pos += n;
    }
    return Math.max(0, end - position);
  };
}

// ---- memory card ------------------------------------------------------------------------------------

const shipped = new Map();      // files that came with the game or were made at start: not the player's saves until they change
function walk(dir, visit) {
  const { FS } = mod;
  let list;
  try { list = FS.readdir(dir); } catch { return; }
  for (const n of list) {
    if (n === '.' || n === '..') continue;
    const f = `${dir}/${n}`, st = FS.stat(f);
    if (FS.isDir(st.mode)) walk(f, visit); else visit(f, st);
  }
}
const mark = (st) => `${st.size}:${+st.mtime}`;
function walkCard(visit) { for (const d of ['sdmc', 'nand']) walk(`${CARD}/${d}`, (f, st) => { if (shipped.get(f) !== mark(st)) visit(f, st); }); }
function readCard() {
  const out = [];
  walkCard((f) => out.push({ path: f.slice(CARD.length + 1), data: mod.FS.readFile(f) }));
  return out;
}
let cardSign = '', cardNext = 0;
function watchCard(now) {
  if (now < cardNext) return;
  cardNext = now + CARD_MS;
  let s = '';
  walkCard((f, st) => { s += `${f}:${mark(st)};`; });
  if (s === cardSign) return;
  cardSign = s;
  const files = readCard();
  post({ type: 'card', files }, files.map((x) => x.data.buffer));
}
function put(FS, path, data) {
  if (path.split('/').includes('..')) return;
  FS.mkdirTree(path.slice(0, path.lastIndexOf('/')));
  FS.writeFile(path, data);
}

// ---- frames -----------------------------------------------------------------------------------------

const mc = new MessageChannel(), cell = new Int32Array(new SharedArrayBuffer(4));
let queued = false, deadline = 0, grabs = [], late = 1;
mc.port1.onmessage = tick;
function next() { if (!queued && !paused && !dead) { queued = true; mc.port2.postMessage(0); } }
// The system wakes a sleeping thread late (Windows by up to 15 ms), so the last stretch is spent awake.
function waitUntil(t) {
  for (;;) {
    const rem = t - performance.now();
    if (rem <= 0) return;
    if (hidden || rem > late + 1) {
      const ask = hidden ? rem : rem - late, t0 = performance.now();
      Atomics.wait(cell, 0, 0, ask);
      const over = performance.now() - t0 - ask;
      late = over > late ? Math.min(20, over) : Math.max(0.5, late * 0.99 + over * 0.01);
    }
  }
}
function oneFrame() {
  mod._gb3ds_run_frame();
  if (grabs.length) { const all = grabs; grabs = []; for (const g of all) g(); }
  const b = i32(), seq = b[(stateAt + 72) >> 2];
  if (seq !== msgSeen) {
    msgSeen = seq;
    const text = message(), m = /^Fatal Error encountered \((\d+)\)/.exec(text);
    if (m) { dead = true; post({ type: 'dead', code: m[1] === '16' ? 'off' : 'crash', msg: text, log: log.slice(-40) }); }
    else if (/unable to locate a 3DS system archive/.test(text)) post({ type: 'note', code: 'sysfile', msg: text });
  }
}
function tick() {
  queued = false;
  if (paused || dead || !mod) return;
  try { oneFrame(); } catch (e) { crash(e); return; }
  const now = performance.now();
  deadline += FRAME_MS / speed;
  if (now - deadline > LATE_FRAMES * FRAME_MS) deadline = now;
  watchCard(now);
  if (Atomics.load(i32(), (stateAt + 20) >> 2)) waitUntil(deadline);
  next();
}
function crash(e) {
  dead = true;
  const text = String((e && e.message) || e);
  post({ type: 'dead', code: /memory|allocation/i.test(text) ? 'memory' : 'crash', msg: text + '\n' + ((e && e.stack) || ''), log: log.slice(-40) });
}
function message() {
  const b = new Uint8Array(mod.wasmMemory.buffer, stateAt + 76, 256).slice();
  const end = b.indexOf(0);
  return new TextDecoder().decode(b.subarray(0, end < 0 ? 256 : end));
}
// The picture exists only until the frame is shown, so copies are made right after a frame. A paused game runs one frame for it.
function grab(fn) {
  return new Promise((ok, no) => {
    grabs.push(() => { try { ok(fn()); } catch (e) { no(e); } });
    if (paused && !dead) { try { oneFrame(); } catch (e) { crash(e); no(e); } }
  });
}

// ---- pictures ---------------------------------------------------------------------------------------

function picture(k) {
  const c = new OffscreenCanvas(400 * k, 480 * k), x = c.getContext('2d'), t = view.top, b = view.bottom;
  x.fillStyle = '#000';
  x.fillRect(0, 0, c.width, c.height);
  if (t[2] > 1) x.drawImage(canvas, t[0], t[1], t[2], t[3], 0, 0, 400 * k, 240 * k);
  if (b[2] > 1) x.drawImage(canvas, b[0], b[1], b[2], b[3], 40 * k, 240 * k, 320 * k, 240 * k);
  return c;
}
async function thumb() {
  const c = await grab(() => picture(1)), s = new OffscreenCanvas(THUMB_W, THUMB_W * 1.2), x = s.getContext('2d');
  x.imageSmoothingQuality = 'high';
  x.drawImage(c, 0, 0, s.width, s.height);
  return new FileReaderSync().readAsDataURL(await s.convertToBlob({ type: 'image/webp', quality: 0.85 }));
}

function setView(v) {
  view = v;
  if (canvas.width !== v.w || canvas.height !== v.h) { canvas.width = v.w; canvas.height = v.h; }
  mod._gb3ds_view(v.w, v.h, ...v.top, ...v.bottom, v.scale);
  if (paused && !dead) { try { oneFrame(); } catch (e) { crash(e); } }
}

function withText(list, fn) {
  const ptr = list.map((s) => {
    const b = new TextEncoder().encode(s), p = mod._malloc(b.length + 1), h = new Uint8Array(mod.wasmMemory.buffer);
    h.set(b, p);
    h[p + b.length] = 0;
    return p;
  });
  try { return fn(...ptr); } finally { ptr.forEach((p) => mod._free(p)); }
}

// ---- commands ---------------------------------------------------------------------------------------

const OPS = {
  pause(m) {
    if (paused === m.on) return;
    paused = m.on;
    if (!paused) { deadline = performance.now(); next(); } else { cardNext = 0; watchCard(performance.now()); }
  },
  speed(m) { speed = m.v; },
  hidden(m) { hidden = m.on; },
  view(m) { setView(m.view); },
  async state(m) {
    const t0 = performance.now(), pic = await thumb(), t1 = performance.now();
    let data = null;
    if (withText([STATE], (p) => mod._gb3ds_save_state_file(p))) {
      data = mod.FS.readFile(STATE);
      mod.FS.unlink(STATE);
    }
    line(`[moment] picture ${(t1 - t0).toFixed(0)} ms, state ${(performance.now() - t1).toFixed(0)} ms, ${data ? data.length : 0} bytes`);
    post({ id: m.id, data, thumb: pic }, data ? [data.buffer] : []);
  },
  putstate(m) {
    mod.FS.writeFile(STATE, m.data);
    const ok = withText([STATE], (p) => mod._gb3ds_load_state_file(p));
    mod.FS.unlink(STATE);
    setView(view);
    post({ id: m.id, ok: !!ok });
  },
  putcard(m) { for (const f of m.files) put(mod.FS, `${CARD}/${f.path}`, f.data); cardNext = 0; post({ id: m.id, ok: true }); },
  async shot(m) { post({ id: m.id, blob: await (await grab(() => picture(m.scale || 2))).convertToBlob({ type: 'image/png' }) }); },
  // One answer per code: was it understood.
  cheats(m) {
    mod._gb3ds_cheat_clear();
    post({ id: m.id, ok: m.list.map((c, i) => !!withText([`c${i}`, c], (n, t) => mod._gb3ds_cheat_add(n, t, 1))) });
  },
  text(m) { post({ id: m.id, code: withText([m.text], (p) => mod._gb3ds_keyboard(p, m.button)) }); },
  log(m) { post({ id: m.id, log: log.slice() }); },
};

async function boot(m) {
  canvas = m.canvas;
  canvas.addEventListener('webglcontextlost', () => { if (!dead) { dead = true; post({ type: 'dead', code: 'gpu' }); } });
  self.__gb3ds_startLoop = () => true;        // the frames are run from here, not by the module itself
  const v = m.view;
  view = v;
  canvas.width = v.w;
  canvas.height = v.h;
  const name = m.file.name.replace(/[^\w.\-]/g, '_');
  const rom = m.boot ? `${SD}/${m.boot}` : `/rom/${name}`;
  mod = await createCore({
    canvas,
    locateFile: (f) => (/\.wasm$/.test(f) ? m.wasm : f),
    arguments: [rom, ...m.args], print: line, printErr: line,
    onAbort: (why) => crash(why),
    preRun: [(mm) => {
      mod = mm;
      const { FS, WORKERFS } = mm;
      FS.mkdirTree(SD);
      if (!m.boot) {
        FS.mkdir('/rom');
        FS.mount(WORKERFS, { blobs: [{ name, data: m.file }] }, '/rom');
        cacheReads(WORKERFS);
      }
      for (const f of m.extra || []) {
        const p = `${SD}/${f.name}`;
        put(FS, p, f.data);
        shipped.set(p, mark(FS.stat(p)));
      }
      m.extra = null;
      for (const f of m.card || []) put(FS, `${CARD}/${f.path}`, f.data);
      try { FS.stat(DSP_MARK); } catch { put(FS, DSP_MARK, new Uint8Array(1024)); }
      shipped.set(DSP_MARK, mark(FS.stat(DSP_MARK)));
    }],
  });
  stateAt = mod._gb3ds_state();
  if (dead) return;
  if (status() !== 2) {
    dead = true;
    post({ type: 'dead', code: 'load', msg: message(), log: log.slice(-40) });
    return;
  }
  setView(v);
  msgSeen = i32()[(stateAt + 72) >> 2];
  deadline = performance.now();
  // The console creates its own folders and settings at start: they are not saves.
  walkCard((f, st) => { if (!(m.card || []).some((c) => `${CARD}/${c.path}` === f)) shipped.set(f, mark(st)); });
  m.card = null;
  post({ type: 'ready', memory: mod.wasmMemory, state: stateAt });
  next();
}

self.onmessage = ({ data: m }) => {
  if (m.cmd === 'boot') { boot(m).catch(crash); return; }
  if (!mod || dead || !OPS[m.cmd]) { if (m.id) post({ id: m.id, fail: true }); return; }
  Promise.resolve().then(() => OPS[m.cmd](m)).catch((e) => { if (m.id) post({ id: m.id, fail: true }); line('command ' + m.cmd + ': ' + e); });
};
