#!/bin/bash
# Nestopia JG (GPL-2.0-or-later) с flush.patch + emu_wrap.cpp -> emu.js + emu.wasm.  build.sh <папка nestopia-jg> <emsdk/upstream/emscripten> <папка вывода>
# db.cpp - база игр NstDatabase.xml в виде массива (делает flush.py)
HERE="$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)"; S="$1"; EM="$2"; OUT="$3"; O="$OUT/obj"; mkdir -p "$O"; cd "$S"
export F="-O3 -flto -fwrapv -fno-strict-aliasing -w -fwasm-exceptions -DNST_NO_ZLIB -Isrc" EM O
find src -name '*.cpp' | xargs -P 8 -I{} bash -c 'f="{}"; o="$O/$(echo "$f" | tr / _).o"; [ "$o" -nt "$f" ] && exit 0; "$EM/em++.bat" $F -std=c++98 -c "$f" -o "$o" || echo "FAIL $f"'
ls "$O"/*.o > "$OUT/objs.rsp"
"$EM/em++.bat" $F -std=c++14 -c "$HERE/db.cpp" -o "$OUT/db.o"
"$EM/em++.bat" $F -std=c++14 -I"$HERE" "$HERE/emu_wrap.cpp" "$OUT/db.o" "@$OUT/objs.rsp" -o "$OUT/emu.js" -sMODULARIZE -sEXPORT_NAME=EmuEngine -sENVIRONMENT=web,worker,node -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=33554432 -sSTACK_SIZE=1048576 -sFILESYSTEM=0 -sMALLOC=emmalloc -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16 -sINCOMING_MODULE_JS_API=wasmBinary
ls -la "$OUT"/emu.*
