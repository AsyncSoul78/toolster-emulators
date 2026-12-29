#!/usr/bin/env bash
# Builds the PSP engine exactly as it is served on toolster.net/psp_emulator.
# Needs Emscripten 6.0.12, CMake, Ninja and make. Run inside the unpacked source archive (psp-emulator-source.tar.xz from Releases):
#   bash build.sh <folder ppsspp-wasm>
set -euo pipefail
W="$(cd "$1" && pwd)"; HERE="$(cd "$(dirname "$0")" && pwd)"
WASM_FFMPEG_JOBS=6 bash "$HERE/build-ffmpeg-wasm.sh" "$W"
emcmake cmake -S "$W" -B "$W/build-wasm-release" -G Ninja -DUSING_GLES2=ON -DUSING_EGL=OFF -DVULKAN=OFF -DUSE_NO_MMAP=ON \
  -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF -DUSE_SYSTEM_LIBSDL2=OFF -DUSE_SYSTEM_LIBPNG=OFF -DUSE_SYSTEM_FREETYPE=OFF -DUSE_SYSTEM_LIBZIP=OFF \
  -DWASM_MAIN_LOOP_FPS=60 -DWASM_INITIAL_MEMORY=536870912 -DWASM_MAXIMUM_MEMORY=4294967296 -DCMAKE_BUILD_TYPE=Release -DWASM_MAX_PERF=ON \
  -DWASM_ENABLE_LTO=OFF -DWASM_MALLOC=mimalloc -DUSE_FFMPEG=ON -DFFMPEG_DIR="$W/build-ffmpeg-wasm/install"
cmake --build "$W/build-wasm-release" -j 10
# The site serves these files compressed: core-wasm.bin, core-data.bin and core-js.bin are plain gzip.
for p in wasm data js; do gzip -9 -n -c "$W/build-wasm-release/PPSSPPSDL.$p" > "core-$p.bin"; done
