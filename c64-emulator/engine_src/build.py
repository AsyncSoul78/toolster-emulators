# VirtualC64 core + emu_wrap.cpp -> emu.js + emu.wasm.   python build.py <virtualc64/VCCore> <emsdk>/upstream/emscripten <out>
# The core must already carry patches/core.patch (patch_core.py applies it). Needs Emscripten 3.1.74 and Python 3. Only changed files are compiled again.
import concurrent.futures as cf
import glob
import os
import subprocess
import sys

S, EM, OUT = (os.path.abspath(a).replace('\\', '/') for a in sys.argv[1:4])
W = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/')
BAT = '.bat' if os.name == 'nt' else ''
O = OUT + '/obj'
os.makedirs(O, exist_ok=True)
SKIP = ('Headless.cpp', '/Tests/', '_old_pfile')
F = ['-O3', '-fwasm-exceptions', '-DNDEBUG', '-D_USE_MATH_DEFINES', '-DRESID_INLINING=1', '-fno-strict-aliasing', '-w']
src = [f.replace('\\', '/') for e in ('cpp', 'cc', 'c') for f in glob.glob(S + '/**/*.' + e, recursive=True)]
src = [f for f in src if not any(x in f for x in SKIP)] + [W + '/emu_wrap.cpp']
inc = sorted({os.path.dirname(f.replace('\\', '/')) for f in glob.glob(S + '/**/CMakeLists.txt', recursive=True)} - {S + '/Tests/AudioCompare'})
open(O + '/inc.rsp', 'w').write('\n'.join('-I' + i for i in inc + [S + '/utlib/include', S + '/utlib/thirdparty', W]))
LIBS = ('/utlib/', '/rvlib/', '/resid/')                  # these do not include the headers we changed
HOT = max(os.path.getmtime(S + '/' + h) for h in ('corelib/Thread.h', 'vcconfig.h', 'Infrastructure/Emulator.h'))


def compile_one(f):
    o = O + '/' + f.replace(S, '').replace(W, '').strip('/').replace('/', '_') + '.o'
    need = os.path.getmtime(f) if any(x in f for x in LIBS) else max(os.path.getmtime(f), HOT)
    if os.path.exists(o) and os.path.getmtime(o) > need:
        return o, ''
    cc = [EM + '/emcc' + BAT] if f.endswith('.c') else [EM + '/em++' + BAT, '-std=c++20']
    r = subprocess.run([*cc, *F, '@' + O + '/inc.rsp', '-c', f, '-o', o], capture_output=True, text=True)
    return o, '' if r.returncode == 0 else f + '\n' + (r.stderr or r.stdout)[:1500]


with cf.ThreadPoolExecutor(min(16, os.cpu_count() or 4)) as ex:
    done = list(ex.map(compile_one, src))
bad = [e for _, e in done if e]
print('files', len(src), 'errors', len(bad))
if bad:
    sys.exit('\n\n'.join(bad[:4]))
open(O + '/objs.rsp', 'w').write('\n'.join(o for o, _ in done))
r = subprocess.run([EM + '/em++' + BAT, *F, '@' + O + '/objs.rsp', '-o', OUT + '/emu.js', '-sMODULARIZE', '-sEXPORT_NAME=EmuEngine', '-sENVIRONMENT=web,worker,node',
                    '-sALLOW_MEMORY_GROWTH', '-sINITIAL_MEMORY=67108864', '-sSTACK_SIZE=4194304', '-sFORCE_FILESYSTEM', '-sEXPORTED_FUNCTIONS=_malloc,_free',
                    '-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,FS', '-sINCOMING_MODULE_JS_API=wasmBinary,print,printErr'], capture_output=True, text=True)
print(r.stderr[-2000:])
sys.exit(r.returncode)
