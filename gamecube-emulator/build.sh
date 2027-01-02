#!/bin/bash
# Builds the GameCube emulator of toolster.net from the unpacked source archive: bash build.sh
# Needs Emscripten 7.0.1 (activated: emcc in PATH, EMSDK set), CMake, Ninja and Python 3.
# Result: out/core-js.bin, core-wasm.bin, core-kit.bin (gzip) and player.js.
set -e
export MSYS2_ARG_CONV_EXCL="-Ddatadir"   # Git Bash would turn /dolphin-data into a Windows path
cd "$(dirname "$0")"; R="$(pwd -W 2>/dev/null || pwd)"
# The changes to Dolphin (port/patches and toolster.patch) are already applied to dolphin/.
[ -f build/build.ninja ] || cmake -S "$R/dolphin" -B "$R/build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PROJECT_dolphin-emu_INCLUDE="$R/port/cmake/inject.cmake" \
  -DENABLE_GENERIC=ON -DENABLE_HEADLESS=ON -DENABLE_QT=OFF -DENABLE_NOGUI=OFF -DENABLE_CLI_TOOL=OFF -DENABLE_TESTS=OFF \
  -DENABLE_X11=OFF -DENABLE_EGL=OFF -DUSE_UPNP=OFF -DENABLE_ALSA=OFF -DENABLE_PULSEAUDIO=OFF -DENABLE_CUBEB=OFF -DENABLE_LLVM=OFF \
  -DENABLE_VULKAN=OFF -DUSE_DISCORD_PRESENCE=OFF -DUSE_MGBA=OFF -DENABLE_AUTOUPDATE=OFF -DUSE_RETRO_ACHIEVEMENTS=OFF -DENABLE_ANALYTICS=OFF \
  -DENCODE_FRAMEDUMPS=OFF -DENABLE_SDL=OFF -DUSE_SYSTEM_LIBS=OFF -Ddatadir=/dolphin-data -DCMAKE_C_FLAGS=-pthread -DCMAKE_CXX_FLAGS=-pthread
ninja -C build gcweb
python pack.py out
