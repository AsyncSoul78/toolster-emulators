/*
 * Worker around the engine (emu.js + emu.wasm). GPL-2.0-or-later, source: see SOURCE.txt in this folder.
 * Request {id, op, ...} -> reply {id, ...} or {id, error}. Knows nothing about the page.
 */
'use strict';
var E = null, cardSum = 0, watch = 0, mounted = false;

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

var OPS = {
    init: async function (m) {
        var wasm = fetch(m.wasm).then(function (r) { if (!r.ok) { throw new Error('engine'); } return r.arrayBuffer(); });
        importScripts(m.js);
        E = await EmuEngine({ wasmBinary: await wasm });
        ['/disc', '/sys', '/save'].forEach(function (d) { E.FS.mkdir(d); });
        return {};
    },
    // files: File objects, read from the disc on demand, never copied as a whole. main: which one to start.
    load: function (m) {
        E._emu_unload();
        unmount();
        E.FS.readdir('/sys').forEach(function (n) { if (n !== '.' && n !== '..') { E.FS.unlink('/sys/' + n); } });
        if (m.bios) { E.FS.writeFile('/sys/scph5501.bin', m.bios); }
        E.FS.mount(E.WORKERFS, { files: m.files }, '/disc');
        mounted = true;
        var path = E.stringToNewUTF8('/disc/' + m.main), sp = toHeap(m.save), r = E._emu_load(path, sp, m.save ? m.save.length : 0, m.bios ? 1 : 0);
        E._free(path);
        if (sp) { E._free(sp); }
        if (r < 1) { throw new Error('rom'); }
        cardSum = E._emu_save_sum();
        return { discs: E._emu_discs() };
    },
    unload: function () { E._emu_unload(); unmount(); return {}; },
    reset: function () { E._emu_reset(); return {}; },
    frame: function (m) {
        var t0 = performance.now(), parts = [], total = 0, i = 0;
        while (i < m.n) {
            i++;
            var last = i === m.n || performance.now() - t0 > m.budget;
            var n = E._emu_frame(m.keys, m.lx, m.ly, m.rx, m.ry, m.rate, m.speed, 1);
            if (n) { var a = E._emu_audio() >> 1; parts.push(E.HEAP16.slice(a, a + n * 2)); total += n * 2; }
            if (last) { break; }
        }
        var snd = null;
        if (total) {
            snd = new Int16Array(total);
            for (var k = 0, at = 0; k < parts.length; k++) { snd.set(parts[k], at); at += parts[k].length; }
        }
        // The card is looked at twice a second.
        var dirty = false;
        watch += i;
        if (watch >= 30) { watch = 0; var s = E._emu_save_sum(); dirty = s !== cardSum; cardSum = s; }
        var w = E._emu_width(), h = E._emu_height(), v = E._emu_video(), video = E.HEAPU8.slice(v, v + w * h * 4).buffer;
        return { ran: i, w: w, h: h, fps: E._emu_fps(), video: video, audio: snd && snd.buffer, dirty: dirty, rumble: E._emu_rumble(), $: snd ? [video, snd.buffer] : [video] };
    },
    save: function () { var d = blob(E._emu_save_get()); return { data: d, $: d ? [d.buffer] : [] }; },
    state: function () { var d = blob(E._emu_state_get()); return { data: d, $: d ? [d.buffer] : [] }; },
    putsave: function (m) { var p = toHeap(m.data), ok = !!E._emu_save_put(p, m.data.length); E._free(p); cardSum = E._emu_save_sum(); return { ok: ok }; },
    putstate: function (m) { var p = toHeap(m.data), ok = !!E._emu_state_put(p, m.data.length); E._free(p); return { ok: ok }; },
    // The game has to notice the open lid, so it runs for a while between the steps.
    disc: function (m) {
        var i;
        E._emu_tray(1);
        for (i = 0; i < 60; i++) { E._emu_frame(0, 0, 0, 0, 0, 44100, 1, 0); }
        var ok = !!E._emu_disc_set(m.index);
        for (i = 0; i < 30; i++) { E._emu_frame(0, 0, 0, 0, 0, 44100, 1, 0); }
        E._emu_tray(0);
        return { ok: ok, disc: E._emu_disc() };
    },
    cheats: function (m) {
        E._emu_cheats_clear();
        m.codes.forEach(function (c, i) { var p = E.stringToNewUTF8(c); E._emu_cheat_add(i, p); E._free(p); });
        return {};
    }
};

self.onmessage = async function (e) {
    var m = e.data, r;
    try { r = await OPS[m.op](m); } catch (x) {
        var known = x && /^(engine|memory|rom)$/.test(x.message);
        self.postMessage({ id: m.id, error: known ? x.message : m.op === 'init' ? 'engine' : 'crash' });
        return;
    }
    var tr = r.$ || [];
    delete r.$;
    r.id = m.id;
    self.postMessage(r, tr);
};
