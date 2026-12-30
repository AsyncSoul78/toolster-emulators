#!/bin/bash
# bsnes-jg (GPL-3.0) + emu_wrap.cpp -> emu.js + emu.wasm.  build.sh <папка bsnes-jg> <emsdk/upstream/emscripten> <папка вывода>
HERE="$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)"; S="$1"; EM="$2"; OUT="$3"; O="$OUT/obj"; mkdir -p "$O"; cd "$S"
export F="-O3 -flto -fwrapv -fno-strict-aliasing -w -fwasm-exceptions -Isrc -Ideps -Ideps/libsamplerate -DGB_INTERNAL -DGB_DISABLE_CHEATS -DGB_DISABLE_CHEAT_SEARCH -DGB_DISABLE_DEBUGGER -DGB_DISABLE_REWIND -D_GNU_SOURCE -DGB_VERSION=\"1.0.5\" -DHAVE_CONFIG_H" EM O
{ find src -name '*.cpp'; ls deps/gb/*.c | grep -v -E 'cheat|debugger|disassembler|rewind|symbol_hash'; ls deps/snes_spc/*.c deps/libsamplerate/*.c; } | xargs -P 8 -I{} bash -c 'f="{}"; o="$O/$(echo "$f" | tr / _).o"; [ "$o" -nt "$f" ] && exit 0; case "$f" in *.cpp) "$EM/em++.bat" $F -std=c++14 -c "$f" -o "$o";; *) "$EM/emcc.bat" $F -std=gnu11 -c "$f" -o "$o";; esac || echo "FAIL $f"'
ls "$O"/*.o > "$OUT/objs.rsp"
"$EM/em++.bat" $F -std=c++14 -I"$HERE" "$HERE/emu_wrap.cpp" "@$OUT/objs.rsp" -o "$OUT/emu.js" -sMODULARIZE -sEXPORT_NAME=EmuEngine -sENVIRONMENT=web,worker,node -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=67108864 -sSTACK_SIZE=1048576 -sFILESYSTEM=0 -sMALLOC=emmalloc -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16 -sINCOMING_MODULE_JS_API=wasmBinary
ls -la "$OUT"/emu.*
