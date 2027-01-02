/*
 * Player frame around the engine. GPL-3.0-or-later, source: see SOURCE.txt in this folder.
 * Runs inside its own iframe (the engine needs threads, so only this frame is cross-origin isolated) and talks to the
 * page with postMessage: {tds: 1, cmd, id, ...} in, {tds: 1, ev, ...} or {tds: 1, id, ...} out.
 * The engine lives in a worker (worker.js) and draws into this frame's canvas; buttons go to it through shared memory.
 */
(function () {
    'use strict';
    var CFG = window.TDS_FRAME, box = document.getElementById('box'), canvas = null;
    var ac = null, node = null, gain = null, worker = null, mem = null, at = 0, started = false, running = false, view = null, volume = 1;
    // Offsets of the shared state (engine_src/emu_web.cpp, SharedState).
    var F = { buttons: 24, px: 28, py: 32, pd: 36, lx: 40, ly: 44, frames: 48, last: 56, avg: 60, fps: 64, rx: 332, ry: 336, ring: 340, ringN: 344, compiling: 368 }, RATE = 32728, FULL = 0x7fff;

    function post(m, tr) { m.tds = 1; parent.postMessage(m, location.origin, tr || []); }
    function fail(code, msg) { running = false; post({ ev: 'error', code: code, msg: msg ? String(msg).slice(0, 600) : '' }); }
    function set(k, v) { if (mem) { Atomics.store(new Int32Array(mem.buffer), (at + F[k]) >> 2, v | 0); } }

    function webgl2() {
        try { var g = new OffscreenCanvas(8, 8).getContext('webgl2'); if (!g) { return false; } var x = g.getExtension('WEBGL_lose_context'); if (x) { x.loseContext(); } return true; } catch (e) { return false; }
    }

    // ---- files -----------------------------------------------------------------------------------

    function bytes(file, from, n) { return file.slice(from, from + n).arrayBuffer().then(function (b) { return new DataView(b); }); }
    function sig(v, p, s) { if (p + s.length > v.byteLength) { return false; } for (var i = 0; i < s.length; i++) { if (v.getUint8(p + i) !== s.charCodeAt(i)) { return false; } } return true; }

    // The ZIP is read by its list of files, in pieces: a game of several gigabytes is not held in memory to look inside.
    function zipList(file) {
        var tail = Math.min(file.size, 66000);
        return bytes(file, file.size - tail, tail).then(function (v) {
            var e = tail - 22;
            while (e >= 0 && v.getUint32(e, true) !== 0x06054b50) { e--; }
            if (e < 0) { throw new Error('zip_broken'); }
            var n = v.getUint16(e + 10, true), size = v.getUint32(e + 12, true), from = v.getUint32(e + 16, true);
            if (from === 0xFFFFFFFF || from + size > file.size) { throw new Error('zip_broken'); }
            return bytes(file, from, size).then(function (d) {
                var out = [], p = 0;
                for (; n > 0; n--) {
                    if (p + 46 > d.byteLength || d.getUint32(p, true) !== 0x02014b50) { throw new Error('zip_broken'); }
                    var flags = d.getUint16(p + 8, true), nl = d.getUint16(p + 28, true);
                    var name = new TextDecoder(flags & 0x800 ? 'utf-8' : 'ibm866').decode(new Uint8Array(d.buffer, p + 46, nl)).replace(/\\/g, '/').replace(/^\/+/, '');
                    if (!/\/$/.test(name) && name.split('/').indexOf('..') < 0 && !/(^|\/)(__MACOSX\/|\.DS_Store$)/.test(name)) {
                        out.push({ name: name, locked: flags & 1, method: d.getUint16(p + 10, true), packed: d.getUint32(p + 20, true), size: d.getUint32(p + 24, true), at: d.getUint32(p + 42, true) });
                    }
                    p += 46 + nl + d.getUint16(p + 30, true) + d.getUint16(p + 32, true);
                }
                return out;
            });
        });
    }
    function zipRead(file, en) {
        if (en.locked) { return Promise.reject(new Error('zip_locked')); }
        if (en.method !== 0 && en.method !== 8) { return Promise.reject(new Error('zip_broken')); }
        return bytes(file, en.at, 30).then(function (h) {
            var from = en.at + 30 + h.getUint16(26, true) + h.getUint16(28, true), raw = file.slice(from, from + en.packed);
            return en.method === 0 ? raw : new Response(raw.stream().pipeThrough(new DecompressionStream('deflate-raw'))).blob();
        });
    }

    var GAME = /\.(3ds|cci|cxi|app|cia|3dsx|z3ds|zcci|zcxi|z3dsx)$/i;
    // {file} - one game file, or {boot, extra} - a program with its files, put on the memory card.
    function gather(file, name) {
        return bytes(file, 0, 4).then(function (v) {
            if (!(v.byteLength === 4 && v.getUint32(0, true) === 0x04034b50)) { return { file: file, name: name }; }
            return zipList(file).then(function (list) {
                var games = list.filter(function (e) { return GAME.test(e.name); });
                if (!games.length) { throw new Error(list.some(function (e) { return e.locked; }) ? 'zip_locked' : 'zip_empty'); }
                games.sort(function (a, b) { return /\.3dsx$/i.test(b.name) - /\.3dsx$/i.test(a.name) || a.name.split('/').length - b.name.split('/').length || b.size - a.size; });
                var g = games[0], rest = list.filter(function (e) { return e !== g && !/\.(3dsx|cia|3ds|cci)$/i.test(e.name); });
                if (!/\.3dsx$/i.test(g.name) || !rest.length) { return zipRead(file, g).then(function (b) { return { file: b, name: g.name.split('/').pop() }; }); }
                // "sdmc/3ds/Game/..." or "Game-1.0/3ds/Game/...": the card starts where the folder "3ds" lies.
                var m = /^(.*?)3ds\//i.exec(g.name), cut = m ? m[1] : '', all = [g].concat(rest).filter(function (e) { return e.name.indexOf(cut) === 0; }), extra = [];
                return all.reduce(function (p, e) {
                    return p.then(function () { return zipRead(file, e); }).then(function (b) { return b.arrayBuffer(); }).then(function (a) { extra.push({ name: e.name.slice(cut.length), data: new Uint8Array(a) }); });
                }, Promise.resolve()).then(function () { return { boot: g.name.slice(cut.length), extra: extra, name: g.name.split('/').pop() }; });
            });
        });
    }

    // A game partition: encrypted ones cannot be opened (no console keys here), and a console settings flag tells which they are.
    function checkNcch(file, from) {
        return bytes(file, from, 0x200).then(function (v) {
            if (!sig(v, 0x100, 'NCCH')) { throw new Error('rom'); }
            if (!(v.getUint8(0x18F) & 4)) { throw new Error('encrypted'); }
            return v;
        });
    }
    function align(n) { return Math.ceil(n / 64) * 64; }
    // What is inside, by content: the extension may be wrong, and ".3ds" is also a 3D model.
    function look(g) {
        var f = g.file;
        if (g.boot) { return Promise.resolve(g); }
        return bytes(f, 0, 0x200).then(function (v) {
            if (sig(v, 0, '3DSX') || sig(v, 0, 'Z3DS') || sig(v, 0, '\x7FELF')) { return g; }
            if (v.byteLength >= 6 && v.getUint16(0, true) === 0x4D4D && v.getUint32(2, true) <= f.size + 64) { throw new Error('model'); }
            if (sig(v, 0x100, 'NCSD')) { return checkNcch(f, v.getUint32(0x120, true) * 0x200).then(function () { return g; }); }
            if (sig(v, 0x100, 'NCCH')) { return checkNcch(f, 0).then(function () { return g; }); }
            if (v.byteLength >= 0x20 && v.getUint32(0, true) === 0x2020) {
                // An installable package: the game itself is its first part, and it can be started without installing.
                var at = align(0x2020) + align(v.getUint32(8, true)) + align(v.getUint32(12, true)) + align(v.getUint32(16, true));
                return checkNcch(f, at).then(function (h) {
                    return { file: f.slice(at, at + h.getUint32(0x104, true) * 0x200), name: g.name.replace(/\.\w+$/, '') + '.cxi' };
                }, function (e) { throw new Error(e.message === 'rom' ? 'encrypted' : e.message); });
            }
            throw new Error('rom');
        });
    }

    // ---- engine files: stored compressed (gzip under a neutral name), so no server setting is needed to send them small ----------

    function fetchPart(url, type, onbytes, plain) {
        return fetch(url).then(function (r) {
            if (!r.ok || !r.body) { throw new Error('engine'); }
            if (plain) { return r.blob(); }
            var count = new TransformStream({ transform: function (chunk, c) { onbytes(chunk.byteLength); c.enqueue(chunk); } });
            return new Response(r.body.pipeThrough(count).pipeThrough(new DecompressionStream('gzip')), { headers: { 'Content-Type': type } }).blob();
        }).then(function (b) { return new Blob([b], { type: type }); }).catch(function () { throw new Error('engine'); });
    }

    // ---- start ---------------------------------------------------------------------------------------

    function pickArgs(m) {
        var apple = /iPad|iPhone|Macintosh/.test(navigator.userAgent);
        var a = ['--lut=3', '--jit=' + (m.jit === undefined ? 1 : m.jit), '--opt=citra_resolution_factor=' + m.detail, '--opt=citra_language_value=' + m.lang];
        if (!apple) { a.push('--stream=batch'); }
        if (m.skip) { a.push('--max-links=2'); }
        return a.concat(m.args || []);
    }

    function load(m) {
        if (started) { fail('crash'); return; }
        started = true;
        var got = 0;
        ac = new AudioContext({ latencyHint: 'interactive' });
        ac.resume().catch(function () {});
        function progress(n) { got += n; post({ ev: 'progress', part: Math.min(1, got / CFG.bytes) }); }
        var files = Promise.all([fetchPart(CFG.js, 'text/javascript', progress), fetchPart(CFG.wasm, 'application/wasm', progress), fetchPart(CFG.worker, 'text/javascript', null, true), fetchPart(CFG.audio, 'text/javascript', null, true)]);
        files.catch(function () {});
        gather(m.file, m.name).then(look).then(function (g) {
            return files.then(function (r) { return r[2].text().then(function (src) { return [g, r, src]; }); });
        }).then(function (r) {
            var g = r[0], core = URL.createObjectURL(r[1][0]), wasm = URL.createObjectURL(r[1][1]), sound = URL.createObjectURL(r[1][3]);
            view = m.view;
            canvas = document.createElement('canvas');
            canvas.width = view.w;
            canvas.height = view.h;
            box.appendChild(canvas);
            volume = m.volume;
            worker = new Worker(URL.createObjectURL(new Blob([r[2].replace('__CORE__', core)], { type: 'text/javascript' })), { type: 'module' });
            worker.onmessage = function (e) { fromWorker(e.data, sound); };
            worker.onerror = function (e) { if (!running) { fail(/memory/i.test(e.message || '') ? 'memory' : 'engine', e.message); } else { fail('crash', e.message); } };
            var off = canvas.transferControlToOffscreen();
            var extra = g.extra || [], card = m.card || [];
            worker.postMessage({ cmd: 'boot', canvas: off, core: core, wasm: wasm, view: view, file: g.boot ? { name: g.name } : new File([g.file], g.name), boot: g.boot || '', extra: extra, card: card, args: pickArgs(m) }, [off]);
        }).catch(function (e) { var k = e && e.message; fail(/^(zip_\w+|rom|encrypted|model|engine)$/.test(k) ? k : /memory|allocation|array buffer/i.test(k) ? 'memory' : 'read', e); });
    }

    function fromWorker(m, sound) {
        if (m.id) { m.tds = 1; parent.postMessage(m, location.origin, m.data ? [m.data.buffer] : []); return; }
        if (m.type === 'ready') {
            mem = m.memory;
            at = m.state;
            running = true;
            post({ ev: 'running' });
            ac.audioWorklet.addModule(sound).then(function () {
                var b = new Int32Array(mem.buffer);
                node = new AudioWorkletNode(ac, 'gaemboy3ds-audio', { outputChannelCount: [2] });
                gain = ac.createGain();
                gain.gain.value = volume;
                node.connect(gain).connect(ac.destination);
                node.port.postMessage({ type: 'init', buffer: mem.buffer, state: at, srcRate: RATE, ringPtr: b[(at + F.ring) >> 2], ringFrames: b[(at + F.ringN) >> 2] });
            }).catch(function () { /* the game goes on without sound */ });
        }
        if (m.type === 'card') { post({ ev: 'card', files: m.files }, m.files.map(function (f) { return f.data.buffer; })); }
        if (m.type === 'keyboard') { post({ ev: 'keyboard', ask: m }); }
        if (m.type === 'note') { post({ ev: 'note', code: m.code, msg: m.msg }); }
        if (m.type === 'dead') {
            var t = m.msg || '', code = m.code;
            if (code === 'load') { code = /encrypted|decrypted/i.test(t) ? 'encrypted' : /GBA/i.test(t) ? 'gba_vc' : /WebGL/i.test(t) ? 'no_gpu' : 'rom'; }
            if (m.log) { console.warn('[3ds] ' + t + '\n' + m.log.join('\n')); }
            if (ac) { ac.suspend(); }
            if (code === 'off') { running = false; post({ ev: 'off' }); } else { fail(code, t); }
        }
    }

    // ---- commands --------------------------------------------------------------------------------------

    var OPS = {
        load: load,
        // k: buttons, x/y: circle pad, cx/cy: C-stick, all from -1 to 1, up is positive.
        pad: function (m) { set('buttons', m.keys); set('lx', m.x * FULL); set('ly', -m.y * FULL); set('rx', (m.cx || 0) * FULL); set('ry', -(m.cy || 0) * FULL); },
        // x, y: place on the touch screen from 0 to 1.
        pen: function (m) {
            if (m.on && view) {
                var b = view.bottom;
                set('px', ((b[0] + Math.min(0.999, Math.max(0.001, m.x)) * b[2]) / view.w * 2 - 1) * FULL);
                set('py', ((b[1] + Math.min(0.999, Math.max(0.001, m.y)) * b[3]) / view.h * 2 - 1) * FULL);
            }
            set('pd', m.on ? 1 : 0);
        },
        view: function (m) { view = m.view; worker.postMessage(m); },
        set: function (m) { volume = m.volume; if (gain) { gain.gain.setTargetAtTime(volume, ac.currentTime, 0.02); } worker.postMessage({ cmd: 'speed', v: m.speed }); },
        pause: function (m) { if (m.on) { OPS.pad({ keys: 0, x: 0, y: 0 }); set('pd', 0); ac.suspend(); } else { ac.resume(); } worker.postMessage(m); },
        wake: function () { if (ac && ac.state === 'suspended') { ac.resume().catch(function () {}); } },
        speedo: function (m) {
            var b = new Int32Array(mem.buffer), f = new Float32Array(mem.buffer);
            post({ id: m.id, frames: b[(at + F.frames) >> 2], ms: f[(at + F.avg) >> 2], last: f[(at + F.last) >> 2], compiling: b[(at + F.compiling) >> 2] });
        }
    };
    ['state', 'putstate', 'putcard', 'shot', 'cheats', 'text', 'log'].forEach(function (k) { OPS[k] = function (m) { worker.postMessage(m, m.data ? [m.data.buffer] : []); }; });

    window.addEventListener('message', function (e) {
        var m = e.data;
        if (e.origin !== location.origin || e.source !== parent || !m || m.tds !== 1 || !OPS[m.cmd]) { return; }
        if (m.cmd !== 'load' && !running) { if (m.id) { post({ id: m.id, fail: true }); } return; }
        try { OPS[m.cmd](m); } catch (x) { if (m.id) { post({ id: m.id, fail: true }); } fail('crash', x); }
    });
    document.addEventListener('visibilitychange', function () { if (worker) { worker.postMessage({ cmd: 'hidden', on: document.hidden }); } });

    post({ ev: 'ready', isolated: self.crossOriginIsolated === true && typeof SharedArrayBuffer === 'function', gpu: typeof OffscreenCanvas === 'function' && !!HTMLCanvasElement.prototype.transferControlToOffscreen && webgl2(), unpack: typeof DecompressionStream === 'function' });
})();
