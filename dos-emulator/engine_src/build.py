# Сборка: python build.py [исходники dosbox-pure] [emscripten] [куда] ; параллельно, пересобирает только изменившееся.
import os, sys, io, re, glob, subprocess, concurrent.futures as cf, time
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
HERE = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/'); B = 'C:/tmp/toolster.net/dos-emulator-2026-12-30'
a = sys.argv[1:] + [None] * 3; S = a[0] or B + '/src/dosbox-pure'; EM = a[1] or 'C:/tmp/audio_players/build/emsdk/upstream/emscripten'; OUT = a[2] or B + '/build/out'
W = HERE; O = OUT + '_obj'; os.makedirs(O, exist_ok=True); os.makedirs(OUT, exist_ok=True)
src = [f.replace('\\', '/') for f in glob.glob(S + '/src/**/*.cpp', recursive=True)] + [S + '/keyb2joypad.cpp', W + '/emu_wrap.cpp', W + '/guarded_core.cpp']
F = ['-O3', '-DNDEBUG', '-D__LIBRETRO__', '-DSTATIC_LINKING', '-DDISABLE_DYNAREC=1', '-DC_UNALIGNED_MEMORY=1', '-D_FILE_OFFSET_BITS=64', '-std=gnu++17', '-msimd128', '-fno-strict-aliasing', '-fwrapv', '-w', '-ffile-prefix-map=' + S + '=', '-ffile-prefix-map=' + W + '=', '-I' + S + '/include', '-I' + S, '-I' + W] + os.environ.get('XF', '').split()
# Исключения нужны только процессору (сбой страницы памяти). В остальных файлах они порождают try вокруг каждой строки std::string, а такие функции волокно останавливать не может
THROWS = re.compile(r'/cpu/(core_\w+|cpu|paging)\.cpp$|/guarded_core\.cpp$')
heads = max(os.path.getmtime(f) for f in glob.glob(S + '/include/*.h'))
def cc(f):
    o = O + '/' + re.sub(r'\W', '_', f.replace(S, '').replace(W, 'w')) + '.o'
    if os.path.exists(o) and os.path.getmtime(o) > max(os.path.getmtime(f), heads) and W not in f: return o, None
    r = subprocess.run([EM + '/em++.bat', *F, *(['-fwasm-exceptions'] if THROWS.search(f) else ['-fno-exceptions', '-fignore-exceptions']), '-c', f, '-o', o], capture_output=True, text=True, encoding='utf-8', errors='replace')
    return o, None if r.returncode == 0 else f + '\n' + (r.stderr or r.stdout)[:1500]
t = time.time()
with cf.ThreadPoolExecutor(14) as ex: res = list(ex.map(cc, src))
bad = [e for _, e in res if e]; print('файлов', len(src), 'ошибок', len(bad), round(time.time() - t), 'с'); open(OUT + '_err.log', 'w', encoding='utf-8').write('\n\n'.join(bad))
if bad: print('\n'.join(b[:900] for b in bad[:5])); sys.exit(1)
open(O + '/objs.rsp', 'w').write('\n'.join(o for o, _ in res))
# Процессор и отрисовка волокно не останавливают никогда: без них разметка Asyncify в самых горячих местах не нужна
CALM = ['CPU_Core_*', 'Guarded_Run*', 'DoString*', 'CPU_Init*', 'CPU::*', 'PAGING_OnChangeCore*', '__cxa_*', 'demangling_*', 'std::*', 'bool std::*', 'CDROM_Interface_Image::GetCueString*', 'MEM_Init*', 'Value::SetValue*', 'DBP_AppendImage*', 'VGA_*Handler*', 'FPU_*', 'MIXER_*', 'DBOPL*', 'OPL*', 'RENDER_*', 'triangle*', 'voodoo_*']
open(O + '/calm.txt', 'w').write('\n'.join(CALM))
r = subprocess.run([EM + '/em++.bat', *F, '-fwasm-exceptions', '@' + O + '/objs.rsp', '-o', OUT + '/emu.js', '-sMODULARIZE', '-sEXPORT_NAME=EmuEngine', '-sENVIRONMENT=web,worker,node', '-sALLOW_MEMORY_GROWTH', '-sINITIAL_MEMORY=100663296', '-sMAXIMUM_MEMORY=1073741824', '-sSTACK_SIZE=1048576', '-sFORCE_FILESYSTEM', '-sASYNCIFY', '-sASYNCIFY_REMOVE=@' + O + '/calm.txt', '-sEXPORTED_FUNCTIONS=_malloc,_free', '-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,FS,UTF8ToString', '-sINCOMING_MODULE_JS_API=wasmBinary,instantiateWasm,print,printErr', *os.environ.get('XL', '').split()], capture_output=True, text=True, encoding='utf-8', errors='replace')
print(r.stderr[-3500:]); print({f: os.path.getsize(OUT + '/' + f) for f in os.listdir(OUT)}, round(time.time() - t), 'с'); sys.exit(r.returncode)
