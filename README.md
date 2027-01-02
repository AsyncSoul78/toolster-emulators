# toolster-emulators

Complete source code of the GPL-licensed emulator engines used on [toolster.net](https://toolster.net).
Each folder holds one engine: the original source, our wrapper and the build script. The files served on the
site are built from exactly this code.

| Folder | Page | Based on | Licence |
|---|---|---|---|
| `nds-emulator` | [Nintendo DS emulator](https://toolster.net/nds_emulator) | [melonDS](https://github.com/melonDS-emu/melonDS), commit `068ef39083b4983819ee4ee25c748ff4be59f049`, with our speed changes (already applied here, listed in `engine_src/patches/speed.patch`) | GPL-3.0-or-later |
| `3ds-emulator` | [Nintendo 3DS emulator](https://toolster.net/3ds_emulator) | [Azahar](https://github.com/azahar-emu/azahar), commit `11eceda5e0e682a1f44e396bf954a1b9137097ca`, in the browser port [GAEMBOY 3DS Web](https://github.com/LetLutraCook/gaemboy-3ds-web), commit `280169363949daf7336c127121efa9059a1eea0b`, with our changes (`3ds-emulator/scripts`); console keys and certificates removed | GPL-3.0-or-later |
| `psp-emulator` | [PSP emulator](https://toolster.net/psp_emulator) | [PPSSPP](https://github.com/hrydgard/ppsspp) in the [ppsspp-wasm](https://github.com/root-hunter/ppsspp-wasm) port, commit `4d0564bc687b86d2f88e132d79ea118e290b004b`, with `patches/toolster.patch` | GPL-3.0 |
| `ps1-emulator` | [PS1 emulator](https://toolster.net/ps1_emulator) | [PCSX ReARMed](https://github.com/libretro/pcsx_rearmed), commit `e18c57469424764a191275868fa292da5899cb42`, with our speed changes (already applied here, listed in `engine_src/patches/speed.patch`) | GPL-2.0-or-later |
| `nes-emulator` | [NES emulator](https://toolster.net/nes_emulator) | [Nestopia JG](https://gitlab.com/jgemu/nestopia), commit `2585fdf939855d7190b8e598053854fb06372cac`, with one change (already applied here, listed in `engine_src/patches/flush.patch`) | GPL-2.0-or-later |
| `snes-emulator` | [SNES emulator](https://toolster.net/snes_emulator) | [bsnes-jg](https://gitlab.com/jgemu/bsnes), commit `b246dab0e728e59e2464aea4abd4b244eec01b12`, with one change (already applied here, listed in `engine_src/patches/power.patch`) | GPL-3.0 |
| `sega-emulator` | [Sega emulator](https://toolster.net/sega_emulator) | [jgenesis](https://github.com/jsgroth/jgenesis), commit `67edf1f29f378ed2099062323ea7778586481011`, with one change (already applied here, listed in `engine_src/patches/web.patch`) | GPL-3.0 |
| `c64-emulator` | [C64 emulator](https://toolster.net/c64_emulator) | [VirtualC64](https://github.com/dirkwhoffmann/virtualc64) core, commit `45ea3e67864654a24b070ee6b77a40e18c923b4d`, with our change (already applied here, listed in `engine_src/patches/core.patch`), and the free [C64 ROMs](https://github.com/NCodeGroup/c64-roms) v0.34.0 | GPL-3.0-or-later |
| `zx-spectrum-emulator` | [ZX Spectrum emulator](https://toolster.net/zx_spectrum_emulator) | [Fuse](http://fuse-emulator.sourceforge.net) 1.6.0 and libspectrum in the form of [fuse-libretro](https://github.com/libretro/fuse-libretro), commit `17dc5532aa29448a764a922a1b99f57d5e308dde`, unmodified | GPL-3.0 |
| `dos-emulator` | [DOS emulator](https://toolster.net/dos_emulator) | [DOSBox Pure](https://codeberg.org/schelling/dosbox-pure), commit `9f829672`, with our changes (already applied here, listed in `engine_src/patch.py`) | GPL-2.0-or-later |
| `amiga-emulator` | [Amiga emulator](https://toolster.net/amiga_emulator) | [PUAE](https://github.com/libretro/libretro-uae), commit `5f08f5b3f54f30417d88485f37a9bccb2cb2201c`, with our changes (already applied here, listed in `engine_src/patch.py`), and the free [AROS](https://github.com/aros-development-team/AROS) system ROM of 20 August 2026 | GPL-2.0, ROM: APL-1.1 |
| `saturn-emulator` | [Sega Saturn emulator](https://toolster.net/saturn_emulator) | [Beetle Saturn](https://github.com/libretro/beetle-saturn-libretro), commit `49005753c8061ace6709736aefc0a775e45ec335`, with our change (already applied here, listed in `engine_src/patches/core.patch`), and two free start programs: [saturn-bios](https://github.com/cheviman/saturn-bios) v0.2.1 and [SaturnOpenBios](https://github.com/viruztt/saturn-open-bios) v0.1.0 | GPL-2.0-or-later |
| `gamecube-emulator` | [GameCube emulator](https://toolster.net/gamecube_emulator) | [Dolphin](https://github.com/dolphin-emu/dolphin), commit `44a1e006d172b426c489581ee1c362b82438438d`, in the browser port [gamecube-webgpu](https://github.com/alishobeiri/gamecube-webgpu), commit `833644c0581bdfa31dde738074c3b977d511468f`, with our changes | GPL-2.0-or-later |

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

### C64

Emscripten 3.1.74 and Python 3:

```
cd c64-emulator
python engine_src/build.py virtualc64/VCCore <emsdk>/upstream/emscripten out
```

### ZX Spectrum

Emscripten 3.1.74 and Python 3:

```
cd zx-spectrum-emulator
python engine_src/build.py "$PWD/fuse-libretro" <emsdk>/upstream/emscripten "$PWD/out"
```

The ZX Spectrum ROM images in `fuse-libretro/fuse/roms` are not covered by the GPL. Amstrad have kindly given their permission for the
redistribution of their copyrighted material but retain that copyright.

### DOS

Emscripten 3.1.74 and Python 3:

```
cd dos-emulator
python engine_src/build.py "$PWD/dosbox-pure" <emsdk>/upstream/emscripten "$PWD/out"
```

### Sega

Rust (stable) with the `wasm32-unknown-unknown` target, and clang for one C library (`CC_wasm32_unknown_unknown`, `AR_wasm32_unknown_unknown`):

```
cd sega-emulator
bash engine_src/build.sh "$PWD/out"
```

### Nintendo 3DS

The engine source is kept as an archive in [Releases](https://github.com/AsyncSoul78/toolster-emulators/releases/tag/3ds-emulator-1):
the tree with all needed submodules and every change already applied. Unpack it and run `3ds-emulator/build.sh` (Emscripten 7.0.1, CMake, Ninja):

```
tar xf azahar-source.tar.xz
EMSDK=/path/to/emsdk bash 3ds-emulator/build.sh azahar out
```

`engine_src/player.js` is the frame on the page, `worker.js` is the thread that runs the engine. No console keys, certificates or system files are included.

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

No games, console BIOS files or firmware dumps. The Nintendo DS engine uses the free BIOS replacement that comes with melonDS, the C64 engine uses the free C64 ROMs.

These projects are not affiliated with Nintendo, Sony, Sega, Commodore, Amstrad, Sinclair or with the authors of the original emulators.

### Amiga

Python 3 and the same Emscripten:

```
cd amiga-emulator
REL=1 python engine_src/build.py puae <emsdk>/upstream/emscripten out
```

### Sega Saturn

Emscripten 6.0.12 and make:

```
cd saturn-emulator
bash engine_src/build.sh beetle-saturn <emsdk>/upstream/emscripten out
```

`emu.bin` on the site is `emu.wasm` compressed with gzip. `boot1.bin` and `boot2.bin` are the released files of the two start
programs (`saturn-bios-headless.bin` and `boot.rom`) without the empty tail, compressed the same way; how to build them is in
`saturn-bios/README.md` and `saturn-open-bios/README.md`.

### GameCube

The source is large, so the complete tree with all submodules and our changes already applied is an archive in
[Releases](https://github.com/AsyncSoul78/toolster-emulators/releases/tag/gamecube-emulator-1). This folder holds our part of it: `port/` (the browser
port with our changes), `wrap/` (the frame and its workers), `toolster.patch` (all changes to Dolphin). Left out of the archive: prebuilt
libraries of other platforms, data files the build does not use, and the encryption keys of the Wii, which a GameCube does not need.
It needs Emscripten 7.0.1 (`EMSDK` set, `emcc` in `PATH`), CMake, Ninja and Python 3:

```
tar xf gamecube-emulator-source.tar.xz
cd gamecube-emulator
bash build.sh
```
