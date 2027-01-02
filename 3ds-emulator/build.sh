#!/usr/bin/env bash
# Builds the Nintendo 3DS engine. Needs Emscripten 7.0.1, CMake 3.25+, Ninja, Node and gzip.
#   tar xf azahar-source.tar.xz            (from Releases)
#   EMSDK=/path/to/emsdk bash 3ds-emulator/build.sh <azahar folder> <output folder>
# The tree in the archive already has every change applied; scripts/ shows how ours were made on top of the browser port.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$(cd "$1" && pwd)"; mkdir -p "$2"; OUT="$(cd "$2" && pwd)"
if command -v cygpath >/dev/null; then HERE=$(cygpath -m "$HERE"); SRC=$(cygpath -m "$SRC"); OUT=$(cygpath -m "$OUT"); fi
NODE="${EMSDK_NODE:-$(command -v node)}"
CF="-pthread -msimd128 -fwasm-exceptions -sSUPPORT_LONGJMP=wasm -ffile-prefix-map=$SRC/="
LF="-pthread -fwasm-exceptions -sSUPPORT_LONGJMP=wasm -sPTHREAD_POOL_SIZE=8 \
-sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES3=1 -sOFFSCREENCANVAS_SUPPORT=1 \
-sALLOW_MEMORY_GROWTH=1 -sALLOW_TABLE_GROWTH=1 -sINITIAL_MEMORY=768MB -sMAXIMUM_MEMORY=4GB \
-sSTACK_SIZE=8MB -sDEFAULT_PTHREAD_STACK_SIZE=2MB -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createCore -sENVIRONMENT=web,worker \
-sFORCE_FILESYSTEM=1 -lworkerfs.js -lidbfs.js \
-sEXPORTED_FUNCTIONS=_main,_malloc,_free,_gb3ds_state,_gb3ds_state_size,_gb3ds_tick,_gb3ds_run_frame,_gb3ds_net_ring,_gb3ds_camera_buffer,_gb3ds_microphone_active,_gb3ds_save_state_file,_gb3ds_load_state_file,_gb3ds_cheat_count,_gb3ds_cheat_name,_gb3ds_cheat_code,_gb3ds_cheat_enabled,_gb3ds_cheat_add,_gb3ds_cheat_set_enabled,_gb3ds_cheat_remove,_gb3ds_cheat_clear \
-sEXPORTED_RUNTIME_METHODS=FS,WORKERFS,IDBFS,wasmMemory,addRunDependency,removeRunDependency,UTF8ToString"
cmake -S "$SRC" -B "$OUT/build" -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake" "-DCMAKE_CROSSCOMPILING_EMULATOR=$NODE" \
  -DCMAKE_BUILD_TYPE=Release -DENABLE_GENERIC=ON -DENABLE_LIBRETRO=ON -DENABLE_OPENGL=ON -DENABLE_VULKAN=OFF -DENABLE_SOFTWARE_RENDERER=ON \
  -DENABLE_TESTS=OFF -DENABLE_LTO=OFF -DCITRA_WARNINGS_AS_ERRORS=OFF -DCITRA_USE_PRECOMPILED_HEADERS=OFF -DENABLE_MICROPROFILE=OFF \
  "-DCMAKE_C_FLAGS=$CF" "-DCMAKE_CXX_FLAGS=$CF -include $HERE/engine_src/libcxx-compat.h" \
  "-DGAEMBOY3DS_FRONTEND=$HERE/engine_src/emu_web.cpp" "-DGAEMBOY3DS_LINK_FLAGS=$LF"
cmake --build "$OUT/build" --target gaemboy3ds -j "${JOBS:-8}"
# The engine's threads start from the file it was loaded from (a blob on the page), not from a file name.
sed 's/new URL("gaemboy3ds.js",import.meta.url)/import.meta.url/g; s/new URL("gaemboy3ds.wasm",import.meta.url).href/"core.wasm"/g' "$OUT/build/bin/Release/gaemboy3ds.js" > "$OUT/core.js"
gzip -9 -n -c "$OUT/core.js" > "$OUT/core-js.bin"
gzip -9 -n -c "$OUT/build/bin/Release/gaemboy3ds.wasm" > "$OUT/core-wasm.bin"
ls -l "$OUT"/*.bin
