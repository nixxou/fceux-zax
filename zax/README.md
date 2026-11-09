# `zax/` — FCEUX's emulation core as a library for Zaxnes

This is a fork of [FCEUX](https://github.com/TASEmulators/fceux), made for
[Zaxnes](https://github.com/) — an NES emulator that renders games in 3D — so that FCEUX can be
offered as a **second emulation engine** beside Zaxnes's own core, chosen per game.

Everything new is in this directory. The four patched FCEUX files are patched only so that the
core can be compiled **without any driver at all**, so that a ROM can be loaded from memory
rather than from a path, and so that the tile records Zaxnes's 3D renderer needs can be captured;
none of it changes how FCEUX emulates.

## Licence

FCEUX is **GPL-2.0-or-later**; every FCEUX copyright header is kept as it was. The files added in
`zax/` are likewise GPL-2.0-or-later and carry that notice. Zaxnes itself is GPL-3.0-only, and
GPL-2.0-**or-later** may be used under GPL-3.0, so the combined work is GPL-3.0 — which is the
same answer whether the library is linked statically or dynamically.

Distributing the library with Zaxnes therefore requires the **complete corresponding source of
this fork** to travel with it (offered alongside the binary, under the same terms). That is the
whole point of keeping FCEUX's history intact here: every change of ours is a reviewable diff on
top of upstream.

    git diff <upstream-base>..zax

## What was changed, and why

Four files in `src/`, **134 added lines** in total, every change marked with a `// ZAX:` comment:

| File | Change | Why |
|---|---|---|
| `src/types.h:147` | adds `&& !defined(ZAX_FCEUX_CORE)` to the condition that auto-defines `__WIN_DRIVER__` | `WIN32` is defined by any MSVC build, so without this the whole **Windows GUI** branch of `fceu.cpp`, `input.cpp`, `state.cpp` and `video.cpp` compiled into the "no GUI" library and called into dialogs that do not exist |
| `src/fceu.cpp:78` | a `ZAX_FCEUX_CORE` branch in the driver-header `#if`, taking `driver.h` and `extern int pal_emulation` directly | every other build includes one of `drivers/{win,Qt,sdl}`'s headers there; this is what lets `fceu.cpp` compile with none of them. `driver.h` and `pal_emulation` are the only two things it was getting through that include and nowhere else |
| `src/fceu.cpp:437` | a consumed-once `FCEUFILE *zax_rom_override`, checked where `FCEUI_LoadGameVirtual` opens its path | Zaxnes hands the core ROM **bytes**, never a path — it has already read, decompressed and possibly patched the image. Everything after that one point, including the `FCEU_fclose` that takes ownership, is FCEUX's own load path untouched |
| `src/boards/mmc2and4.cpp` | three accessors for the MMC2/MMC4 `$FD`/`$FE` latch: read it, put it back, and move it on as one pattern fetch would | the capture walks a captured line in display order with the latch moving tile by tile and puts the real latch back afterwards (REQ-CORE-039 and REQ-CORE-033). `latch0` and `latch1` are file-static here, which is why the accessors are too. All three answer "not this board" unless `PPU_hook` is this board's own hook, which `ResetGameLoaded` guarantees is exact |
| `src/ppu.cpp` (7 places) | the tile capture's two call sites in `DoLine` — the sprites at the start of the line, the background row at the end — plus five one-line updates of the `zax_row_start` / `zax_row_next` pair, and the declarations of all of it | the tile-record capture Zaxnes's 3D renderer needs and FCEUX has no notion of. The two calls read PPU state only, touch no emulation state, and return at once when no tile sink is installed — which is the default. See the next section for the pair |

Nothing else in FCEUX is touched. In particular the CPU, both PPUs, the APU, the ~270 boards,
cartridge loading, save-states and movie playback are byte-for-byte upstream's — the `ppu.cpp`
change adds calls and assignments to two variables of ours, and removes nothing. The proof is
that `zaxselftest` reports the same digests it reported before the change: on `nestest.nes` over
60 frames, pixels `e455081e6a3eefe9`, emphasis `d395e456e4e72325`, audio `7fc10a9ce4ed8fcd` over
47 917 samples, on Windows and on Linux.

### `zax_row_start` / `zax_row_next` (lot FCEUX-6 step 2)

The capture needs the scroll address **the row being drawn was read with**, which AMD-021 R2-005
defines as the internal address at the *end* of the line: a `$2006` write made during line L
reaches the row of line L itself, while the vertical increment and the horizontal reload at the
end of the line only reach line L + 1. FCEUX's `RefreshAddr` cannot answer that — the fetch
pipeline's coarse-X increments, `Fixit1`'s vertical increment and `Fixit2`'s horizontal reload all
land in it — so the fork keeps a shadow pair beside it, defined in `zax/zaxtiles.cpp` and written
from `src/ppu.cpp`:

| Where | What it writes | Why |
|---|---|---|
| `B2006` second write | both | a CPU write reaches the row of the line it is made in |
| `B2007` | both | FCEUX takes the plain PPUCTRL step here on every line, fetching or not, so it is always a CPU step |
| `A2007`, the non-fetching branch | both | likewise |
| `A2007`, the fetching branch | `zax_row_next` only | this is the *fetch pipeline's own* vertical increment that a `$2007` access borrows while rendering; R2-005 and Q-137 hold it out of the row of the line the access is made in |
| `Fixit2` | `zax_row_next` only | the horizontal reload belongs to the next line's row |
| `Fixit1`, and `pputile.inc`'s coarse-X | neither | the end-of-line vertical increment and the pipeline's own walk along the line |
| end of `DoLine` | `zax_row_start = zax_row_next` | the line is over |

That is `zax-nes`'s `v_row_start` / `v_row_next` pair under another name, maintained by the same
rules, and it is what makes the two engines' background rows land on the same lines. Two plain
stores a site, no branch and no call, so a build with the capture switched off pays nothing
measurable for it.

### The MMC5 (lot FCEUX-6 step 5)

Entirely inside `zax/zaxtiles.cpp`: no `src/` file is touched, because FCEUX already keeps the
chip's whole effect on the PPU's fetches in the `MMC5Hack*` globals of `src/ppu.cpp` and offers
`FCEUPPU_GetCHR` as its own answer to "where does a background pattern come from under the hack
modes". Three things follow from that.

**Sprites come from the sprite bank set.** The MMC5 has one CHR bank set for the background and
one for the sprites, and `FetchSpriteData` reads through `MMC5SPRVPage` when `MMC5Hack` is on
(`src/ppu.cpp:1529-1532` and `:1582`). The capture read every pattern through `VPage`, so on an
MMC5 its sprite planes were the *background* banks'. **This was the one measured capture-class
difference left on mapper 5**, and fixing it made `mmc5test` (v2) record-identical to `zax-nes` at
every compared frame.

**Backgrounds go through `FCEUPPU_GetCHR`,** which covers `ExRAM` mode 1's per-tile 4 KiB bank,
the MMC5's background bank set, and plain `VPage` when no MMC5 is live — one call for every
board, and no behaviour of ours to keep in step with `pputile.inc`.

**The extended attributes and the vertical split** are `pputile.inc`'s own formulas, copied where
they cannot be called: mode 1's two palette bits out of the `ExRAM` byte at the tile's own
nametable offset, and the split's tile, attribute and `$5202` pattern page. Two places where
FCEUX and `zax-nes` genuinely disagree are **deliberately resolved in FCEUX's favour**, so that
the records keep describing the picture FCEUX draws (REQ-CORE-033) rather than a third picture
neither engine shows:

| | FCEUX | `zax-nes` |
|---|---|---|
| in CHR mode 1 with the split armed, the split covers | the **whole line** — `RefreshLine` computes `tochange` and then never reads it, `PPUT_MMC5SP` being defined outside the loop (`src/ppu.cpp:1214-1225`) | the `$5200` region only |
| `$5201`, the split's vertical scroll | whole tiles: `MMC5HackSPScroll = ($5201 >> 3) & 0x1F` (`src/boards/mmc5.cpp:569`) | pixels, the hardware's own unit |

Both make a game that uses either feature an **emulation** difference between the two engines
rather than a capture one, and `docs/progress/FCEUX-6.md` step 5 in the Zaxnes repository records
the choice with its measured cost. The MMC5's per-tile state needs no save and restore here,
unlike the MMC2/MMC4 latch: FCEUX keeps the split's row and column in the capture's own locals
rather than in board state, so there is nothing for the capture to leave behind — and
`the_tile_capture_does_not_change_what_fceux_draws` checks that on `mmc5test.nes` and
`mmc5exram.nes` by hashing 180 frames with the capture on and off.

**No ROM available in this session exercises either feature.** All four mapper-5 images in the two
ROM sets — `mmc5test` (both versions), `exram/mmc5exram.nes` and `other/firefly.nes` — stay in
`$5104` CHR mode 0, 2 or 3 with `$5200` at zero for 1 200 frames, so mode 1 and the split are
implemented to the requirement and measured to break nothing, but unproven in use. That is stated
here rather than dressed up.

### Battery-backed save memory (lot FCEUX-23 step 3)

`zax_battery_ram_size`, `zax_get_battery_ram` and `zax_set_battery_ram`, added to the C API —
**the only change of that lot, and it adds no patch to any FCEUX file**: all three live in
`zax/zaxfceux.cpp` and read the globals FCEUX already exports.

Zaxnes's `Engine` trait carries battery RAM, because a host that does not persist a game's save
loses the player's progress, and the C API had no way to reach it: FCEUX only ever reads and
writes a `.sav` **file**, from `FCEU_LoadGameSave`/`FCEU_SaveGameSave` (`src/cart.cpp:539-590`),
and the fork's build has no filesystem path to put one on.

The three calls hand over the bytes of that file without the file: the `SaveGame` buffers of
`currCartInfo`, concatenated in order, which is exactly what `FCEU_SaveGameSave` writes and what
`movie.cpp:992-1030` reads and writes for a movie's save-RAM block. So the layout is FCEUX's own
in two existing places, not a third invention.

Two limits, stated rather than worked around:

* `currCartInfo` is set by the iNES loader (`src/ines.cpp:1108`) and **not** by the UNIF one, so
  the three answer only for iNES / NES 2.0 images. Every ROM Zaxnes loads is one.
* a restore demands **exactly** the length the board registered. A save of another length belongs
  to another board, and writing its first bytes would corrupt the game rather than refuse it.

## What is in this directory

| File | What it is |
|---|---|
| `CMakeLists.txt` | builds the core alone as the static library `zaxfceux` — no Qt, no SDL, no Lua, no GUI, no debugger windows, no netplay transport, no AVI |
| `zaxfceux.h` / `zaxfceux.cpp` | the C ABI Zaxnes calls, and the only surface it may use: no C++ type and no exception crosses it, every buffer comes with its length |
| `zaxtiles.cpp` | the tile-record capture: the 8x8 records Zaxnes's 3D renderer needs, built by following Zaxnes's own capture rules, and the `zax_row_start` / `zax_row_next` pair `src/ppu.cpp` maintains for it |
| `zaxstubs.cpp` | the driver side of `src/driver.h` — the `FCEUD_*` functions and the handful of driver-owned globals (`pal_emulation`, `dendy`, `turbo`, …) that the core reads and writes |
| `scmrev.h` | stands in for the revision header `scripts/genGitHdr.bat` generates, so the build is reproducible and patches no FCEUX file to get there |
| `build-msvc.cmd`, `build-linux.sh` | the documented build commands |
| `zaxselftest.c` | a C program that links the library, which also proves the header is usable from C |

## Building

Nothing is downloaded and no submodule is needed. zlib is the core's one real dependency
(savestate compression, `.gz` ROMs, PNG screenshots): the system zlib is used when CMake finds
one, otherwise the copy FCEUX already vendors in `src/drivers/win/zlib` (1.1.4), exactly as
upstream's own CMake does.

**Windows x64 (MSVC)** — needs Visual Studio 2022 with the C++ and "CMake tools" components;
the script finds CMake, Ninja and `vcvars64.bat` inside it:

    zax\build-msvc.cmd                  rem -> build-msvc\zaxfceux.lib

**Linux x64 (g++)**:

    sh zax/build-linux.sh               # -> build-linux/libzaxfceux.a

Both were built from a clean build directory with exactly those commands (MSVC 14.43, CMake
3.30.5, Ninja; g++ 13.3, CMake 3.28.3, Ubuntu 24.04).

### Why static, and the `linkcheck` target

A static archive is what Rust links most simply, there is no DLL to ship beside the executable,
no `__declspec(dllexport)` on every entry point, and no loader-path problem on Android or
PortMaster later. FCEUX keeps the whole machine in file-scope globals, so there is one instance
per process either way and a shared object would buy no isolation.

But a static archive only resolves the objects something happens to reference, which is how a
whole set of missing driver stubs stayed invisible here at first. So the build also produces
`zaxfceux_linkcheck`, a **shared** library from the same sources (`-Wl,--no-undefined` on Linux,
`WINDOWS_EXPORT_ALL_SYMBOLS` on Windows): a shared object must resolve every symbol of every
object it contains, which is the real completeness proof. It is built and thrown away; what
Zaxnes links is the static `zaxfceux`.

## One instance per process

FCEUX keeps `GameInfo`, `RAM`, `PPU[]`, `XBuf`, the sound buffers and every board's state in
file-scope globals. The C API enforces what that implies rather than hoping for it: `create`
refuses a second live instance, and the Rust wrapper's handle is deliberately not `Sync`.
