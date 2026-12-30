#!/bin/bash
# Сборка движка: melonDS (GPL-3.0, коммит 068ef39, наложена правка patches/speed.patch: git apply) + emu_wrap.cpp -> emu.js + emu.wasm. Без потоков, без JIT и OpenGL.
# build.sh <папка melonDS> <папка emsdk/upstream/emscripten 3.1.74> <папка вывода> [уровень, по умолчанию -O3 -flto -msimd128]
set -e
HERE="$(cygpath -m "$(cd "$(dirname "$0")" && pwd)")"; M="$(cygpath -m "$(cd "$1" && pwd)")/src"; EM="$2"; mkdir -p "$3"; OUT="$(cygpath -m "$(cd "$3" && pwd)")"; OPT="${4:--O3 -flto -msimd128}"; O="$OUT/obj"; mkdir -p "$O"
# -fwrapv - из CMakeLists движка: без него ломается арифметика процессора.
FL="$OPT -fwrapv -fno-strict-aliasing -DNDEBUG -DMELONDS_VERSION=\"web\" -DMELONDS_URL=\"\" -I$HERE/include -I$M -I$M/teakra/include -I$M/teakra/src -w"
SRC=$(sed -n '/^add_library(core STATIC/,/^)\|blip_buf.c)/p' "$M/CMakeLists.txt" | grep -oE '[A-Za-z0-9_/.-]+\.(cpp|c)\b')
TEAK=$(cd "$M" && ls teakra/src/*.cpp | grep -v 'main\|teakra_c\|test\|disassembler_c')
cd "$M"
echo $SRC WasmJit.cpp $TEAK | tr ' ' '\n' | xargs -P 10 -I{} sh -c 'o="$2/$(echo "$1" | tr "/" "_").o"; [ "$o" -nt "$1" ] && exit 0; case "$1" in *.c) "$3/emcc.bat" $4 -c "$1" -o "$o";; *) "$3/em++.bat" -std=c++17 $4 -c "$1" -o "$o";; esac || echo "FAIL $1"' _ {} "$O" "$EM" "$FL"
find "$O" -name "*.o" > "$OUT/objs.rsp"
"$EM/em++.bat" -std=c++17 $FL "$HERE/emu_wrap.cpp" "@$OUT/objs.rsp" -o "$OUT/emu.js" \
  -sMODULARIZE -sEXPORT_NAME=EmuEngine -sENVIRONMENT=web,worker,node -sALLOW_MEMORY_GROWTH -sALLOW_TABLE_GROWTH -sINITIAL_MEMORY=100663296 -sMAXIMUM_MEMORY=2147483648 -sSTACK_SIZE=1048576 -sFILESYSTEM=0 \
  -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,UTF8ToString,stringToNewUTF8,wasmTable -sINCOMING_MODULE_JS_API=wasmBinary,instantiateWasm
ls -la "$OUT"/emu.*
