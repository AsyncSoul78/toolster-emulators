/*
 * Speed check of the device itself, loaded only by the ?fps address: the same small job in WebAssembly, in JavaScript and in memory.
 * Runs on the page and in the worker, so the two can be compared. GPL-3.0-or-later, source: see SOURCE.txt in this folder.
 */
'use strict';
self.emuProbe = (function () {
    function sleb(v) { var out = [], more = true; while (more) { var b = v & 127; v >>= 7; more = !((v === 0 && !(b & 64)) || (v === -1 && (b & 64))); out.push(more ? b | 128 : b); } return out; }
    function vec(a) { return [a.length].concat(a); }
    var MUL = 1664525, ADD = 1013904223, run = null;
    // (func (param i32) (result i32) (local i32)): x = x * MUL + ADD; x ^= x >>> 13; as many times as asked.
    function build() {
        var code = [1, 1, 0x7F, 0x03, 0x40, 0x20, 1, 0x41].concat(sleb(MUL), [0x6C, 0x41], sleb(ADD), [0x6A, 0x22, 1, 0x20, 1, 0x41, 13, 0x76, 0x73, 0x21, 1,
            0x20, 0, 0x41, 1, 0x6B, 0x22, 0, 0x0D, 0, 0x0B, 0x20, 1, 0x0B]);
        var bytes = [0, 0x61, 0x73, 0x6D, 1, 0, 0, 0, 1, 6, 1, 0x60, 1, 0x7F, 1, 0x7F, 3, 2, 1, 0, 7, 5, 1, 1, 0x74, 0, 0, 10].concat(vec([1].concat(vec(code))));
        return new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array(bytes))).exports.t;
    }
    function inJs(n) { var x = 0; do { x = (Math.imul(x, MUL) + ADD) | 0; x ^= x >>> 13; } while (--n); return x; }
    var table = null;
    function inMemory(n) { var at = 0; do { at = table[at]; } while (--n); return at; }
    function best(f, n) { var b = 1e9; for (var i = 0; i < 6; i++) { var t = performance.now(); f(n); b = Math.min(b, performance.now() - t); } return b; }
    return function () {
        run = run || build();
        if (!table) {   // one long random walk over 4 MB
            var size = 1 << 20, i, j, t;
            table = new Int32Array(size);
            for (i = 0; i < size; i++) { table[i] = i; }
            for (i = size - 1; i > 0; i--) { j = (Math.random() * i) | 0; t = table[i]; table[i] = table[j]; table[j] = t; }
        }
        return { same: run(1000) === inJs(1000), wasm: best(run, 5e6), js: best(inJs, 5e6), mem: best(inMemory, 3e5) };
    };
})();
