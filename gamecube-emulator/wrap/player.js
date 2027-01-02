/*
 * Player frame around the engine. GPL-2.0-or-later, source: see SOURCE.txt in this folder.
 * Runs inside its own iframe (the engine needs threads, so only this frame is cross-origin isolated) and talks to the
 * page with postMessage: {gc: 1, cmd, id, ...} in, {gc: 1, ev, ...} or {gc: 1, id, ...} out.
 * Three helpers: the core worker (emulation), the render worker (picture) and an audio worklet (sound). The page thread only passes input.
 */
(function () {
    'use strict';
    var CFG = window.GC_FRAME, O = { state: 148, fps: 152, speed: 160, frames: 192, abort: 212, jit: 232, more: 296, rumble: 680 };
    var canvas = document.getElementById('canvas'), core = null, draw = null, ac = null, gain = null, node = null;
    var mem = null, started = false, running = false, paused = false, ids = {}, nid = 0, timer = 0, pads = 1, motors = 0, last = null;

    function post(m, tr) { m.gc = 1; parent.postMessage(m, location.origin, tr || []); }
    function fail(code, msg) { clearInterval(timer); post({ ev: 'error', code: code, msg: msg ? String(msg).slice(0, 300) : '' }); }
    function cmd(text) { core.postMessage({ t: 'cmd', text: text }); }
    function ask(to, m, tr) { return new Promise(function (ok) { m.id = ++nid; ids[m.id] = ok; to.postMessage(m, tr || []); }); }
    function answer(m) { var f = ids[m.id]; delete ids[m.id]; if (f) { f(m); } }
    function coarse() { return matchMedia('(pointer: coarse)').matches; }
    // Safari crashes on the tail calls the translator links its blocks with.
    function safari() { return /iPhone|iPad|iPod/.test(navigator.userAgent) || (/Safari\//.test(navigator.userAgent) && !/Chrome|Chromium|Edg|Android/.test(navigator.userAgent)); }

    // ---- files -----------------------------------------------------------------------------------

    var GAME = /\.(iso|gcm|rvz|gcz|ciso|cso|wia|tgc|dol|elf)$/i;
    // A ZIP is read in pieces: a disc of 1.4 GB inside never lands in memory as a whole.
    function unzip(file) {
        var tail = Math.min(file.size, 65558);
        return file.slice(file.size - tail).arrayBuffer().then(function (a) {
            var v = new DataView(a), e = tail - 22;
            while (e >= 0 && v.getUint32(e, true) !== 0x06054b50) { e--; }
            if (e < 0) { throw new Error('zip_broken'); }
            var at = v.getUint32(e + 16, true), size = v.getUint32(e + 12, true), n = v.getUint16(e + 10, true);
            return file.slice(at, at + size).arrayBuffer().then(function (d) {
                var c = new DataView(d), p = 0, best = null, any = false;
                for (; n > 0 && p + 46 <= d.byteLength && c.getUint32(p, true) === 0x02014b50; n--) {
                    var nl = c.getUint16(p + 28, true), flags = c.getUint16(p + 8, true);
                    var f = { method: c.getUint16(p + 10, true), size: c.getUint32(p + 20, true), full: c.getUint32(p + 24, true), at: c.getUint32(p + 42, true), locked: flags & 1,
                        name: new TextDecoder(flags & 0x800 ? 'utf-8' : 'ibm866').decode(new Uint8Array(d, p + 46, nl)).replace(/^.*[\\/]/, '') };
                    p += 46 + nl + c.getUint16(p + 30, true) + c.getUint16(p + 32, true);
                    any = any || !!f.name;
                    if (GAME.test(f.name) && (!best || f.full > best.full)) { best = f; }
                }
                if (!best) { throw new Error(any ? 'zip_empty' : 'zip_broken'); }
                if (best.locked) { throw new Error('zip_locked'); }
                if (best.method !== 0 && best.method !== 8) { throw new Error('zip_broken'); }
                return file.slice(best.at, best.at + 30).arrayBuffer().then(function (h) {
                    var l = new DataView(h), from = best.at + 30 + l.getUint16(26, true) + l.getUint16(28, true), raw = file.slice(from, from + best.size);
                    if (best.method === 0) { return new File([raw], best.name); }
                    return new Response(raw.stream().pipeThrough(new DecompressionStream('deflate-raw'))).blob().then(function (b) { return new File([b], best.name); }, function () { throw new Error('zip_broken'); });
                });
            });
        });
    }
    // What the file really is: by its content, the extension is only a hint for plain programs.
    function open(file) {
        return file.slice(0, 128).arrayBuffer().catch(function () { throw new Error('read'); }).then(function (a) {
            if (a.byteLength < 64) { throw new Error('rom'); }
            var v = new DataView(a), m = v.getUint32(0), kind = '';
            if (m === 0x504B0304) { return unzip(file).then(open); }
            if (v.getUint32(0x1C) === 0xC2339F3D) { kind = 'iso'; }
            else if (v.getUint32(0x18) === 0x5D1C9EA3 || m === 0x57424653) { throw new Error('wii'); }
            else if (m === 0x52565A01 || m === 0x57494101) { if (a.byteLength > 0x4C && v.getUint32(0x48) === 2) { throw new Error('wii'); } kind = m === 0x52565A01 ? 'rvz' : 'wia'; }
            else if (m === 0x01C00BB1) { kind = 'gcz'; }
            else if (m === 0x4349534F) { kind = 'ciso'; }
            else if (m === 0xAE0F38A2) { kind = 'tgc'; }
            else if (m === 0x7F454C46) { kind = 'elf'; }
            else if (/\.dol$/i.test(file.name) && m >= 0x100 && m < file.size) { kind = 'dol'; }
            else { throw new Error('rom'); }
            return { file: file, name: 'game.' + kind };
        });
    }

    // Engine files are stored compressed (gzip under a neutral name), so no server setting is needed to send them small.
    function part(url, type, onbytes) {
        return fetch(url).then(function (r) {
            if (!r.ok || !r.body) { throw new Error('engine'); }
            var count = new TransformStream({ transform: function (chunk, c) { onbytes(chunk.byteLength); c.enqueue(chunk); } });
            return new Response(r.body.pipeThrough(count).pipeThrough(new DecompressionStream('gzip')), { headers: { 'Content-Type': type } }).blob();
        }).catch(function () { throw new Error('engine'); });
    }
    // One file with the scripts and the small system files: [length of the list][list as JSON][bodies].
    function unpack(blob) {
        return blob.arrayBuffer().then(function (a) {
            var n = new DataView(a).getUint32(0, true), list = JSON.parse(new TextDecoder().decode(new Uint8Array(a, 4, n))), at = 4 + n, out = { sys: [] };
            list.forEach(function (f) {
                var d = new Uint8Array(a, at, f.size);
                at += f.size;
                if (f.sys) { out.sys.push({ path: f.name, data: d.slice() }); } else { out[f.name] = d; }
            });
            return out;
        });
    }

    function script(parts) { return URL.createObjectURL(new Blob(parts, { type: 'text/javascript' })); }

    // ---- start ---------------------------------------------------------------------------------------

    function load(m) {
        if (started) { fail('crash'); return; }
        started = true;
        last = m;
        pads = m.pads || 1;
        ac = new AudioContext({ sampleRate: 48000, latencyHint: 'interactive' });
        ac.resume().catch(function () {});
        gain = ac.createGain();
        gain.gain.value = m.volume;
        gain.connect(ac.destination);
        var got = 0, game;
        function progress(n) { got += n; post({ ev: 'progress', part: Math.min(1, got / CFG.bytes) }); }
        open(m.file).then(function (g) {
            game = g;
            return Promise.all([part(CFG.kit, 'application/octet-stream', progress).then(unpack), part(CFG.js, 'text/javascript', progress), part(CFG.wasm, 'application/wasm', progress)]);
        }).then(function (r) {
            return Promise.all([start(r[0], r[1], URL.createObjectURL(r[2])), sound(r[0])]);
        }).then(function () {
            if (node) { node.port.postMessage({ buffer: mem.buffer, ring: mem.audio }); }
            if (m.card && m.card.length) { core.postMessage({ t: 'card', files: m.card }); }
            Atomics.store(mem.u32, (mem.at + O.jit) >> 2, safari() ? 2 : (CFG.jit || 0));
            ['backend WebGPU', 'cpu 6', 'dualcore ' + (m.dual ? 1 : 0), 'ir ' + (m.detail || 1), 'pads ' + pads, 'lang ' + (m.lang || 0), 'speed ' + m.speed].forEach(function (s) { cmd('set ' + s); });
            core.postMessage({ t: 'boot', file: game.file, name: game.name });
            watch();
        }).catch(function (e) {
            var c = e && e.message;
            fail(/^(zip_\w+|read|rom|wii|engine|memory|no_gpu)$/.test(c) ? c : /memory|allocat/i.test(c) ? 'memory' : 'read', c);
        });
    }

    function start(kit, js, wasm) {
        return new Promise(function (ok, no) {
            var small = coarse();
            core = new Worker(script([js, '\n', kit.core]), { name: 'gc-core' });
            core.onerror = function (e) { no(new Error(/memory/i.test(e.message) ? 'memory' : 'engine')); if (running) { fail('crash', e.message); } };
            core.onmessage = function (e) {
                var m = e.data;
                if (m.t === 'memory') {
                    mem = { buffer: m.buffer, at: m.shared, audio: m.audio, u32: new Uint32Array(m.buffer), f32: new Float32Array(m.buffer) };
                    draw = new Worker(script([kit.render]), { name: 'gc-render' });
                    draw.onmessage = function (e) {
                        var d = e.data;
                        if (d.t === 'ready') { ok(); } else if (d.t === 'nogpu') { no(new Error('no_gpu')); } else if (d.t === 'lost') { fail('gpu', d.s); } else if (d.t === 'log') { log(d.s); } else { answer(d); }
                    };
                    var off = canvas.transferControlToOffscreen();
                    draw.postMessage({ t: 'start', canvas: off, buffer: m.buffer, shared: m.shared }, [off]);
                } else if (m.t === 're') { answer(m); }
                else if (m.t === 'card') { post({ ev: 'card', files: m.files }); }
                else if (m.t === 'fatal') { no(new Error(/memory/i.test(m.s) ? 'memory' : 'engine')); fail(/memory/i.test(m.s) ? 'memory' : 'crash', m.s); }
                else if (m.t === 'notify') { if (m.kind === 'error') { fail(running ? 'crash' : 'rom', m.text); } else if (m.kind === 'alert') { log(m.text); } else if (m.kind === 'disc') { post({ ev: 'disc' }); } }
                else if (m.t === 'log') { log(m.s); }
            };
            core.postMessage({ t: 'init', wasm: wasm, sys: kit.sys, mem: small ? CFG.mem_phone : CFG.mem, grow: !small, verbose: !!CFG.verbose });
        });
    }
    function log(s) { if (CFG.verbose) { console.log('[gc] ' + s); } }

    function sound(kit) {
        // The game must not wait for sound: without the worklet it is silent, but runs.
        return ac.audioWorklet.addModule(script([kit.audio])).then(function () {
            node = new AudioWorkletNode(ac, 'gc-audio', { numberOfInputs: 0, outputChannelCount: [2] });
            node.connect(gain);
        }).catch(function () { node = null; });
    }

    // Chrome may leave a canvas drawn by a worker black until the frame itself is painted once more (seen on a narrow screen, 2027-01-02).
    // A change of opacity the eye cannot see is enough; it is repeated, because the moment the first picture lands is not known.
    var wakes = 0;
    function repaint() {
        clearInterval(wakes);
        var n = 0;
        wakes = setInterval(function () { canvas.style.opacity = n % 2 ? '' : '0.999'; if (++n >= 12) { clearInterval(wakes); } }, 150);
    }
    window.addEventListener('resize', repaint);
    document.addEventListener('visibilitychange', repaint);

    function stat(off) { return mem.f32[(mem.at + off) >> 2]; }
    function frames() { return Atomics.load(mem.u32, (mem.at + O.frames) >> 2); }
    function watch() {
        var t0 = performance.now(), n = 0;
        timer = setInterval(function () {
            if (!running) {
                if (frames() >= 2) { running = true; repaint(); post({ ev: 'running' }); } else if (performance.now() - t0 > CFG.boot_ms) { fail('rom'); }
                return;
            }
            var r = Atomics.load(mem.u32, (mem.at + O.rumble) >> 2);
            if (r !== motors) { motors = r; post({ ev: 'rumble', mask: r }); }
            if (!paused && ++n % 10 === 0) { post({ ev: 'stat', speed: stat(O.speed), fps: stat(O.fps), frames: frames() }); }
        }, 100);
    }

    // ---- commands --------------------------------------------------------------------------------------

    // Order of the buttons in the core: A B X Y Z Start L R, d-pad up down left right, stick up down left right, C up down left right, L R travel.
    function setPad(m) {
        var at = (mem.at + (m.n ? O.more + (m.n - 1) * 128 : 0)) >> 2, f = mem.f32, k = m.keys;
        for (var i = 0; i < 12; i++) { f[at + i] = k >> i & 1; }
        function axis(j, v) { f[at + j] = Math.max(0, v); f[at + j + 1] = Math.max(0, -v); }
        axis(12, m.y); axis(14, -m.x); axis(16, m.cy); axis(18, -m.cx);
        f[at + 20] = Math.max(m.l || 0, k >> 6 & 1);
        f[at + 21] = Math.max(m.r || 0, k >> 7 & 1);
    }
    function grab(w, h, type) { return ask(draw, { t: 'grab', w: w, h: h, type: type }).then(function (r) { return r.blob; }); }
    function dataUrl(b) { return new Promise(function (ok) { if (!b) { ok(''); return; } var r = new FileReader(); r.onload = function () { ok(r.result); }; r.onerror = function () { ok(''); }; r.readAsDataURL(b); }); }

    var OPS = {
        pad: function (m) { if (mem) { setPad(m); } },
        pads: function (m) { pads = m.count; if (mem) { cmd('set pads ' + pads); } },
        set: function (m) { if (gain) { gain.gain.setTargetAtTime(m.volume, ac.currentTime, 0.02); } if (mem && m.speed !== last.speed) { last.speed = m.speed; cmd('set speed ' + m.speed); } },
        pause: function (m) {
            if (!running || paused === m.on) { return; }
            paused = m.on;
            cmd(paused ? 'pause' : 'resume');
            if (paused) { for (var i = 0; i < 4; i++) { setPad({ n: i, keys: 0, x: 0, y: 0, cx: 0, cy: 0 }); } ac.suspend(); } else { ac.resume(); repaint(); }
        },
        wake: function () { if (ac && !paused) { ac.resume().catch(function () {}); } },
        state: function (m) {
            if (!running) { post({ id: m.id, data: null, thumb: '' }); return; }
            Promise.all([grab(240, 180, 'image/webp').then(dataUrl), ask(core, { t: 'save' })]).then(function (r) { post({ id: m.id, data: r[1].ok ? r[1].data : null, thumb: r[0] }, r[1].data ? [r[1].data.buffer] : []); });
        },
        putstate: function (m) { ask(core, { t: 'load', data: m.data }, [m.data.buffer]).then(function (r) { post({ id: m.id, ok: r.ok }); }); },
        card: function (m) { ask(core, { t: 'getcard' }).then(function (r) { post({ id: m.id, files: r.files }); }); },
        disc: function (m) { open(m.file).then(function (g) { core.postMessage({ t: 'disc', file: g.file, name: g.name }); post({ id: m.id, ok: true }); }, function (e) { post({ id: m.id, ok: false, code: e.message }); }); },
        shot: function (m) { grab().then(function (b) { post({ id: m.id, blob: b }); }); },
        load: load
    };
    window.addEventListener('message', function (e) {
        if (e.origin !== location.origin || e.source !== parent || !e.data || e.data.gc !== 1 || !OPS[e.data.cmd]) { return; }
        try { OPS[e.data.cmd](e.data); } catch (x) { if (e.data.id) { post({ id: e.data.id, fail: true }); } fail('crash', x); }
    });
    window.GC_DEBUG = { mem: function () { return mem; }, ask: function () { return ask(draw, { t: 'stats' }); }, cmd: cmd };

    // The adapter is asked for here once, so the page can say "no WebGPU" before a game is chosen.
    (navigator.gpu ? navigator.gpu.requestAdapter().catch(function () { return null; }) : Promise.resolve(null)).then(function (a) {
        post({ ev: 'ready', isolated: self.crossOriginIsolated === true && typeof SharedArrayBuffer === 'function', gpu: !!a, unpack: typeof DecompressionStream === 'function' && !!canvas.transferControlToOffscreen });
    });
})();
