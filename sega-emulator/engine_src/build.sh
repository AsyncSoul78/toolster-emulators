#!/bin/bash
# jgenesis (GPL-3.0, без правок) + src/lib.rs -> emu.js + emu.wasm.  build.sh <папка вывода>  (cargo в PATH, цель wasm32-unknown-unknown)
cd "$(dirname "$0")"; mkdir -p "$1"
RUSTFLAGS="-C target-feature=+bulk-memory --cfg getrandom_backend=\"custom\"" cargo build --release --target wasm32-unknown-unknown 2>&1 | grep -E '^(error|warning: unused)|-->|Finished' | head -40
cp target/wasm32-unknown-unknown/release/sega_emu.wasm "$1/emu.wasm"; cp emu_head.js "$1/emu.js"; ls -la "$1"/emu.*
