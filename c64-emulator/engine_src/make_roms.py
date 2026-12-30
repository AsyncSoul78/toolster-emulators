# Свободные прошивки (c64-roms v0.34.0, MIT) -> roms.h.  python make_roms.py <папка с .rom>
import sys, os
o = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'roms.h'), 'w', newline='\n')
for n in ('basic', 'kernal', 'chargen', 'dos1541'):
    b = open(os.path.join(sys.argv[1], n + '.rom'), 'rb').read()
    o.write('static const unsigned char rom_%s[%d] = {%s};\n' % (n, len(b), ','.join(map(str, b))))
