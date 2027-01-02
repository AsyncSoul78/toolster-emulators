# Собрать файлы рамки: python pack.py [папка вывода]. По умолчанию - test/engine (стенд); на страницу - instruments/gamecube_emulator/vendor/engine.
# core-js.bin, core-wasm.bin - ядро; core-kit.bin - потоки (ядро, рисование, звук) и служебные файлы (шрифты, настройки игр); player.js - рамка.
import gzip, io, json, os, re, shutil, struct, sys
W = os.path.dirname(os.path.abspath(__file__)); G = W + '/port'; SYS = W + '/dolphin/Data/Sys'
out = sys.argv[1] if len(sys.argv) > 1 else W + '/out'
CORE = os.environ.get('CORE', G + '/web')
os.makedirs(out, exist_ok=True)
rd = lambda p: open(p, encoding='utf8').read()
plain = lambda s: re.sub(r'^export ', '', re.sub(r'^import .*\n', '', s, flags=re.M), flags=re.M)
shared = plain(rd(G + '/web/shared.js')); names = re.findall(r'(\b[A-Z][A-Z_0-9]+) = ', shared)
render = '"use strict";\nconst S = (() => {\n' + shared + '\nreturn { ' + ', '.join(names) + ' };\n})();\n' + plain(rd(G + '/web/shaders.js')) + plain(rd(G + '/web/gpu.js')) + rd(W + '/wrap/render_worker.js')
files = [('core', rd(W + '/wrap/core_worker.js').encode(), 0), ('render', render.encode(), 0), ('audio', rd(G + '/audio/audio-worklet.js').encode(), 0)]
for f in ('font_western.bin', 'font_japanese.bin', 'font-licenses.txt'): files.append(('GC/' + f, open(SYS + '/GC/' + f, 'rb').read(), 1))
# Настройки совместимости по играм: только то, что меняет работу ядра. Коды (взломы, чужие правки игр) не берём.
KEEP = {'Core', 'DSP', 'Video_Settings', 'Video_Hacks'}; n = 0
for f in sorted(os.listdir(SYS + '/GameSettings')):
    if not re.match(r'^[GDP][A-Z0-9]{1,5}\.ini$', f) : continue
    sec, body = None, []
    for l in open(SYS + '/GameSettings/' + f, encoding='utf8', errors='replace'):
        l = l.split('#')[0].strip()
        if not l: continue
        if l[0] == '[': sec = l[1:-1]; head = l; continue
        if sec in KEEP and '=' in l and not l.startswith('SuggestedAspect'):
            if head: body.append(head); head = None
            body.append(l)
    if body: files.append(('GameSettings/' + f, '\n'.join(body).encode() + b'\n', 1)); n += 1
lst = json.dumps([{'name': a, 'size': len(b), **({'sys': 1} if s else {})} for a, b, s in files], separators=(',', ':')).encode()
kit = struct.pack('<I', len(lst)) + lst + b''.join(b for _, b, _ in files)
def gz(name, data):
    b = io.BytesIO()
    with gzip.GzipFile(filename='', mode='wb', fileobj=b, compresslevel=9, mtime=0) as z: z.write(data)
    open(out + '/' + name, 'wb').write(b.getvalue()); return len(b.getvalue())
r = {'kit': gz('core-kit.bin', kit), 'js': gz('core-js.bin', open(CORE + '/dolphin.js', 'rb').read()), 'wasm': gz('core-wasm.bin', open(CORE + '/dolphin.wasm', 'rb').read())}
shutil.copyfile(W + '/wrap/player.js', out + '/player.js')
print('game settings:', n, ' sizes KB:', {k: v // 1024 for k, v in r.items()}, 'total', sum(r.values()))
