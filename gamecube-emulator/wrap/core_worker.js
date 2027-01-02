/*
 * Worker that hosts the emulator core. GPL-2.0-or-later, source: see SOURCE.txt next to the engine.
 * It never blocks: the core's own threads call back here for files. The disc is mounted, not copied: pieces are read on demand.
 * This file is joined after the engine script: the engine starts its threads from the same address, and there this part is skipped.
 * In:  {t: 'init', wasm, sys, mem, grow} {t: 'cmd', text} {t: 'boot', file, name} {t: 'disc', file, name}
 *      {t: 'card', files} {t: 'getcard', id} {t: 'save', id} {t: 'load', id, data}
 * Out: {t: 'memory', buffer, shared, audio} {t: 'notify', kind, text} {t: 'card', files} {t: 're', id, ...} {t: 'fatal', s}
 */
if (self.name !== 'em-pthread') (() => {
'use strict';
let M = null, mounts = 0, snap = null, cardTimer = 0;
const CARD = '/user/GC', isCard = (p) => typeof p === 'string' && p.startsWith(CARD + '/') && /(?:\/Card [AB]\/[^/]+\.gci|\.raw|\/MC_SYSTEM_AREA)$/i.test(p) && !/SRAM\.raw$/i.test(p);
const post = (m, tr) => self.postMessage(m, tr || []);

function command(text) { const p = M.stringToNewUTF8(text); M._gc_command(p); M._free(p); }
function put(path, data) { M.FS.mkdirTree(path.slice(0, path.lastIndexOf('/'))); M.FS.writeFile(path, data); }

// ---- memory card: the core keeps every save as a separate .gci file
function readCard() {
  const out = [];
  (function walk(dir) {
    let list; try { list = M.FS.readdir(dir); } catch (e) { return; }
    for (const n of list) {
      if (n === '.' || n === '..') continue;
      const f = dir + '/' + n;
      if (M.FS.isDir(M.FS.stat(f).mode)) walk(f); else if (isCard(f)) out.push({ path: f.slice(CARD.length + 1), data: M.FS.readFile(f) });
    }
  })(CARD);
  return out;
}
function cardTouched() { clearTimeout(cardTimer); cardTimer = setTimeout(() => post({ t: 'card', files: readCard() }), 300); }
function watchCard() {
  const FS = M.FS, close = FS.close.bind(FS), rename = FS.rename.bind(FS), unlink = FS.unlink.bind(FS);
  FS.close = (s) => { const p = (s.flags & 3) && s.node && FS.isFile(s.node.mode) ? FS.getPath(s.node) : null, r = close(s); if (isCard(p)) cardTouched(); return r; };
  FS.rename = (a, b) => { const r = rename(a, b); if (isCard(a) || isCard(b)) cardTouched(); return r; };
  FS.unlink = (p) => { const r = unlink(p); if (isCard(p)) cardTouched(); return r; };
}

// ---- save states: the core streams compressed blocks, they are collected in ordinary memory (not in the core's heap)
class Chunked {
  constructor(data) { this.size = data ? data.length : 0; this.buf = data || new Uint8Array(1 << 22); }
  io(mode, at, ptr, size) {
    if (mode === 2) return +(this.size === at);
    if (mode === 3) { this.size = at; return 1; }
    const heap = new Uint8Array(M.wasmMemory.buffer);
    if (mode === 0) { if (at + size > this.size) return 0; heap.set(this.buf.subarray(at, at + size), ptr); return 1; }
    if (at + size > this.buf.length) { const n = new Uint8Array(Math.max(this.buf.length * 2, at + size)); n.set(this.buf.subarray(0, this.size)); this.buf = n; }
    this.buf.set(heap.subarray(ptr, ptr + size), at);
    this.size = Math.max(this.size, at + size);
    return 1;
  }
}
function snapshot(id, data) {
  if (snap) { post({ t: 're', id, ok: false }); return; }
  snap = { id, save: !data, files: [new Chunked(data), new Chunked(null)], timer: setTimeout(() => snapDone(false, 'timeout'), 30000) };
  command(data ? 'web-load-state' : 'web-save-state');
}
function snapDone(ok, why) {
  if (!snap) return;
  const s = snap; snap = null; clearTimeout(s.timer);
  const d = ok && s.save ? s.files[0].buf.slice(0, s.files[0].size) : null;
  post({ t: 're', id: s.id, ok, why, data: d }, d ? [d.buffer] : []);
}

function mount(file, name) {
  const dir = '/disc' + (mounts++);
  M.FS.mkdir(dir);
  M.FS.mount(M.WORKERFS, { blobs: [{ name, data: file }] }, dir);
  return dir + '/' + name;
}

async function init(m) {
  // The maximum is reserved up front by some phone browsers, so there the size is fixed.
  const wasmMemory = new WebAssembly.Memory({ initial: m.mem * 16, maximum: (m.grow ? 1024 : m.mem) * 16, shared: true });
  M = await createDolphin({
    wasmMemory, locateFile: (f) => (/\.wasm$/.test(f) ? m.wasm : f),
    print: () => {}, printErr: (s) => { if (m.verbose) post({ t: 'log', s }); },
    onStateIO: (file, mode, at, ptr, size) => (snap ? snap.files[file].io(mode, at >>> 0, ptr >>> 0, size >>> 0) : 0),
    onNotify: (kind, text) => {
      if (kind === 'web-state-ok' || kind === 'web-state-error') { snapDone(kind === 'web-state-ok', text); return; }
      if (kind !== 'web-state-trace') post({ t: 'notify', kind, text });
    },
    onAbort: (what) => { snapDone(false, 'abort'); post({ t: 'fatal', s: String(what) }); },
  });
  for (const f of m.sys || []) put('/dolphin-data/Sys/' + f.path, f.data);
  watchCard();
  post({ t: 'memory', buffer: M.wasmMemory.buffer, shared: M._gc_shared(), audio: M._gc_audio() });
}

self.onmessage = (e) => {
  const m = e.data;
  if (m.t === 'init') { init(m).catch((err) => post({ t: 'fatal', s: String((err && err.stack) || err) })); return; }
  if (!M) return;
  if (m.t === 'cmd') command(m.text);
  else if (m.t === 'boot') command('boot ' + mount(m.file, m.name));
  else if (m.t === 'disc') command('disc ' + mount(m.file, m.name));
  else if (m.t === 'card') { for (const f of m.files) if (isCard(CARD + '/' + f.path) && !f.path.split('/').includes('..')) put(CARD + '/' + f.path, f.data); }
  else if (m.t === 'getcard') post({ t: 're', id: m.id, files: readCard() });
  else if (m.t === 'save') snapshot(m.id, null);
  else if (m.t === 'load') snapshot(m.id, m.data);
};
})();
