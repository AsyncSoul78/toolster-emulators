# toolster-emulators

Complete source code of the GPL-licensed emulator engines used on [toolster.net](https://toolster.net).
Each folder holds one engine: the original source, our wrapper and the build script. The files served on the
site are built from exactly this code.

| Folder | Page | Based on | Licence |
|---|---|---|---|
| `nds-emulator` | [Nintendo DS emulator](https://toolster.net/nds_emulator) | [melonDS](https://github.com/melonDS-emu/melonDS), commit `068ef39083b4983819ee4ee25c748ff4be59f049`, unmodified | GPL-3.0-or-later |

## Building

Install [Emscripten](https://emscripten.org) 3.1.74. The scripts are written for Git Bash on Windows; on Linux and macOS replace
`emcc.bat` and `em++.bat` with `emcc` and `em++`, and the `cygpath -m` calls with plain paths. Then:

```
cd nds-emulator
bash engine_src/build.sh melonDS <emsdk>/upstream/emscripten out
```

The result is `out/emu.js` and `out/emu.wasm`; `engine_src/player.js` is the Web Worker that runs them.

## Not included

No games, console BIOS files or firmware dumps. The Nintendo DS engine uses the free BIOS replacement that comes with melonDS.

These projects are not affiliated with Nintendo or with the authors of the original emulators.
