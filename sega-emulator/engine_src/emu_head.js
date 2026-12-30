// Обёртка над emu.wasm: те же имена, что у движков, собранных emscripten (player.js о разнице не знает).
var EmuEngine = function (opt) {
    'use strict';
    var sizes = {};
    return WebAssembly.instantiate(opt.wasmBinary, { env: { emu_now: Date.now } }).then(function (r) {
        var x = r.instance.exports, E = {
            get HEAPU8() { return new Uint8Array(x.memory.buffer); },
            get HEAP16() { return new Int16Array(x.memory.buffer); },
            _malloc: function (n) { var p = x.emu_malloc(n); sizes[p] = n; return p; },
            _free: function (p) { if (p) { x.emu_free(p, sizes[p]); delete sizes[p]; } }
        };
        Object.keys(x).forEach(function (k) { if (/^emu_/.test(k) && !E['_' + k]) { E['_' + k] = x[k]; } });
        // Строка приходит адресом с нулём в конце, движку нужна длина.
        E._emu_cheat_add = function (p) { return x.emu_cheat_add(p, sizes[p] - 1); };
        return E;
    });
};
if (typeof module !== 'undefined') { module.exports = EmuEngine; }
