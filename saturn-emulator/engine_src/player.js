/*
 * Worker around the engine (emu.js + emu.wasm). GPL-2.0-or-later, source: see SOURCE.txt in this folder.
 * Request {id, op, ...} -> reply {id, ...} or {id, error}; {op: 'pad'} has no reply. News: {ev, ...}. Knows nothing about the page.
 */
'use strict';
var E = null, cardSum = 0, watch = 0, mounted = false, KNOWN = /^(engine|memory|rom|not_saturn)$/;
var NONE = { k: 0, x: 0, y: 0, l: 0, r: 0 }, P = [NONE, NONE], G = { x: 0, y: 0, k: 0 }, latch = [0, 0], trigger = 0, roms = [];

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
function unmount() {
    if (mounted) { E.FS.unmount('/disc'); mounted = false; }
}

// Start programs lie here squeezed and without the empty tail (the console expects exactly 512 KB).
async function bootRom(i) {
    if (typeof roms[i] === 'string') {
        var r = await fetch(roms[i]);
        if (!r.ok) { throw new Error('engine'); }
        var b = new Uint8Array(await new Response(r.body.pipeThrough(new DecompressionStream('gzip'))).arrayBuffer()), full = new Uint8Array(524288).fill(255);
        full.set(b);
        roms[i] = full;
    }
    return roms[i];
}

// A press shorter than one frame must not be lost on a slow device: it is kept until a frame has seen it.
function pad(m) { P = m.p; latch[0] |= P[0].k; latch[1] |= P[1].k; G = m.gun; trigger |= G.k; }
function gameFps() { return E._emu_fps(); }
function step(show, rate, speed) {
    for (var i = 0; i < 2; i++) { E._emu_pad(i, P[i].k | latch[i], P[i].x, P[i].y, P[i].l, P[i].r); latch[i] = 0; }
    E._emu_gun(G.x, G.y, G.k | trigger);
    trigger = 0;
    var n = E._emu_frame(rate, speed, show ? 1 : 0);
    watch++;
    sound(E._emu_audio(), n);
}
// The console changes the picture size on the go; on the page it is always 4:3.
function draw() { show(0, E._emu_video(), E._emu_width(), E._emu_height()); }
function news() {
    // The card is looked at twice a second.
    var dirty = false;
    if (watch >= 30) { watch = 0; var s = E._emu_save_sum(); dirty = s !== cardSum; cardSum = s; }
    return { dirty: dirty };
}

var OPS = {
    init: async function (m) {
        conf = m.conf;
        want = conf.buffer_sec;
        attach(m.screens);
        var wasm = fetch(m.wasm).then(function (r) { if (!r.ok) { throw new Error('engine'); } return new Response(r.body.pipeThrough(new DecompressionStream('gzip'))).arrayBuffer(); });
        importScripts(m.js);
        E = await EmuEngine({ wasmBinary: await wasm });
        roms = m.boot;
        ['/disc', '/sys', '/save'].forEach(function (d) { E.FS.mkdir(d); });
        return {};
    },
    // files: File objects, read from the disc on demand, never copied as a whole. main: which one to start.
    // boot: number of our start program, bios: the visitor's own one instead. set: options of the core. ports: what is plugged in.
    load: async function (m) {
        LOOP.halt();
        E._emu_unload();
        unmount();
        var rom = m.bios || await bootRom(m.boot);
        ['sega_101.bin', 'mpr-17933.bin'].forEach(function (n) { E.FS.writeFile('/sys/' + n, rom); });
        for (var k in m.set) { var a = E.stringToNewUTF8('beetle_saturn_' + k), b = E.stringToNewUTF8(m.set[k]); E._emu_option(a, b); E._free(a); E._free(b); }
        m.ports.forEach(function (t, i) { E._emu_port(i, t); });
        E.FS.mount(E.WORKERFS, { files: m.files }, '/disc');
        mounted = true;
        var path = E.stringToNewUTF8('/disc/' + m.main), sp = toHeap(m.save), r = E._emu_load(path, sp, m.save ? m.save.length : 0);
        E._free(path);
        if (sp) { E._free(sp); }
        if (r < 1) { throw new Error(r === -2 ? 'not_saturn' : 'rom'); }
        cardSum = E._emu_save_sum();
        P = [NONE, NONE];
        G = { x: 0, y: 0, k: 0 };
        latch = [0, 0];
        trigger = frames = 0;
        speed = 1;
        // The start program shows nothing for about two seconds: pass them at full speed.
        if (!m.bios) { for (var i = 0; i < m.skip; i++) { E._emu_frame(44100, 1, 0); } }
        return { discs: E._emu_discs() };
    },
    port: function (m) { E._emu_port(m.port, m.type); return {}; },
    unload: function () { LOOP.halt(); E._emu_unload(); unmount(); return {}; },
    reset: function () { E._emu_reset(); hush(); return {}; },
    picture: function () {
        var w = E._emu_width(), h = E._emu_height(), v = E._emu_video(), p = E.HEAPU8.slice(v, v + w * h * 4).buffer;
        return { w: w, h: h, video: p, $: [p] };
    },
    save: function () { var d = blob(E._emu_save_get()); return { data: d, $: d ? [d.buffer] : [] }; },
    // pack: ready for the store. The memory of the console is big, so it is squeezed here and not on the page.
    state: async function (m) {
        var d = blob(E._emu_state_get()), z = d && m.pack ? await gz(d) : null;
        return { data: z || d, gz: !!z, $: d ? [(z || d).buffer] : [] };
    },
    putsave: function (m) { var p = toHeap(m.data), ok = !!E._emu_save_put(p, m.data.length); E._free(p); cardSum = E._emu_save_sum(); hush(); return { ok: ok }; },
    putstate: function (m) { var p = toHeap(m.data), ok = !!E._emu_state_put(p, m.data.length); E._free(p); hush(); return { ok: ok }; },
    // The game has to notice the open lid, so it runs for a while between the steps.
    disc: function (m) {
        var i;
        E._emu_tray(1);
        for (i = 0; i < 60; i++) { E._emu_frame(44100, 1, 0); }
        var ok = !!E._emu_disc_set(m.index);
        for (i = 0; i < 30; i++) { E._emu_frame(44100, 1, 0); }
        E._emu_tray(0);
        return { ok: ok, disc: E._emu_disc() };
    },
    cheats: function (m) {
        E._emu_cheats_clear();
        m.codes.forEach(function (c, i) { var p = E.stringToNewUTF8(c.replace(/\n/g, '+')); E._emu_cheat_add(i, p); E._free(p); });
        return {};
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
