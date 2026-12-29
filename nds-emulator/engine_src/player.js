/*
 * Worker around the engine (emu.js + emu.wasm). GPL-3.0-or-later, source: see SOURCE.txt in this folder.
 * Request {id, op, ...} -> reply {id, ...} or {id, error}. Knows nothing about the page.
 */
'use strict';
var E = null;
var FRAME = 256 * 192 * 2 * 4;
var ERR = { '-1': 'rom', '-2': 'encrypted', '-3': 'dsi_only', '-4': 'memory' };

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

var OPS = {
    init: async function (m) {
        var wasm = fetch(m.wasm).then(function (r) { if (!r.ok) { throw new Error('engine'); } return r.arrayBuffer(); });
        importScripts(m.js);
        E = await EmuEngine({ wasmBinary: await wasm });
        return {};
    },
    load: function (m) {
        E._emu_unload();
        var p = E._emu_alloc(m.rom.length);
        if (!p) { throw new Error('memory'); }
        E.HEAPU8.set(m.rom, p);
        var n = m.rom.length;
        m.rom = null;
        var sp = toHeap(m.save), r = E._emu_load(p, n, sp, m.save ? m.save.length : 0, m.lang);
        if (sp) { E._free(sp); }
        if (r < 1) { throw new Error(ERR[r] || 'rom'); }
        return { fps: E._emu_fps(), title: E.UTF8ToString(E._emu_title()) };
    },
    unload: function () { E._emu_unload(); return {}; },
    reset: function () { E._emu_reset(); return {}; },
    frame: function (m) {
        var t0 = performance.now(), parts = [], total = 0, i = 0;
        E._emu_blow(m.blow ? 1 : 0);
        while (i < m.n) {
            var n = E._emu_frame(m.keys, m.x, m.y, m.rate, m.speed);
            i++;
            if (n) { var a = E._emu_audio() >> 1; parts.push(E.HEAP16.slice(a, a + n * 2)); total += n * 2; }
            if (performance.now() - t0 > m.budget) { break; }
        }
        var snd = null;
        if (total) {
            snd = new Int16Array(total);
            for (var k = 0, at = 0; k < parts.length; k++) { snd.set(parts[k], at); at += parts[k].length; }
        }
        var v = E._emu_video(), video = E.HEAPU8.slice(v, v + FRAME).buffer;
        return { ran: i, video: video, audio: snd && snd.buffer, dirty: !!E._emu_save_dirty(), off: !!E._emu_stopped(), $: snd ? [video, snd.buffer] : [video] };
    },
    save: function () { var d = blob(E._emu_save_get()); return { data: d, $: d ? [d.buffer] : [] }; },
    state: function () { var d = blob(E._emu_state_get()); return { data: d, $: d ? [d.buffer] : [] }; },
    putsave: function (m) { var p = toHeap(m.data), ok = !!E._emu_save_put(p, m.data.length); E._free(p); return { ok: ok }; },
    putstate: function (m) { var p = toHeap(m.data), ok = !!E._emu_state_put(p, m.data.length); E._free(p); return { ok: ok }; },
    cheats: function (m) {
        E._emu_cheats_clear();
        return { lines: m.codes.map(function (c) {
            var p = toHeap(new TextEncoder().encode(c + '\0')), n = E._emu_cheat_add(p);
            E._free(p);
            return n;
        }) };
    }
};

self.onmessage = async function (e) {
    var m = e.data, r;
    try { r = await OPS[m.op](m); } catch (x) {
        var known = x && /^(engine|memory|rom|encrypted|dsi_only)$/.test(x.message);
        self.postMessage({ id: m.id, error: known ? x.message : m.op === 'init' ? 'engine' : 'crash' });
        return;
    }
    var tr = r.$ || [];
    delete r.$;
    r.id = m.id;
    self.postMessage(r, tr);
};
