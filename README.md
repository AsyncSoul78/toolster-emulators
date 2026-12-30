# toolster-emulators

Complete source code of the GPL-licensed emulator engines used on [toolster.net](https://toolster.net).
Each folder holds one engine: the original source, our wrapper and the build script. The files served on the
site are built from exactly this code.

| Folder | Page | Based on | Licence |
|---|---|---|---|
| `nds-emulator` | [Nintendo DS emulator](https://toolster.net/nds_emulator) | [melonDS](https://github.com/melonDS-emu/melonDS), commit `068ef39083b4983819ee4ee25c748ff4be59f049`, with our speed changes (already applied here, listed in `engine_src/patches/speed.patch`) | GPL-3.0-or-later |
| `psp-emulator` | [PSP emulator](https://toolster.net/psp_emulator) | [PPSSPP](https://github.com/hrydgard/ppsspp) in the [ppsspp-wasm](https://github.com/root-hunter/ppsspp-wasm) port, commit `4d0564bc687b86d2f88e132d79ea118e290b004b`, with `patches/toolster.patch` | GPL-3.0 |
| `ps1-emulator` | [PS1 emulator](https://toolster.net/ps1_emulator) | [PCSX ReARMed](https://github.com/libretro/pcsx_rearmed), commit `e18c57469424764a191275868fa292da5899cb42`, with our speed changes (already applied here, listed in `engine_src/patches/speed.patch`) | GPL-2.0-or-later |
| `nes-emulator` | [NES emulator](https://toolster.net/nes_emulator) | [Nestopia JG](https://gitlab.com/jgemu/nestopia), commit `2585fdf939855d7190b8e598053854fb06372cac`, with one change (already applied here, listed in `engine_src/patches/flush.patch`) | GPL-2.0-or-later |
| `snes-emulator` | [SNES emulator](https://toolster.net/snes_emulator) | [bsnes-jg](https://gitlab.com/jgemu/bsnes), commit `b246dab0e728e59e2464aea4abd4b244eec01b12`, with one change (already applied here, listed in `engine_src/patches/power.patch`) | GPL-3.0 |
| `sega-emulator` | [Sega emulator](https://toolster.net/sega_emulator) | [jgenesis](https://github.com/jsgroth/jgenesis), commit `67edf1f29f378ed2099062323ea7778586481011`, with one change (already applied here, listed in `engine_src/patches/web.patch`) | GPL-3.0 |

## Building

Install [Emscripten](https://emscripten.org) 3.1.74. The scripts are written for Git Bash on Windows; on Linux and macOS replace
`emcc.bat` and `em++.bat` with `emcc` and `em++`, and the `cygpath -m` calls with plain paths. Then:

```
cd nds-emulator
bash engine_src/build.sh melonDS <emsdk>/upstream/emscripten out
```

The result is `out/emu.js` and `out/emu.wasm`; `engine_src/player.js` is the Web Worker that runs them.

### PS1

The same Emscripten 3.1.74, plus make:

```
cd ps1-emulator
bash engine_src/build.sh pcsx_rearmed <emsdk>/upstream/emscripten out
```

### NES and SNES

Emscripten 3.1.74. The NES build first turns the game database into a C++ array:

```
cd nes-emulator/engine_src && python make_db.py ../nestopia/NstDatabase.xml && cd ..
bash engine_src/build.sh nestopia <emsdk>/upstream/emscripten out

cd ../snes-emulator
bash engine_src/build.sh bsnes <emsdk>/upstream/emscripten out
```

### Sega

Rust (stable) with the `wasm32-unknown-unknown` target, and clang for one C library (`CC_wasm32_unknown_unknown`, `AR_wasm32_unknown_unknown`):

```
cd sega-emulator
bash engine_src/build.sh "$PWD/out"
```

### PSP

The source is large, so it is kept as an archive in [Releases](https://github.com/AsyncSoul78/toolster-emulators/releases/tag/psp-emulator-1):
the complete tree with all submodules and our changes already applied; only prebuilt FFmpeg libraries of other platforms are left out.
It needs Emscripten 6.0.12, CMake, Ninja and make:

```
tar xf psp-emulator-source.tar.xz
bash psp-emulator/build.sh ppsspp-wasm
```

`engine_src/player.js` is the frame that runs the engine and talks to the page.

## Not included

No games, console BIOS files or firmware dumps. The Nintendo DS engine uses the free BIOS replacement that comes with melonDS.

These projects are not affiliated with Nintendo, Sony, Sega or with the authors of the original emulators.
