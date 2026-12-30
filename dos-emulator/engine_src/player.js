/*
 * Worker around the engine (emu.js + emu.wasm), see SOURCE.txt in this folder.
 * Request {id, op, ...} -> reply {id, ...} or {id, error}; {op: 'pad' | 'key' | 'mouse'} have no reply. News: {ev, ...}. Knows nothing about the page.
 */
'use strict';
var E = null, KNOWN = /^(engine|rom|memory)$/;
var keys = 0, latch = 0, keys2 = 0, latch2 = 0, held = {}, later = [];
var code = null, disk = null, live = false, was = 0, idle = 0, saved = 0, padText = '';

function toHeap(bytes) {
    var p = E._malloc(bytes.length + 1);
    if (!p) { throw new Error('memory'); }
    E.HEAPU8.set(bytes, p);
    E.HEAPU8[p + bytes.length] = 0;
    return p;
}
function word(s) { return toHeap(new TextEncoder().encode(s)); }
function say(name) { return E.UTF8ToString(E['_emu_' + name]()); }
// DOS runs in a fiber: a call that waits for it returns garbage, the answer is always in emu_ret.
function ask(name) { E['_emu_' + name].apply(null, Array.prototype.slice.call(arguments, 1)); return E._emu_ret(); }
function blob(size) {
    if (!size) { return null; }
    var p = E._emu_blob(), out = E.HEAPU8.slice(p, p + size);
    E._emu_blob_free();
    return out;
}
function opts(o) { for (var k in o || {}) { var a = word(k), b = word(String(o[k])); E._emu_opt(a, b); E._free(a); E._free(b); } }
async function ungz(d) {
    if (d[0] !== 0x1F || d[1] !== 0x8B || !self.DecompressionStream) { return d; }
    return new Uint8Array(await new Response(new Blob([d]).stream().pipeThrough(new DecompressionStream('gzip'))).arrayBuffer());
}

// Every start is a fresh machine: nothing of the previous game is left in memory.
async function boot() {
    E = null;
    E = await EmuEngine({ print: function () {}, printErr: function () {}, instantiateWasm: function (imports, done) {
        WebAssembly.instantiate(code, imports).then(function (i) { done(i, code); }, function () { self.postMessage({ ev: 'crash' }); });
        return {};
    } });
}
async function start(run, o) {
    LOOP.halt();
    live = false;
    await boot();
    opts(conf.engine);
    opts(o);
    E.FS.mkdir('/game');
    E.FS.mkdir('/save');
    E.FS.writeFile('/game/' + disk.file, disk.rom, { canOwn: true });
    if (disk.save) { E.FS.writeFile('/save/' + disk.file.replace(/\.[^.]*$/, '') + '.pure.zip', disk.save); }
    var at = word('/game/' + disk.file), r = word(run || ''), res = ask('load', at, r);
    E._free(at);
    E._free(r);
    if (res < 0) { throw new Error('rom'); }
    keys = latch = keys2 = latch2 = frames = was = idle = 0;
    held = {};
    later = [];
    padText = '';
    speed = 1;
    saved = E._emu_save_time();
    live = true;
}

// A press shorter than one frame must not be lost on a slow device: it is kept until a frame has seen it.
function pad(m) { latch |= m.k; keys = m.k; latch2 |= m.k2; keys2 = m.k2; }
function gameFps() { return E._emu_fps(); }
// Keys go in strict order; a key stays down for two frames at least, or a game that polls the keyboard misses it.
function press(nr, down) { later.push([nr, down]); }
function type() {
    while (later.length) {
        var nr = later[0][0];
        if (later[0][1]) { held[nr] = frames; E._emu_key(nr, 1); } else {
            if (frames - held[nr] < 2) { return; }
            delete held[nr];
            E._emu_key(nr, 0);
        }
        later.shift();
    }
}
// A click shorter than a frame is stretched the same way.
var buttons = 0, clicked = 0, mx = 0, my = 0, ax = 0, ay = 0;
function mouse(m) { mx += m.dx || 0; my += m.dy || 0; if (m.x !== undefined) { ax = m.x; ay = m.y; } if (m.b !== undefined) { clicked |= m.b; buttons = m.b; } }
function step(show, rate, speed) {
    if (later.length) { type(); }
    var dx = Math.trunc(mx), dy = Math.trunc(my);
    mx -= dx;
    my -= dy;
    E._emu_mouse(dx, dy, ax, ay, buttons | clicked);
    clicked = 0;
    var n = ask('frame', keys | latch, keys2 | latch2, rate, speed, show ? 1 : 0);
    latch = latch2 = 0;
    if (n) { sound(E._emu_audio(), n); }
}
function draw() { var v = E._emu_video(), w = E._emu_width(), h = E._emu_height(); if (w && h) { show(0, v, w, h); } }
// Called on every tick, sent ten times a second; one-time news go at once (now). ended: the program has closed and DOS is back, for half a second at least.
function news() {
    var r = E._emu_running(), t = E._emu_save_time(), p = say('pad_text'), b = { a: E._emu_aspect(), run: r, cyc: E._emu_cycles() };
    if (r > 0) { was = 1; idle = 0; } else if (was && ++idle > 30) { was = 0; b.ended = b.now = true; }
    if (t !== saved) { saved = t; b.dirty = true; }
    if (p !== padText) { padText = p; b.pad = p.split('\n'); b.now = true; }
    return b;
}

var OPS = {
    init: async function (m) {
        conf = m.conf;
        want = conf.buffer_sec;
        attach(m.screens);
        var wasm = fetch(m.wasm).then(function (r) { if (!r.ok) { throw new Error('engine'); } return r.arrayBuffer(); });
        importScripts(m.js);
        code = await WebAssembly.compile(await wasm);
        return {};
    },
    // Put the disk in and look what is on it, nothing is started yet.
    open: async function (m) {
        disk = { rom: m.rom, file: m.file, save: m.save || null };
        await start('', m.opt);
        return { list: say('list'), auto: say('auto') };
    },
    run: async function (m) {
        if (m.save !== undefined) { disk.save = m.save; } else if (live) { disk.save = blob(ask('save_get')) || disk.save; }
        await start(m.run, m.opt);
        return { list: say('list') };
    },
    list: function () { return { list: say('list') }; },
    setup: function (m) { opts(m.opt); return {}; },
    image: function (m) { ask('image', m.n); return { list: say('list') }; },
    unload: function () { LOOP.halt(); live = false; E = null; disk = null; return {}; },
    picture: function () {
        var w = E._emu_width(), h = E._emu_height(), v = E._emu_video(), p = E.HEAPU8.slice(v, v + w * h * 4).buffer;
        return { w: w, h: h, a: E._emu_aspect(), video: p, $: [p] };
    },
    save: function () { var d = blob(ask('save_get')); if (d) { disk.save = d.slice(); } return { data: d, $: d ? [d.buffer] : [] }; },
    // The state is packed here, away from the page: DOS keeps megabytes of memory, most of them zeros.
    state: async function () {
        var d = blob(ask('state_get')), z = d && await gz(d);
        d = z || d;
        return { data: d, $: d ? [d.buffer] : [] };
    },
    // A state fits only a running program: right after the start DOS gets a few seconds of its own time to get there.
    putstate: async function (m) {
        var d = await ungz(m.data), n = 0;
        while (E._emu_running() < 1 && n++ < 700) { ask('frame', 0, 0, outRate, 1, 0); }
        var p = toHeap(d), ok = !!ask('state_put', p, d.length);
        E._free(p);
        hush();
        held = {};
        later = [];
        return { ok: ok };
    }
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
    if (m.op === 'key') { if (E && live) { press(m.nr, m.down); } return; }
    if (m.op === 'mouse') { if (E && live) { mouse(m); } return; }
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
