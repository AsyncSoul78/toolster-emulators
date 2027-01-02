# Сборка: python build.py [исходники puae] [emscripten] [куда] ; параллельно, пересобирает изменившееся. XF, XL - добавочные флаги.
import os, sys, io, re, glob, subprocess, concurrent.futures as cf, time
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
W = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/'); B = 'C:/tmp/toolster.net/amiga-emulator-2027-01-02'
a = sys.argv[1:] + [None] * 3; S = a[0] or B + '/src/puae'; EM = a[1] or 'C:/tmp/audio_players/build/emsdk/upstream/emscripten'; OUT = a[2] or B + '/build/out'
O = OUT + '_obj'; os.makedirs(O, exist_ok=True); os.makedirs(OUT, exist_ok=True)
V = {'CORE_DIR': S, 'EMU': S + '/sources/src', 'LIBRETRO': S + '/libretro', 'DEPS_DIR': S + '/deps', 'RETRODEP': S + '/retrodep', 'LIBRETRO_COMM_DIR': S + '/libretro-common'}
mk = re.sub(r'^\s*#.*$', '', open(S + '/Makefile.common').read(), flags=re.M)   # список файлов - из Makefile самого ядра
src = list(dict.fromkeys(V[v] + p for v, p in re.findall(r'\$\((\w+)\)(/[\w./-]+\.c)\b', mk))) + [W + '/emu_wrap.cpp']
src = [f for f in src if not re.search(r'/threaddep/thread\.c', f)]
E_ = S + '/sources/src'
I = [E_, E_ + '/include', S, S + '/retrodep', S + '/deps/7zip', S + '/deps/libz', S + '/deps/libmpeg2/include', S + '/libretro', S + '/libretro-common/include', S + '/deps/libchdr/include', S + '/deps/zstd/lib', W]
F = ['-O3', '-DNDEBUG', '-D__LIBRETRO__', '-DHAVE_ZLIB', '-DHAVE_7ZIP', '-D_7ZIP_ST', '-DWITH_MPEG2', '-DWITH_CHD', '-DZSTD_DISABLE_ASM', '-DUSE_LIBRETRO_VFS', '-DHAVE_MEMALIGN', '-DHAVE_ASPRINTF', '-DINLINE=inline', '-DUAE', '-DGIT_VERSION=""',
     '-msimd128', '-fno-strict-aliasing', '-fwrapv', '-w', '-Wno-error=implicit-function-declaration', '-Wno-error=incompatible-function-pointer-types', '-Wno-error=int-conversion', '-sSUPPORT_LONGJMP=wasm', '-fwasm-exceptions', '-ffile-prefix-map=' + S + '=', '-ffile-prefix-map=' + W + '='] + ['-I' + i for i in I] + os.environ.get('XF', '').split()
heads = max(os.path.getmtime(f) for d in (E_ + '/include', S + '/retrodep', S + '/libretro', W) for f in glob.glob(d + '/**/*.h', recursive=True))
def cc(f):
    o = O + '/' + re.sub(r'\W', '_', f.replace(S, '').replace(W, 'w')) + '.o'
    if os.path.exists(o) and os.path.getmtime(o) > max(os.path.getmtime(f), heads): return o, None
    cpp = f.endswith('.cpp')
    r = subprocess.run([EM + ('/em++.bat' if cpp else '/emcc.bat'), *F, '-std=gnu++17' if cpp else '-std=gnu99', '-c', f, '-o', o], capture_output=True, text=True, encoding='utf-8', errors='replace')
    return o, None if r.returncode == 0 else f + '\n' + (r.stderr or r.stdout)[:1500]
t = time.time()
with cf.ThreadPoolExecutor(14) as ex: res = list(ex.map(cc, src))
bad = [e for _, e in res if e]; print('файлов', len(src), 'ошибок', len(bad), round(time.time() - t), 'с'); open(OUT + '_err.log', 'w', encoding='utf-8').write('\n\n'.join(bad))
if bad: print('\n'.join(b[:700] for b in bad[:6])); sys.exit(1)
open(O + '/objs.rsp', 'w').write('\n'.join(o for o, _ in res))
LINK = ['-O3'] if os.environ.get('REL') else ['-O1']   # REL=1 - выпуск: полная оптимизация при сборке файла, две минуты
r = subprocess.run([EM + '/em++.bat', *F, *LINK, '@' + O + '/objs.rsp', '-o', OUT + '/emu.js', '-sMODULARIZE', '-sEXPORT_NAME=EmuEngine', '-sENVIRONMENT=web,worker,node', '-sALLOW_MEMORY_GROWTH', '-sINITIAL_MEMORY=100663296', '-sMAXIMUM_MEMORY=1073741824', '-sSTACK_SIZE=1048576', '-sFORCE_FILESYSTEM', '-sEXPORTED_FUNCTIONS=_malloc,_free', '-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,FS,UTF8ToString', '-sINCOMING_MODULE_JS_API=wasmBinary,instantiateWasm,print,printErr', *os.environ.get('XL', '').split()], capture_output=True, text=True, encoding='utf-8', errors='replace')
print(r.stderr[-9000:]); print({f: os.path.getsize(OUT + '/' + f) for f in os.listdir(OUT)}, round(time.time() - t), 'с'); sys.exit(r.returncode)
