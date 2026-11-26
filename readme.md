# fceux-zax: FCEUX for Zaxnes

This is a fork of [FCEUX](https://github.com/TASEmulators/fceux), branch `zax`, built as the
optional second emulation engine of [Zaxnes](https://github.com/nixxou/zaxnes). It adds a small C
API (`zax/zaxfceux.h`) and the build scripts of the core-only library Zaxnes links
(`zax/build-msvc.cmd`, `zax/build-linux-zig.sh`, `zax/build-android.cmd`); see
[`zax/README.md`](zax/README.md) for what changed and why.

**Licence: GPL-2.0-or-later**, as FCEUX ([COPYING](COPYING)). The files added in `zax/` are under
the same licence. Zaxnes (GPL-3.0) uses it under the "or later" option.

The upstream README follows.

---
# fceux [![Build status](https://ci.appveyor.com/api/projects/status/github/TASEmulators/fceux?branch=master&svg=true)](https://ci.appveyor.com/project/zeromus/fceux) [![macOS build](https://github.com/TASEmulators/fceux/actions/workflows/macos.yml/badge.svg?branch=master)](https://github.com/TASEmulators/fceux/actions/workflows/macos.yml) [![Linux build](https://github.com/TASEmulators/fceux/actions/workflows/linux.yml/badge.svg?branch=master)](https://github.com/TASEmulators/fceux/actions/workflows/linux.yml) [![Win64 Qt build](https://github.com/TASEmulators/fceux/actions/workflows/windows-qt.yml/badge.svg?branch=master)](https://github.com/TASEmulators/fceux/actions/workflows/windows-qt.yml)

An open source NES Emulator for Windows and Unix that features solid emulation accuracy and state of the art tools for power users. For some reason casual gamers use it too.

## Builds and Releases

Interim builds:
* Win32: [fceux-win32.zip](https://github.com/TASEmulators/fceux/releases/download/interim-build/fceux-win32.zip)
* Win64: [fceux-win64.zip](https://github.com/TASEmulators/fceux/releases/download/interim-build/fceux-win64.zip)
* Win64 Qt/SDL: [fceux-win64-QtSDL.zip](https://github.com/TASEmulators/fceux/releases/download/interim-build/fceux-win64-QtSDL.zip)
* Ubuntu: [fceux-ubuntu-x64.deb](https://github.com/TASEmulators/fceux/releases/download/interim-build/fceux-ubuntu-x64.deb)
* macOS (Apple Silicon): [fceux-Darwin.dmg](https://github.com/TASEmulators/fceux/releases/download/interim-build/fceux-Darwin.dmg)
* Status: [AppVeyor](https://ci.appveyor.com/project/zeromus/fceux/) · [macOS GitHub Actions](https://github.com/TASEmulators/fceux/actions/workflows/macos.yml) · [Linux GitHub Actions](https://github.com/TASEmulators/fceux/actions/workflows/linux.yml) · [Win64 Qt GitHub Actions](https://github.com/TASEmulators/fceux/actions/workflows/windows-qt.yml)

But you might like Mesen more: https://github.com/SourMesen/Mesen2

2.7.0 is the most recent release but most people are using the autobuilds.
