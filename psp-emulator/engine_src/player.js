/*
 * Player frame around the engine. GPL-3.0-or-later, source: see SOURCE.txt in this folder.
 * Runs inside its own iframe (the engine needs threads, so only this frame is cross-origin isolated) and talks to the
 * page with postMessage: {psp: 1, cmd, id, ...} in, {psp: 1, ev, ...} or {psp: 1, id, ...} out.
 */
(function () {
    'use strict';
    var CFG = window.PSP_FRAME, HOME = '/home/web_user/.config/ppsspp', GAMES = '/games', CARD = HOME + '/PSP/SAVEDATA', TMP = '/tls';
    var canvas = document.getElementById('canvas'), ac = null, started = false, paused = false, timer = 0, ids = {}, seenGame = false, cardSign = '';
    // SDL creates the context with its own attributes and drops preserveDrawingBuffer, so pictures of a still screen came out black.
    var realContext = canvas.getContext;
    canvas.getContext = function (type, attr) {
        return realContext.call(canvas, type, /^webgl/.test(type) ? Object.assign({}, attr, { preserveDrawingBuffer: true }) : attr);
    };

    function post(m, tr) { m.psp = 1; parent.postMessage(m, location.origin, tr || []); }
    function fail(code, msg) { post({ ev: 'error', code: code, msg: msg ? String(msg).slice(0, 300) : '' }); }

    // The page reads the gamepad and the keyboard itself and sends the result: SDL must not see them twice.
    try { navigator.getGamepads = function () { return []; }; } catch (e) { /* read-only */ }
    // The page makes this frame as large as the picture has real pixels and scales it back, so one CSS pixel is one real one.
    Object.defineProperty(window, 'devicePixelRatio', { configurable: true, get: function () { return 1; } });
    // The engine does not let its window outgrow the screen, and here the window is measured in real pixels.
    ['width', 'height', 'availWidth', 'availHeight'].forEach(function (k) { Object.defineProperty(screen, k, { configurable: true, get: function () { return 8192; } }); });
    // Full screen is the page's business.
    Element.prototype.requestFullscreen = function () { return Promise.reject(new TypeError('off')); };
    ['keydown', 'keyup', 'keypress'].forEach(function (t) { window.addEventListener(t, function (e) { e.stopImmediatePropagation(); }, true); });

    function webgl2() {
        try { var g = document.createElement('canvas').getContext('webgl2'); if (!g) { return false; } var x = g.getExtension('WEBGL_lose_context'); if (x) { x.loseContext(); } return true; } catch (e) { return false; }
    }

    // ---- files -----------------------------------------------------------------------------------

    function unzip(buf) {
        var b = new Uint8Array(buf), v = new DataView(buf), e = b.length - 22, out = [], jobs = [];
        while (e >= 0 && v.getUint32(e, true) !== 0x06054b50) { e--; }
        if (e < 0) { return Promise.reject(new Error('zip_broken')); }
        var p = v.getUint32(e + 16, true);
        for (var n = v.getUint16(e + 10, true); n > 0; n--) {
            if (p + 46 > b.length || v.getUint32(p, true) !== 0x02014b50) { return Promise.reject(new Error('zip_broken')); }
            var flags = v.getUint16(p + 8, true), method = v.getUint16(p + 10, true), size = v.getUint32(p + 20, true), nl = v.getUint16(p + 28, true), at = v.getUint32(p + 42, true);
            var name = new TextDecoder(flags & 0x800 ? 'utf-8' : 'ibm866').decode(b.subarray(p + 46, p + 46 + nl)).replace(/\\/g, '/');
            p += 46 + nl + v.getUint16(p + 30, true) + v.getUint16(p + 32, true);
            if (/\/$/.test(name) || name.split('/').indexOf('..') >= 0 || /^__MACOSX\//.test(name)) { continue; }
            if (flags & 1) { return Promise.reject(new Error('zip_locked')); }
            if (method !== 0 && method !== 8) { return Promise.reject(new Error('zip_broken')); }
            var from = at + 30 + v.getUint16(at + 26, true) + v.getUint16(at + 28, true), raw = b.subarray(from, from + size);
            jobs.push([name.replace(/^\/+/, ''), method, raw]);
        }
        return jobs.reduce(function (chain, j) {
            return chain.then(function () {
                if (j[1] === 0) { return j[2].slice(); }
                return new Response(new Blob([j[2]]).stream().pipeThrough(new DecompressionStream('deflate-raw'))).arrayBuffer().then(function (a) { return new Uint8Array(a); });
            }).then(function (d) {
                // Homebrew is often packed as a whole memory stick (PSP/GAME/Name/EBOOT.PBP), and the engine does not start a game from such a path.
                out.push({ name: j[0].replace(/^(?:.*\/)?PSP\/GAME\//i, ''), data: d });
            });
        }, Promise.resolve()).then(function () { return out; });
    }

    // What to start: the shallowest EBOOT.PBP, then a disc image, then a plain program.
    function pickBoot(names) {
        function best(re) {
            return names.filter(function (n) { return re.test(n); }).sort(function (a, b) { return a.split('/').length - b.split('/').length || a.length - b.length; })[0];
        }
        return best(/(^|\/)eboot\.pbp$/i) || best(/\.(iso|cso|chd|pbp)$/i) || best(/\.elf$/i);
    }

    function gather(file) {
        return file.slice(0, 4).arrayBuffer().then(function (h) {
            var b = new Uint8Array(h);
            if (b[0] === 0x50 && b[1] === 0x4B && b[2] === 3 && b[3] === 4) { return file.arrayBuffer().then(unzip).then(function (l) { l.zip = true; return l; }); }
            return file.arrayBuffer().then(function (a) { return [{ name: file.name, data: new Uint8Array(a) }]; });
        });
    }

    // Engine files are stored compressed (gzip under a neutral name), so no server setting is needed to send them small.
    function fetchPart(url, type, onbytes) {
        return fetch(url).then(function (r) {
            if (!r.ok || !r.body) { throw new Error('engine'); }
            var count = new TransformStream({ transform: function (chunk, c) { onbytes(chunk.byteLength); c.enqueue(chunk); } });
            return new Response(r.body.pipeThrough(count).pipeThrough(new DecompressionStream('gzip')), { headers: { 'Content-Type': type } }).blob();
        }).then(function (b) { return URL.createObjectURL(b); }).catch(function () { throw new Error('engine'); });
    }

    // ---- memory stick ------------------------------------------------------------------------------

    function walk(dir, visit) {
        var list;
        try { list = FS.readdir(dir); } catch (e) { return; }
        list.forEach(function (n) {
            if (n === '.' || n === '..') { return; }
            var f = dir + '/' + n, st = FS.stat(f);
            if (FS.isDir(st.mode)) { walk(f, visit); } else { visit(f, st); }
        });
    }
    function put(path, data) { FS.mkdirTree(path.slice(0, path.lastIndexOf('/'))); FS.writeFile(path, data); }
    function readCard() {
        var out = [];
        walk(CARD, function (f) { out.push({ path: f.slice(CARD.length + 1), data: FS.readFile(f) }); });
        return out;
    }
    // Nothing changed since the last look - the page is not disturbed.
    function watchCard() {
        var s = '';
        walk(CARD, function (f, st) { s += f + ':' + st.size + ':' + (+st.mtime) + ';'; });
        if (s === cardSign) { return; }
        cardSign = s;
        post({ ev: 'card', files: readCard() });
    }

    function ini(o) {
        return '[General]\nFirstRun = False\nCheckForNewVersion = False\nCurrentDirectory = ' + GAMES + '\nForceLagSync2 = True\nIgnoreBadMemAccess = True\nEnableStateUndo = False\n' +
            '[CPU]\nFastMemoryAccess = True\n[Graphics]\nFullScreen = False\nDisplayRefreshRate = 60\nVerticalSync = True\nInternalResolution = ' + o.detail + '\niShowStatusFlags = 0\n' +
            // A phone that cannot keep up skips pictures, not the game itself.
            (o.skip ? 'FrameSkip = 2\nAutoFrameSkip = True\n' : '') +
            '[Sound]\nEnable = True\nAudioBufferSize = 1024\nFillAudioGaps = True\nGameVolume = ' + o.volume + '\n[Control]\nShowTouchControls = False\n' +
            '[SystemParam]\nNickName = Player\nPSPModel = 1\niLanguage = ' + o.lang + '\nLanguage = ' + o.lang + '\nButtonPreference = 1\n';
    }

    // ---- start ---------------------------------------------------------------------------------------

    function load(m) {
        if (started) { fail('crash'); return; }
        started = true;
        var list, boot, got = 0;
        ac = new AudioContext({ latencyHint: 'interactive' });
        ac.resume().catch(function () {});
        function progress(n) { got += n; post({ ev: 'progress', part: Math.min(1, got / CFG.bytes) }); }
        Promise.all([
            gather(m.file).catch(function (e) { throw new Error(/^zip_/.test(e.message) ? e.message : 'read'); }),
            fetchPart(CFG.wasm, 'application/wasm', progress),
            fetchPart(CFG.data, 'application/octet-stream', progress),
            fetchPart(CFG.js, 'text/javascript', progress)
        ]).then(function (r) {
            list = r[0];
            boot = pickBoot(list.map(function (f) { return f.name; }));
            if (!boot) { throw new Error(list.zip ? 'zip_empty' : 'rom'); }
            var urls = { wasm: r[1], data: r[2], js: r[3] };
            window.Module = {
                canvas: canvas, SDL2: { audioContext: ac }, arguments: ['--windowed', GAMES + '/' + boot],
                webglContextAttributes: { powerPreference: 'high-performance', alpha: false, antialias: false, depth: true, stencil: true, preserveDrawingBuffer: true },
                locateFile: function (f) { return /\.wasm$/.test(f) ? urls.wasm : /\.data$/.test(f) ? urls.data : f; },
                print: function () {}, printErr: function () {}, setStatus: function () {},
                preRun: [function () {
                    ENV.SDL_EMSCRIPTEN_KEYBOARD_ELEMENT = '#canvas';
                    try {
                        put(HOME + '/PSP/SYSTEM/ppsspp.ini', ini(m));
                        FS.mkdirTree(CARD);
                        FS.mkdirTree(TMP);
                        (m.card || []).forEach(function (f) { if (f.path.split('/').indexOf('..') < 0) { put(CARD + '/' + f.path, f.data); } });
                        list.forEach(function (f) { var p = GAMES + '/' + f.name; FS.mkdirTree(p.slice(0, p.lastIndexOf('/'))); FS.writeFile(p, f.data, { canOwn: true }); });
                    } catch (e) { fail('memory', e); throw e; }
                    list = null;
                }],
                onRuntimeInitialized: function () { watch(); },
                onAbort: function (why) { fail(/memory/i.test(String(why)) ? 'memory' : 'crash', why); },
                tlsAnswer: answer
            };
            var s = document.createElement('script');
            s.src = urls.js;
            s.onerror = function () { fail('engine'); };
            document.body.appendChild(s);
        }).catch(function (e) { fail(/^(zip_\w+|read|rom|engine|memory)$/.test(e.message) ? e.message : /memory|allocation|array buffer/i.test(e.message) ? 'memory' : 'read', e); });
    }

    // Engine states: 0 menu, 1 pause menu, 2 in game, 3 exit, 4 exception.
    function watch() {
        var t0 = performance.now(), n = 0;
        timer = setInterval(function () {
            var st = Module._tls_state();
            if (st === 2 && !seenGame) { seenGame = true; if (m0) { apply(m0); } watchCard(); post({ ev: 'running' }); return; }
            if (seenGame && !paused && st !== 2) { clearInterval(timer); watchCard(); post({ ev: st === 4 ? 'error' : 'off', code: 'crash' }); return; }
            if (!seenGame && performance.now() - t0 > CFG.boot_ms) { clearInterval(timer); fail('rom'); return; }
            if (seenGame && ++n % 8 === 0) { watchCard(); }
        }, 250);
    }

    // ---- commands --------------------------------------------------------------------------------------

    var m0 = null;            // speed and volume asked for before the game appeared
    function apply(m) {
        if (!window.Module || !Module._tls_speed) { m0 = m; return; }
        Module._tls_speed(m.speed);
        Module._tls_volume(Math.round(m.volume));
    }
    function answer(id, ok) {
        var f = ids[id];
        delete ids[id];
        if (f) { f(!!ok); }
    }
    // A save state is made between two frames, so a paused engine has to run for a moment. fn gives a Promise.
    // Several requests may overlap: the engine goes back to sleep after the last one.
    var busy = 0;
    function awake(fn) {
        if (paused && !busy) { Module._tls_pause(0); }
        busy++;
        function back(r) { busy--; if (paused && !busy) { Module._tls_pause(1); } return r; }
        return fn().then(back, function (e) { back(); throw e; });
    }
    function between(fn) {
        return new Promise(function (resolve) {
            var id = answer.n = (answer.n || 0) + 1;
            ids[id] = resolve;
            if (!fn(id)) { answer(id, 0); }
        });
    }
    // The browser clears the WebGL picture after showing it, so a copy may come out black: look again a little later.
    function grab(w, h) {
        return new Promise(function (resolve) {
            var c = document.createElement('canvas'), x = c.getContext('2d', { willReadFrequently: true }), n = 0;
            c.width = w;
            c.height = h;
            (function look() {
                x.drawImage(canvas, 0, 0, w, h);
                var d = x.getImageData(0, 0, w, h).data, lit = false;
                for (var i = 0; i < d.length && !lit; i += 4) { lit = d[i] + d[i + 1] + d[i + 2] > 12; }
                if (lit || ++n > 20) { resolve(c); } else { setTimeout(look, 7); }
            })();
        });
    }
    function call(name, path, id) { return Module.ccall(name, 'number', ['string', 'number'], [path, id]); }
    var OPS = {
        pad: function (m) { if (seenGame && !paused) { Module._tls_pad(m.keys, m.x, m.y); } },
        set: function (m) { apply(m); },
        pause: function (m) {
            if (!seenGame || paused === m.on) { return; }
            paused = m.on;
            if (paused) { Module._tls_pad(0, 0, 0); if (!busy) { Module._tls_pause(1); } ac.suspend(); watchCard(); } else { if (!busy) { Module._tls_pause(0); } ac.resume(); }
        },
        wake: function () { if (ac && !paused) { ac.resume().catch(function () {}); } },
        state: function (m) {
            if (!seenGame) { post({ id: m.id, data: null }); return; }
            awake(function () {
                return Promise.all([grab(240, 136), between(function (id) { return call('tls_save', TMP + '/s.ppst', id); })]);
            }).then(function (r) {
                var d = null;
                if (r[1]) { try { d = FS.readFile(TMP + '/s.ppst'); FS.unlink(TMP + '/s.ppst'); } catch (e) { d = null; } }
                post({ id: m.id, data: d, thumb: r[0].toDataURL('image/webp', 0.85) }, d ? [d.buffer] : []);
            });
        },
        putstate: function (m) {
            FS.writeFile(TMP + '/l.ppst', m.data);
            awake(function () {
                return between(function (id) { return call('tls_load', TMP + '/l.ppst', id); }).then(function (ok) { return grab(60, 34).then(function () { return ok; }); });
            }).then(function (ok) { post({ id: m.id, ok: ok }); });
        },
        card: function (m) { post({ id: m.id, files: seenGame ? readCard() : [] }); },
        putcard: function (m) { m.files.forEach(function (f) { put(CARD + '/' + f.path, f.data); }); watchCard(); post({ id: m.id, ok: true }); },
        shot: function (m) { awake(function () { return grab(canvas.width, canvas.height); }).then(function (c) { c.toBlob(function (b) { post({ id: m.id, blob: b }); }); }); },
        load: load
    };

    window.addEventListener('message', function (e) {
        if (e.origin !== location.origin || e.source !== parent || !e.data || e.data.psp !== 1 || !OPS[e.data.cmd]) { return; }
        try { OPS[e.data.cmd](e.data); } catch (x) { if (e.data.id) { post({ id: e.data.id, fail: true }); } fail('crash', x); }
    });
    window.addEventListener('error', function (e) { if (started) { fail(/memory/i.test(e.message) ? 'memory' : 'crash', e.message); } });
    window.addEventListener('unhandledrejection', function (e) { if (started) { fail(/memory/i.test(String(e.reason)) ? 'memory' : 'crash', e.reason); } });
    canvas.addEventListener('webglcontextlost', function (e) { e.preventDefault(); fail('gpu'); });

    post({ ev: 'ready', isolated: self.crossOriginIsolated === true && typeof SharedArrayBuffer === 'function', gpu: webgl2(), unpack: typeof DecompressionStream === 'function' });
})();
