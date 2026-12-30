# Сборка: python build.py [исходники fuse-libretro] [emscripten] [куда] ; параллельно, пересобирает только изменившееся.
import os, sys, io, re, subprocess, concurrent.futures as cf, time
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
HERE = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/'); B = 'C:/tmp/toolster.net/zx-emulator-2026-12-30'
a = sys.argv[1:] + [None] * 3; S = a[0] or B + '/src/fuse-libretro'; EM = a[1] or 'C:/tmp/audio_players/build/emsdk/upstream/emscripten'; OUT = a[2] or B + '/build/out'
W = HERE if os.path.exists(HERE + '/emu_wrap.cpp') else B + '/wrap'; O = OUT + '_obj'; os.makedirs(O, exist_ok=True); os.makedirs(OUT, exist_ok=True)
import shutil
for x, y in (('fuse', 'fuse'), ('libspectrum', 'libspectrum')): os.path.exists(S + f'/{x}/config.h') or shutil.copy(S + f'/src/config_{y}.h', S + f'/{x}/config.h')
mk = open(S + '/build/Makefile.common', encoding='utf-8').read().replace('\\\n', ' ')
inc = ['-I' + x.replace('$(CORE_DIR)', S) for x in re.findall(r'-I(\S+)', mk)]; src = [x.replace('$(CORE_DIR)', S) for x in re.findall(r'^SOURCES_C \+= (\S+)', mk, re.M)]
src = [f for f in src if os.path.exists(f) and not f.endswith('/src/libretro.c')] + [W + '/zx_glue.c', W + '/zx_roms.c', W + '/emu_wrap.cpp']
F = ['-O3', '-DNDEBUG', '-D__LIBRETRO__', '-DHAVE_CONFIG_H', '-DUSE_ZLIB', '-DGIT_VERSION="oss"', '-DPATH_MAX=4096', '-fno-strict-aliasing', '-fwrapv', '-w', '-ffile-prefix-map=' + S + '=', '-ffile-prefix-map=' + W + '='] + os.environ.get('XF', '').split()
def cc(f):
    o = O + '/' + re.sub(r'\W', '_', f.replace(S, '').replace(W, 'w')) + '.o'
    if os.path.exists(o) and os.path.getmtime(o) > os.path.getmtime(f) and W not in f: return o, None
    r = subprocess.run([EM + ('/em++.bat' if f.endswith('.cpp') else '/emcc.bat'), *F, *(['-std=c++17'] if f.endswith('.cpp') else ['-std=gnu11']), '-I' + S, '-I' + W, *inc, '-c', f, '-o', o], capture_output=True, text=True)
    return o, None if r.returncode == 0 else f + '\n' + (r.stderr or r.stdout)[:1500]
t = time.time()
with cf.ThreadPoolExecutor(14) as ex: res = list(ex.map(cc, src))
bad = [e for _, e in res if e]; print('файлов', len(src), 'ошибок', len(bad), round(time.time() - t), 'с'); open(OUT + '_err.log', 'w', encoding='utf-8').write('\n\n'.join(bad))
if bad: print('\n'.join(b[:700] for b in bad[:5])); sys.exit(1)
open(O + '/objs.rsp', 'w').write('\n'.join(o for o, _ in res))
r = subprocess.run([EM + '/em++.bat', *F, '@' + O + '/objs.rsp', '-o', OUT + '/emu.js', '-sMODULARIZE', '-sEXPORT_NAME=EmuEngine', '-sENVIRONMENT=web,worker,node', '-sALLOW_MEMORY_GROWTH', '-sINITIAL_MEMORY=33554432', '-sSTACK_SIZE=1048576', '-sFORCE_FILESYSTEM', '-sEXPORTED_FUNCTIONS=_malloc,_free', '-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,FS', '-sINCOMING_MODULE_JS_API=wasmBinary,print,printErr'], capture_output=True, text=True)
print(r.stderr[-2500:]); print({f: os.path.getsize(OUT + '/' + f) for f in os.listdir(OUT)}, round(time.time() - t), 'с'); sys.exit(r.returncode)
