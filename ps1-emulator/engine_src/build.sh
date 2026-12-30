#!/bin/bash
# PCSX ReARMed e18c574 with patches/speed.patch applied (git apply) + emu_wrap.c -> emu.js + emu.wasm. Interpreter, no threads. Needs make and Emscripten 3.1.74.
# build.sh <folder pcsx_rearmed> <emsdk/upstream/emscripten> <output folder> [optimisation, default -O3]
set -e
HERE="$(cygpath -m "$(cd "$(dirname "$0")" && pwd)")"; M="$(cygpath -m "$(cd "$1" && pwd)")"; EM="$(cygpath -m "$2")"; mkdir -p "$3"; OUT="$(cygpath -m "$(cd "$3" && pwd)")"; OPT="${4:--O3}"
cd "$M"
make -f Makefile.libretro platform=emscripten CC="$EM/emcc.bat" CXX="$EM/em++.bat" AR="$EM/emar.bat" CFLAGS_OPT="$OPT" OBJDIR="obj/web$(echo "$OPT" | tr -d ' ')" -j10
cp pcsx_rearmed_libretro_emscripten.bc "$OUT/core.a"
"$EM/emcc.bat" $OPT -fwrapv -I"$M/deps/libretro-common/include" "$HERE/emu_wrap.c" "$OUT/core.a" -o "$OUT/emu.js" \
  -sMODULARIZE -sEXPORT_NAME=EmuEngine -sENVIRONMENT=worker,node -sUSE_ZLIB=1 -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=67108864 -sSTACK_SIZE=1048576 \
  -sFORCE_FILESYSTEM -lworkerfs.js -lnodefs.js -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,UTF8ToString,stringToNewUTF8,FS,WORKERFS,NODEFS -sINCOMING_MODULE_JS_API=wasmBinary
ls -la "$OUT"/emu.*
