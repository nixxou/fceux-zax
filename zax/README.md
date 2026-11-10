# `zax/` — FCEUX's emulation core as a library for Zaxnes

This is a fork of [FCEUX](https://github.com/TASEmulators/fceux), made for
[Zaxnes](https://github.com/) — an NES emulator that renders games in 3D — so that FCEUX can be
offered as a **second emulation engine** beside Zaxnes's own core, chosen per game.

Everything new is in this directory. Five of the six patched FCEUX files are patched only so that
the core can be compiled **without any driver at all**, so that a ROM or a movie can be loaded
from memory rather than from a path, and so that the tile records Zaxnes's 3D renderer needs can
be captured; none of that changes how FCEUX emulates. The sixth is a fix to a defect of FCEUX's
own, written to be submitted upstream (`src/ines.cpp`, see "The CHR-RAM overflow").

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

Six files in `src/`. Five of them are adaptations, every change marked with a `// ZAX:` comment;
the sixth is a **bug fix in FCEUX itself** and is deliberately *not* marked, so that it can be
submitted upstream as it stands (see "The CHR-RAM overflow" below):

| File | Change | Why |
|---|---|---|
| `src/types.h:147` | adds `&& !defined(ZAX_FCEUX_CORE)` to the condition that auto-defines `__WIN_DRIVER__` | `WIN32` is defined by any MSVC build, so without this the whole **Windows GUI** branch of `fceu.cpp`, `input.cpp`, `state.cpp` and `video.cpp` compiled into the "no GUI" library and called into dialogs that do not exist |
| `src/fceu.cpp:78` | a `ZAX_FCEUX_CORE` branch in the driver-header `#if`, taking `driver.h` and `extern int pal_emulation` directly | every other build includes one of `drivers/{win,Qt,sdl}`'s headers there; this is what lets `fceu.cpp` compile with none of them. `driver.h` and `pal_emulation` are the only two things it was getting through that include and nowhere else |
| `src/fceu.cpp:437` | a consumed-once `FCEUFILE *zax_rom_override`, checked where `FCEUI_LoadGameVirtual` opens its path | Zaxnes hands the core ROM **bytes**, never a path — it has already read, decompressed and possibly patched the image. Everything after that one point, including the `FCEU_fclose` that takes ownership, is FCEUX's own load path untouched |
| `src/boards/mmc2and4.cpp` | three accessors for the MMC2/MMC4 `$FD`/`$FE` latch: read it, put it back, and move it on as one pattern fetch would | the capture walks a captured line in display order with the latch moving tile by tile and puts the real latch back afterwards (REQ-CORE-039 and REQ-CORE-033). `latch0` and `latch1` are file-static here, which is why the accessors are too. All three answer "not this board" unless `PPU_hook` is this board's own hook, which `ResetGameLoaded` guarantees is exact |
| `src/ppu.cpp` (7 places) | the tile capture's two call sites in `DoLine` — the sprites at the start of the line, the background row at the end — plus five one-line updates of the `zax_row_start` / `zax_row_next` pair, and the declarations of all of it | the tile-record capture Zaxnes's 3D renderer needs and FCEUX has no notion of. The two calls read PPU state only, touch no emulation state, and return at once when no tile sink is installed — which is the default. See the next section for the pair |
| `src/movie.cpp:1039-1073` | a consumed-once `FCEUFILE *zax_movie_override`, checked where `FCEUI_LoadMovie` opens its path | the same thing the ROM override above does, for a movie: Zaxnes hands the core `.fm2` **bytes**, never a path, and this build has no filesystem at all. Everything after that one point, including the `delete fp` that takes ownership, is FCEUX's own movie load untouched |
| `src/ines.cpp:1217-1234` | the iNES loader's CHR-RAM allocation is padded to **8 KiB** | an upstream heap-buffer-overflow reachable from a cartridge image. The section "The CHR-RAM overflow" below is the whole diagnosis |

Nothing else in FCEUX is touched. In particular the CPU, both PPUs, the APU, the ~270 boards,
cartridge loading, save-states and movie playback are byte-for-byte upstream's — the `ppu.cpp`
change adds calls and assignments to two variables of ours, and removes nothing. The proof is
that `zaxselftest` reports the same digests it reported before the change: on `nestest.nes` over
60 frames, pixels `e455081e6a3eefe9`, emphasis `d395e456e4e72325`, audio `7fc10a9ce4ed8fcd` over
47 917 samples, on Windows and on Linux — and those are still exactly the digests after the
`ines.cpp` fix, which changes **nothing** for an image whose CHR-RAM is 8 KiB or larger and which
every other image in reach is.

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

### `.fm2` movie playback (lot FCEUX-48 step 3)

Six calls on the C API — `zax_movie_inspect`, `zax_movie_play`, `zax_movie_stop`,
`zax_movie_mode`, `zax_movie_length`, `zax_movie_frame` — over **FCEUX's own movie mode**
(`src/movie.cpp`), with one patch: the `zax_movie_override` row of the table above.

**Why FCEUX's movie mode and not our own frame feeding.** `PowerNES` reseeds the random RAM fill
from `rand()` on every power-on *unless a movie is active* (`src/fceu.cpp:1031-1039`), so a movie's
`RAMInitSeed` can only be honoured from inside movie mode. That is not a quirk to work around: it
is why a movie replays at all. Everything else then follows from `FCEUI_LoadMovie` — the header's
`palFlag`, `RAMInitOption`/`RAMInitSeed`, the port devices and whether the machine starts from
power-on or from a savestate the movie carries — and `FCEUMOV_AddInputState` loads each frame's
record over the logical pad state (`movie.cpp:1245-1258`), so playback overrides whatever
`zax_set_input` was given without the API having to do anything.

**What is refused rather than played wrong**, judged from the header *before* anything is
committed (`FCEUI_LoadMovie` re-powers the machine as its third act, so a refusal after it would
leave the game restarted):

| | why |
|---|---|
| `FDS 1` | this build loads iNES images and has no disk-system BIOS |
| `NewPPU 1` | `newppu` is 0 here, and the tile capture does nothing there in any case |
| `fourscore 1` | four pads are logged a frame; the API drives two |
| `microphone 1` | a third input the API has no word for |
| `port0`/`port1` other than `SI_GAMEPAD` or `SI_NONE`, or `port2` other than `SIFC_NONE` | anything else is a device this API has no word for, so the movie's records would be replayed against a standard pad. **`SI_NONE` is accepted** on either pad port, and that matters: a one-player `.fm2` records `port1 0` for the empty socket, which is the common case rather than an exotic one |
| a stated `romChecksum` that is not `GameInfo->MD5` | it is a movie of another game |

A movie that states no checksum at all is played: claiming nothing is not claiming the wrong
thing.

**Two things the fork adds beyond FCEUX's own load**, both because FCEUX asks its *driver* to do
them and this build's driver is a stub.

The **ports**: after a successful load, `zax_movie_play` installs the devices the header asks for
on the two pad ports. FCEUX does this through `FCEUD_SetInput` (`movie.cpp:1116`), a no-op here,
so without it a movie recording `port1 0` -- which every one-player `.fm2` does -- would be
replayed with this API's own pad still on port 2, and a game that reads that port would see
buttons the movie never recorded. `zax_movie_stop` puts the two standard pads back, so the host
drives the game again.

The **region**: after a successful load, `zax_movie_play` re-asserts it with `FCEUI_SetRegion`,
for the same reason lot FCEUX-23 step 8 had to do the same to the ROM load path. `FCEUI_LoadMovie` applies `palFlag` through `FCEUI_SetVidSystem`, which reaches
the **emulation** — `PAL`, the scanline counts, the sound — but not `pal_emulation`, the
driver-owned global `FCEUI_GetRegion` reads, so without this the API would report the *previous*
game's region while the machine ran at the movie's.

**Two behaviours of FCEUX's movie clock** that are its own and are recorded because a host has to
know them (both pinned by `fceux_movie_tests.rs` in the Zaxnes repository):

* `FinishPlayback` runs at the **top** of a frame, not the bottom of the last one
  (`movie.cpp:1245-1250`), so after a movie's last frame the mode is still `MOVIEMODE_PLAY` and
  becomes `MOVIEMODE_FINISHED` only when another frame is asked for;
* `currFrameCounter++` (`movie.cpp:1329`) is **unconditional** while a movie is loaded, so the
  clock goes on counting past the end. "Over" is `frame >= length`.

### The CHR-RAM overflow (lot FCEUX-48 step 1)

This is the one change in `src/` that is **not** an adaptation: it is a bug in FCEUX, present
upstream, and the fix is written so that it can be submitted there as it stands — which is why it
carries no `// ZAX:` marker, only a comment saying why.

**What happens.** `setchr8()` (`src/cart.cpp:262-274`) points all eight 1 KiB `VPage` slots at one
*linear* 8 KiB window from the chip base:

    V &= CHRmask8[r];
    for (x = 7; x >= 0; x--) VPageR[x] = &CHRptr[r][V << 13];

and `SetupCartCHRMapping` (`src/cart.cpp:126-139`) computes `CHRmask8 = (size >> 13) - 1` and then
**clamps it to 0** when that underflows. So for a chip smaller than 8 KiB the window is still 8 KiB
wide while the buffer is not, and every PPU access to `$0400-$1FFF` is outside it. `setchr4` and
`setchr2` clamp the same way below 4 KiB and 2 KiB. (For any size at or above the window, the mask
is sound even when the size is not a power of two: `V <= (size >> n) - 1` gives
`(V + 1) << n <= size`.)

**Where a chip that small comes from.** Only one place: the iNES loader's NES 2.0 branch
(`src/ines.cpp:1215`), `CHRRAMSize = battery_vram_size + vram_size`, where byte 11 encodes each as
`64 << shift` and may therefore declare as little as 64 bytes. The loader padded the allocation to
**1 KiB** — its own comment said the padding was there "to prevent malicious access from NES
software" — which is `VPage`'s *granularity* but not the width of the window `setchr8` installs.

`other/oam3.nes` of `nes-test-roms` is such an image: mapper 7 (ANROM, which calls `setchr8`),
NES 2.0, 1 KiB of declared CHR-RAM. ASan, on the Linux build, before the fix:

    heap-buffer-overflow, WRITE of size 1
      #0 B2007   src/ppu.cpp:1008
      #1 WrMem   src/x6502.cpp:173
    0 bytes after a 1024-byte region allocated by iNES_Init, src/ines.cpp:1220

**The fix.** Pad the allocation to 8 KiB, and leave everything else alone — the declared size still
goes to `SetupCartCHRMapping` and to `AddExState`, and `FCEU_MemoryRand` still fills exactly the
declared size. That matters for three reasons, all of which a different-looking fix would break:

* **movies and savestates are unaffected.** `FCEU_MemoryRand` draws one `xoroshiro128plus` value
  per byte under `RAMInitOption` 3, so filling the declared size consumes exactly the values it
  consumed before; and `AddExState(VROM, CHRRAMSize, …)` keeps the `CHRR` block at its old length;
* the padding is `memset` to zero and is never read back as cartridge data;
* passing the padded size to `SetupCartCHRMapping` instead — the apparent one-line fix, and the one
  the earlier diagnosis in Zaxnes's design note proposed — would **not** fix it (`CHRmask8` is still
  0 for an 8 KiB chip) and *would* change how a sub-8 KiB chip mirrors under `setchr1`/`setchr2`.

**What it is not.** The fix makes the access safe, not accurate: above the declared size the PPU now
sees the zero padding, where the hardware (and `zax-nes`) would mirror the chip. Making `setchr8`
mirror per slot is a change to a function every board uses and an emulation decision; it is not
needed to close the memory error, and it is not taken here.

**Everywhere else CHR-RAM is registered** was checked by reading, and none of it has the same
defect:

| Where | Size | Addressed by | Verdict |
|---|---|---|---|
| `src/unif.cpp:535-547` | 8, 16, 32, 128 or 256 KiB — **8 KiB is the floor** | anything | safe, and `UNIFGI`'s `memset(UNIFchrrama, 0, 8192)` on power is in bounds for the same reason |
| `src/fds.cpp:970-973` | 8 KiB | `setchr8` | safe |
| `src/boards/77.cpp:69` | 6 KiB, chip `0x10` | `setchr2r`, `setchr4r` | safe: `CHRmask2 = 2` and `CHRmask4 = 0` keep both windows inside 6 KiB |
| `src/boards/mmc3.cpp` mappers 74, 165, 191, 192, 194, 195 | 2 or 4 KiB, chip `0x10` | `setchr1r` only | safe: `CHRmask1` is 1 or 3 |
| `src/boards/252.cpp`, `253.cpp` | 2 KiB, chip `0x10` | `setchr1r` only | safe |
| `src/boards/n106.cpp:419` | `NTARAM`, 2 KiB, chip `0x10` | `setchr1r` only | safe |
| `185.cpp`, `sheroes.cpp`, `super24.cpp`, `mmc1.cpp`, `15.cpp`, `addrlatch.cpp`, `et-100`, `et-4320`, `fk23c`, `199`, `168`, `cheapocabra`, `__dummy_mapper`, `coolboy`, `coolgirl`, `vrc5`, `sb-2000`, `fceu.cpp:1572` | 8 KiB or more, or a window of an already larger buffer | anything | safe |

**After the fix**, verified rather than assumed:

* `oam3.nes` runs **3 000 frames clean under ASan** (it faults at about frame 300 without it), and
  `zaxfceux_selftest` now prints the same digests for it on Windows (MSVC) and Linux — which it
  could not before, the overflow having read whatever the allocator happened to put there;
* `nestest.nes` over 60 frames is digest-for-digest the figures above, state hint and length
  included;
* of the 446 iNES images in the three ROM sets this work has access to, **exactly one** declares a
  NES 2.0 CHR-RAM under 8 KiB, and it is `oam3.nes`. Nothing else can have moved.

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
