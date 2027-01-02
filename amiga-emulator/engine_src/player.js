/*
 * Worker around the engine (emu.js + emu.wasm), see SOURCE.txt in this folder.
 * Request {id, op, ...} -> reply {id, ...} or {id, error}; {op: 'pad' | 'key' | 'mouse'} have no reply. News: {ev, ...}. Knows nothing about the page.
 */
'use strict';
var E = null, W = null, KNOWN = /^(engine|rom|memory|boot)$/;
var keys = 0, latch = 0, keys2 = 0, latch2 = 0, soft = 0, held = {}, later = [];
var mx = 0, my = 0, buttons = 0, clicked = 0;
var SOFT = { 65536: 32, 131072: 282, 262144: 13, 524288: 27 };   // button bits that are keys of the computer: space, F1, return, Esc
var disks = [], now = 0, stamp = {}, touched = {};               // files of the set, the one in the drive, their times, the ones the game wrote to

function str(s) { var b = new TextEncoder().encode(s), p = E._malloc(b.length + 1); E.HEAPU8.set(b, p); E.HEAPU8[p + b.length] = 0; return p; }
function say(f, a) { return E.UTF8ToString(E[f](a)); }
function toHeap(bytes) {
    if (!bytes || !bytes.length) { return 0; }
    var p = E._malloc(bytes.length);
    if (!p) { throw new Error('memory'); }
    E.HEAPU8.set(bytes, p);
    return p;
}
function blob(size) {
    if (!size) { return null; }
    var p = E._emu_blob(), out = E.HEAPU8.slice(p, p + size);
    E._emu_blob_free();
    return out;
}
async function ungz(d) {
    if (d[0] !== 0x1F || d[1] !== 0x8B || !self.DecompressionStream) { return d; }
    return new Uint8Array(await new Response(new Blob([d]).stream().pipeThrough(new DecompressionStream('gzip'))).arrayBuffer());
}

// A press shorter than one frame must not be lost on a slow device: it is kept until a frame has seen it.
function pad(m) { latch |= m.k; keys = m.k; latch2 |= m.k2; keys2 = m.k2; }
function mouse(m) { mx += m.dx || 0; my += m.dy || 0; if (m.b !== undefined) { clicked |= m.b; buttons = m.b; } }
function gameFps() { return E._emu_fps(); }
// Keys go in strict order. A key stays down for a few frames, or the program misses it; what was typed after it waits.
function press(nr, down) { later.push([nr, down]); }
function type() {
    while (later.length) {
        var nr = later[0][0];
        if (later[0][1]) {
            held[nr] = frames;
            E._emu_key(nr, 1);
        } else if (held[nr] !== undefined) {
            if (frames - held[nr] < 3) { return; }
            delete held[nr];
            E._emu_key(nr, 0);
        }
        later.shift();
    }
}
function step(show, rate, speed) {
    var k = keys | latch, ch = (k ^ soft) & ~65535;
    for (var b in SOFT) { if (ch & b) { press(SOFT[b], !!(k & b)); } }
    soft = k & ~65535;
    if (later.length) { type(); }
    var dx = Math.trunc(mx), dy = Math.trunc(my);
    mx -= dx;
    my -= dy;
    E._emu_mouse(dx, dy, buttons | clicked);
    clicked = 0;
    var n = E._emu_frame(k & 65535, (keys2 | latch2) & 65535, rate, speed, show ? 1 : 0);
    latch = latch2 = 0;
    if (n) { sound(E._emu_audio(), n); }
}
function draw() { show(0, E._emu_video(), E._emu_width(), E._emu_height()); }

// Disks the game has written to: a new time on the file.
function looked() {
    var hit = false;
    disks.forEach(function (d) {
        var t = +E.FS.stat(d.path).mtime;
        if (t !== stamp[d.path]) { stamp[d.path] = t; touched[d.name] = d.path; hit = true; }
    });
    return hit;
}
function news() { return { dirty: looked(), a: E._emu_aspect(), disk: E._emu_image_now(), disks: disks.length }; }

function put(path, bytes) {
    var p = toHeap(bytes), q = str(path), ok = E._emu_put(q, p, bytes.length);
    E._free(p);
    E._free(q);
    if (!ok) { throw new Error('memory'); }
}
function add(f, save) {
    var path = '/game/' + disks.length + '.' + f.ext;
    put(path, save && save[f.name] || f.data);
    disks.push({ name: f.name, path: path });
    stamp[path] = +E.FS.stat(path).mtime;
    if (save && save[f.name]) { touched[f.name] = path; }
    return path;
}
// Every game gets a clean computer: the engine is built again from the compiled file, in a tenth of a second.
async function fresh() {
    E = await EmuEngine({ print: function () {}, instantiateWasm: function (imports, done) { WebAssembly.instantiate(W, imports).then(function (i) { done(i); }); return {}; } });
}

var OPS = {
    init: async function (m) {
        conf = m.conf;
        want = conf.buffer_sec;
        attach(m.screens);
        var wasm = fetch(m.wasm).then(function (r) { if (!r.ok) { throw new Error('engine'); } return r.arrayBuffer(); });
        importScripts(m.js);
        W = await WebAssembly.compile(await wasm);
        return {};
    },
    // opt: {files: [{name, ext, data}], save: {name: data}, roms: {file name: data}, set: {engine option: value}}
    load: async function (m) {
        LOOP.halt();
        var o = m.opt, path = '';
        E = null;
        await fresh();
        disks = [];
        stamp = {};
        touched = {};
        for (var k in o.set) { E._emu_opt(str(k), str(o.set[k])); }
        for (var r in o.roms || {}) { put('/sys/' + r, o.roms[r]); }
        var list = (o.files || []).map(function (f) { return add(f, o.save); });
        if (list.length > 1) {
            path = '/game/set.m3u';
            put(path, new TextEncoder().encode(list.map(function (p, i) { return p.split('/').pop() + '|' + o.files[i].name.replace(/\|/g, ' '); }).join('\n') + '\n'));
        } else if (list.length) { path = list[0]; }
        if (E._emu_load(str(path)) < 0) { throw new Error('rom'); }
        keys = latch = keys2 = latch2 = frames = soft = mx = my = buttons = clicked = 0;
        held = {};
        later = [];
        speed = 1;
        return { kind: 'amiga', disks: disks.length };
    },
    setup: function (m) { for (var k in m.set) { E._emu_opt(str(k), str(m.set[k])); } return {}; },
    image: function (m) { E._emu_image(m.i); return { ok: E._emu_image_now() === m.i }; },
    disk: function (m) {
        var i = E._emu_image_add(str(add(m.file)));
        if (i < 0) { disks.pop(); }
        return { ok: i >= 0, i: i };
    },
    unload: function () { LOOP.halt(); E = null; disks = []; return {}; },
    reset: function () { E._emu_reset(); hush(); return {}; },
    picture: function () {
        var w = E._emu_width(), h = E._emu_height(), v = E._emu_video(), p = E.HEAPU8.slice(v, v + w * h * 4).buffer;
        return { w: w, h: h, video: p, $: [p] };
    },
    // Only the disks the game has changed, by name.
    save: function () {
        looked();
        var out = {}, n = 0;
        for (var name in touched) { out[name] = E.FS.readFile(touched[name]); n++; }
        return { data: n ? out : null, $: Object.keys(out).map(function (k) { return out[k].buffer; }) };
    },
    // The state is packed here, away from the page: the memory of the computer is mostly zeros.
    state: async function () {
        var n = E._emu_state_get(), d = blob(n), z = d && await gz(d);
        d = z || d;
        return { data: d, $: d ? [d.buffer] : [] };
    },
    putstate: async function (m) { var d = await ungz(m.data), p = toHeap(d), ok = !!E._emu_state_put(p, d.length); E._free(p); hush(); held = {}; later = []; return { ok: ok }; }
};

// ---- the game loop ----------------------------------------------------------------------------------------------------
// It lives here and not on the page: a busy page (ads, layout, saving) cannot stop the picture or the sound.
// A slow device skips drawing, not the game itself: the last frame of every batch is drawn, the others are only computed.

var conf = {}, screens = [], pens = [], out = null, outRate = 48000, beatAt = 0;
var on = false, frames = 0, acc = 0, last = 0, avg = 0, speed = 1, queued = 0, want = 0, rafId = 0, waitId = 0, dirtyNow = false;

function attach(list) {
    screens = list || [];
    pens = screens.map(function (c) { return c.getContext('2d', { alpha: false }); });
}
// at: address of an RGBA picture in the engine memory. No canvas here (an old browser): the page draws it itself.
function show(i, at, w, h) {
    if (!screens.length) {
        var copy = E.HEAPU8.slice(at, at + w * h * 4).buffer;
        self.postMessage({ ev: 'video', i: i, w: w, h: h, video: copy }, [copy]);
        return;
    }
    var c = screens[i];
    if (c.width !== w || c.height !== h) { c.width = w; c.height = h; }
    pens[i].putImageData(new ImageData(new Uint8ClampedArray(E.HEAPU8.buffer, at, w * h * 4), w, h), 0, 0);
}

function hush() { queued = 0; if (out) { out.postMessage(0); } }
function sound(at, n) {
    if (!n || !out || queued >= conf.max_sec * outRate) { return; }
    var chunk = E.HEAP16.slice(at >> 1, (at >> 1) + n * 2);
    queued += n;
    out.postMessage(chunk, [chunk.buffer]);
}
// The sound follows the picture: its rate moves a little depending on how much is waiting.
function rateNow() {
    if (speed !== 1) { return outRate; }
    var w = want * outRate;
    return outRate * (1 - Math.max(-1, Math.min(1, (queued - w) / w)) * conf.trim);
}
function connect(port, rate) {
    out = port;
    outRate = rate;
    port.onmessage = function (e) {
        queued = e.data[0];
        // The sound ran dry: this device needs a longer queue.
        if (e.data[1] && speed === 1) { want = Math.min(want * 1.25, conf.max_sec * 0.7); }
    };
    hush();
}

function plan() {
    if (self.requestAnimationFrame && screens.length) { rafId = self.requestAnimationFrame(tick); }
    // The browser may stop animation frames for a canvas it does not show; the game and the sound go on.
    waitId = setTimeout(tick, rafId ? 60 : 5);
}
function unplan() {
    if (rafId) { self.cancelAnimationFrame(rafId); }
    clearTimeout(waitId);
    rafId = 0;
}

function tick() {
    unplan();
    if (!on) { return; }
    plan();
    var now = performance.now(), dt = now - last, fps = gameFps(), due = dt / 1000 * fps * speed;
    last = now;
    if (dt < 60) { avg = avg ? avg + (dt - avg) * 0.05 : dt; }
    // The screen is almost as fast as the console (60 and 59.7): one game frame per screen frame, without a jerk every few seconds.
    // The count follows the average, and an early or late tick (up to half a frame) does not change it.
    var ideal = avg / 1000 * fps * speed, whole = Math.round(ideal), even = whole >= 1 && Math.abs(ideal - whole) < 0.012 * whole;
    acc = Math.min(acc + (even ? dt / avg * whole : due), conf.max_lag_sec * fps * speed);
    var n = Math.floor(even ? acc + 0.5 : acc);
    if (n < 1) { return; }
    acc -= n;
    try {
        var behind = n > Math.max(1, Math.ceil(speed));
        for (var i = 0; i < n; i++) {
            var end = i === n - 1 || performance.now() - now > conf.budget_ms;
            step(end ? (behind ? 2 : 1) : 0, rateNow(), speed);
            frames++;
            if (end) { if (i < n - 1) { acc = 0; } break; }
        }
        draw();
        beat(now);
    } catch (x) {
        on = false;
        unplan();
        self.postMessage({ ev: 'crash' });
    }
}
// News for the page, ten times a second at most.
function beat(now) {
    var b = news();
    dirtyNow = dirtyNow || b.dirty;
    if (!b.now && now - beatAt < 100) { return; }
    beatAt = now;
    b.ev = 'beat';
    b.dirty = dirtyNow;
    b.frames = frames;
    dirtyNow = false;
    self.postMessage(b);
}

var LOOP = {
    go: function () { if (!on) { on = true; last = performance.now(); acc = avg = 0; plan(); } return {}; },
    halt: function () { on = false; unplan(); hush(); return {}; },
    sound: function (m) { connect(m.port, m.rate); return {}; },
    speed: function (m) { speed = m.speed; hush(); return {}; }
};
async function gz(bytes) {
    if (!self.CompressionStream) { return null; }
    return new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(new CompressionStream('gzip'))).arrayBuffer());
}

self.onmessage = async function (e) {
    var m = e.data, r;
    if (m.op === 'pad') { pad(m); return; }
    if (m.op === 'key') { if (E) { press(m.nr, m.down); } return; }
    if (m.op === 'mouse') { if (E) { mouse(m); } return; }
    try { r = await (LOOP[m.op] || OPS[m.op])(m); } catch (x) {
        var known = x && KNOWN.test(x.message);
        self.postMessage({ id: m.id, error: known ? x.message : m.op === 'init' ? 'engine' : 'crash' });
        return;
    }
    var tr = r.$ || [];
    delete r.$;
    r.id = m.id;
    self.postMessage(r, tr);
};
