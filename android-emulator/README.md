# Android emulator

Engine of the Android emulator pages on [toolster.net](https://toolster.net): a real Linux kernel compiled to
WebAssembly that runs LineageOS in a browser tab.

- Based on [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe and
  [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa, source
  [Aditya1404Sal/unkernel](https://github.com/Aditya1404Sal/unkernel) at commit
  `0696a815e75433c36965ca3098151b97fe72c95b`.
- Licences: GPL-2.0-or-later for the engine, GPL-2.0-only for the Linux kernel patches, MIT for the JavaScript SDK and
  the page. The images hold LineageOS, microG and F-Droid apps, each under its own licence; their sources and checksums
  are listed in `guest/distro/android/pins.sh` and `versions/*/version.sh` of that source.
- Our changes, when there are any, are in `patches/`.

## Building

Run the `android` workflow of this repository (Actions, Run workflow). It builds the kernel, the GL renderer and one image
each for Android 15 (LineageOS 22.2), 16 (LineageOS 23.2) and 17 (LineageOS 24).

Android is a trademark of Google LLC. This project is not affiliated with Google or LineageOS.
