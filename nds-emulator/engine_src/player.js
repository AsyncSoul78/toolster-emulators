/*
 * Worker around the engine (emu.js + emu.wasm). GPL-3.0-or-later, source: see SOURCE.txt in this folder.
 * Request {id, op, ...} -> reply {id, ...} or {id, error}; {op: 'pad'} has no reply. News: {ev, ...}. Knows nothing about the page.
 */
'use strict';
var E = null, W = 256, H = 192, KNOWN = /^(engine|memory|rom|encrypted|dsi_only)$/;
var ERR = { '-1': 'rom', '-2': 'encrypted', '-3': 'dsi_only', '-4': 'memory' };
var keys = 0, latch = 0, penX = -1, penY = -1, tapX = -1, tapY = -1;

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

// A press or a tap shorter than one frame must not be lost on a slow device: it is kept until a frame has seen it.
function pad(m) {
    latch |= m.k;
    keys = m.k;
    penX = m.x;
    penY = m.y;
    if (m.x >= 0) { tapX = m.x; tapY = m.y; }
    if (E) { E._emu_blow(m.blow ? 1 : 0); }
}
function gameFps() { return E._emu_fps(); }
function step(show, rate, speed) {
    var n = E._emu_frame(keys | latch, penX >= 0 ? penX : tapX, penX >= 0 ? penY : tapY, rate, speed, show);
    latch = 0;
    tapX = tapY = -1;
    sound(E._emu_audio(), n);
}
function draw() { var v = E._emu_video(); show(0, v, W, H); show(1, v + W * H * 4, W, H); }
function news() { var off = !!E._emu_stopped(); return { dirty: !!E._emu_save_dirty(), off: off, now: off }; }

// Milliseconds spent on turning game code into WebAssembly.
function builtMs() { return new DataView(E.HEAPU8.buffer).getUint32(E._emu_jit_stats() + 20, true) / 1000; }

var OPS = {
    // Only for the ?fps address: the speed of the device in this thread; the game with and without compiled code.
    probe: function (m) { if (!self.emuProbe) { importScripts(m.js); } return self.emuProbe(); },
    jit: function (m) { E._emu_jit(m.on ? 1 : 0, 0, 1); return {}; },
    init: async function (m) {
        conf = m.conf;
        want = conf.buffer_sec;
        attach(m.screens);
        importScripts(m.js);
        // Streaming: the browser keeps the optimised code and the next visit starts at full speed.
        E = await new Promise(function (ok, no) {
            EmuEngine({ instantiateWasm: function (imports, done) {
                var whole = function () {
                    return fetch(m.wasm).then(function (r) { if (!r.ok) { throw new Error('engine'); } return r.arrayBuffer(); })
                        .then(function (b) { return WebAssembly.instantiate(b, imports); });
                };
                (WebAssembly.instantiateStreaming ? WebAssembly.instantiateStreaming(fetch(m.wasm), imports).catch(whole) : whole())
                    .then(function (r) { done(r.instance, r.module); }).catch(function () { no(new Error('engine')); });
                return {};
            } }).then(ok, no);
        });
        return {};
    },
    load: function (m) {
        LOOP.halt();
        E._emu_unload();
        var p = E._emu_alloc(m.rom.length);
        if (!p) { throw new Error('memory'); }
        E.HEAPU8.set(m.rom, p);
        var n = m.rom.length;
        m.rom = null;
        var sp = toHeap(m.save), r = E._emu_load(p, n, sp, m.save ? m.save.length : 0, m.lang);
        if (sp) { E._free(sp); }
        if (r < 1) { throw new Error(ERR[r] || 'rom'); }
        keys = latch = frames = 0;
        penX = penY = tapX = tapY = -1;
        speed = 1;
        return { title: E.UTF8ToString(E._emu_title()) };
    },
    unload: function () { LOOP.halt(); E._emu_unload(); return {}; },
    reset: function () { E._emu_reset(); hush(); return {}; },
    // Both screens, one under the other.
    picture: function () { var v = E._emu_video(), p = E.HEAPU8.slice(v, v + W * H * 8).buffer; return { w: W, h: H * 2, video: p, $: [p] }; },
    save: function () { var d = blob(E._emu_save_get()); return { data: d, $: d ? [d.buffer] : [] }; },
    // pack: ready for the store. The memory of the console is big, so it is squeezed here and not on the page.
    state: async function (m) {
        var d = blob(E._emu_state_get()), z = d && m.pack ? await gz(d) : null;
        return { data: z || d, gz: !!z, $: d ? [(z || d).buffer] : [] };
    },
    putsave: function (m) { var p = toHeap(m.data), ok = !!E._emu_save_put(p, m.data.length); E._free(p); hush(); return { ok: ok }; },
    putstate: function (m) { var p = toHeap(m.data), ok = !!E._emu_state_put(p, m.data.length); E._free(p); hush(); return { ok: ok }; },
    cheats: function (m) {
        E._emu_cheats_clear();
        return { lines: m.codes.map(function (c) {
            var p = toHeap(new TextEncoder().encode(c + '\0')), n = E._emu_cheat_add(p);
            E._free(p);
            return n;
        }) };
    }
};

// ---- the game loop ----------------------------------------------------------------------------------------------------
// It lives here and not on the page: a busy page (ads, layout, saving) cannot stop the picture or the sound.
// A slow device skips drawing, not the game itself: the last frame of every batch is drawn, the others are only computed.

var conf = {}, screens = [], pens = [], out = null, outRate = 48000, beatAt = 0;
var on = false, frames = 0, acc = 0, last = 0, avg = 0, speed = 1, queued = 0, want = 0, rafId = 0, waitId = 0, dirtyNow = false;
var drawn = 0, busy = 0;        // for the speed readout: pictures shown and milliseconds spent
// The same by parts: frames computed without a picture and with it, putting the picture on the screen, all calls of tick().
var cost = { plain: 0, plainMs: 0, full: 0, fullMs: 0, outMs: 0, ticks: 0 };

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
    cost.ticks++;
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
            var t0 = performance.now();
            step(end ? (behind ? 2 : 1) : 0, rateNow(), speed);
            t0 = performance.now() - t0;
            if (end) { cost.full++; cost.fullMs += t0; } else { cost.plain++; cost.plainMs += t0; }
            frames++;
            if (end) { if (i < n - 1) { acc = 0; } break; }
        }
        var t1 = performance.now();
        draw();
        drawn++;
        cost.outMs += performance.now() - t1;
        busy += performance.now() - now;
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
    b.drawn = drawn;
    b.busy = busy;
    b.cost = cost;
    b.built = builtMs();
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
