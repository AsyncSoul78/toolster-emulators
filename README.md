# toolster-emulators

Complete source code of the GPL-licensed emulator engines used on [toolster.net](https://toolster.net).
Each folder holds one engine: the original source, our wrapper and the build script. The files served on the
site are built from exactly this code.

| Folder | Page | Based on | Licence |
|---|---|---|---|
| `nds-emulator` | [Nintendo DS emulator](https://toolster.net/nds_emulator) | [melonDS](https://github.com/melonDS-emu/melonDS), commit `068ef39083b4983819ee4ee25c748ff4be59f049`, with our speed changes (already applied here, listed in `engine_src/patches/speed.patch`) | GPL-3.0-or-later |
| `psp-emulator` | [PSP emulator](https://toolster.net/psp_emulator) | [PPSSPP](https://github.com/hrydgard/ppsspp) in the [ppsspp-wasm](https://github.com/root-hunter/ppsspp-wasm) port, commit `4d0564bc687b86d2f88e132d79ea118e290b004b`, with `patches/toolster.patch` | GPL-3.0 |
| `ps1-emulator` | [PS1 emulator](https://toolster.net/ps1_emulator) | [PCSX ReARMed](https://github.com/libretro/pcsx_rearmed), commit `e18c57469424764a191275868fa292da5899cb42`, with our speed changes (already applied here, listed in `engine_src/patches/speed.patch`) | GPL-2.0-or-later |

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

These projects are not affiliated with Nintendo, Sony or with the authors of the original emulators.
