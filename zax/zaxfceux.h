// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// The C ABI Zaxnes calls into FCEUX through, and the only surface it may use: no C++ type and no
// exception crosses it, every buffer comes with its length, and the header stands on its own
// (it includes nothing of FCEUX's, so the Rust side never sees an FCEUX header).
//
// THREADING AND INSTANCES. FCEUX keeps the whole machine in file-scope globals -- GameInfo, RAM,
// PPU[], XBuf, the sound buffers, and a block of statics in each of the ~270 board files. There
// is therefore exactly **one** emulator per process, and this API enforces it rather than hoping
// for it: `zax_create` refuses while an instance is live. Everything here must be called from one
// thread at a time; the handle may *move* between threads, but two threads must never be inside
// the library at once.

#ifndef ZAXFCEUX_H
#define ZAXFCEUX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// --------------------------------------------------------------------------------------------
// Return codes. Every call that can fail returns one of these; none of them can throw.
// --------------------------------------------------------------------------------------------

#define ZAX_OK                  0
#define ZAX_ERR_ALREADY_LIVE   -1  // zax_create with an instance already alive
#define ZAX_ERR_NO_INSTANCE    -2  // a call that needs an instance, with none created
#define ZAX_ERR_NO_ROM         -3  // a call that needs a loaded ROM, with none loaded
#define ZAX_ERR_BAD_ARGUMENT   -4  // a null pointer, a zero length, an out-of-range value
#define ZAX_ERR_LOAD_FAILED    -5  // the image is not a ROM FCEUX can load (see the log sink)
#define ZAX_ERR_BUFFER_TOO_SMALL -6  // the caller's buffer is too small; see the out length
#define ZAX_ERR_STATE_FAILED   -7  // a savestate could not be written or could not be read

// --------------------------------------------------------------------------------------------
// Regions. The values are FCEUX's own (driver.h:127: 0 NTSC, 1 PAL, 2 Dendy).
// --------------------------------------------------------------------------------------------

#define ZAX_REGION_NTSC  0
#define ZAX_REGION_PAL   1
#define ZAX_REGION_DENDY 2

// --------------------------------------------------------------------------------------------
// How power-on fills the 2 KiB of work RAM. FCEUX records this in a `.fm2` movie header
// (`RAMInitOption`, movie.cpp:432) because a movie only replays if the RAM it started from is
// reproduced, so playing a movie means setting what its header says. The values are FCEUX's own
// (fceu.cpp:968).
// --------------------------------------------------------------------------------------------

#define ZAX_RAM_INIT_DEFAULT   0  // FCEUX's default fill
#define ZAX_RAM_INIT_FF        1  // all $FF
#define ZAX_RAM_INIT_00        2  // all $00
#define ZAX_RAM_INIT_RANDOM    3  // seeded from zax_set_ram_init's `seed`

// --------------------------------------------------------------------------------------------
// Diagnostics
// --------------------------------------------------------------------------------------------

// A line of diagnostics from the core, including the reason a ROM was refused. `text` is
// NUL-terminated and owned by the library; copy it if you keep it.
typedef void (*zax_log_fn)(void *user, const char *text);

// Installs (or, with a null sink, removes) the receiver of the core's diagnostics. Safe to call
// before any instance exists; not safe to call while a frame is running.
//
// The core writes its diagnostics in fragments rather than lines -- a ROM's MD5 arrives as
// sixteen separate two-character calls -- so they are accumulated and the sink is handed one
// whole line at a time, without its newline.
void zax_set_log_sink(zax_log_fn sink, void *user);

// Hands the sink whatever is buffered but not yet newline-terminated. `zax_load_rom` and
// `zax_set_log_sink` call it themselves; a caller only needs it to drain the buffer at a moment
// of its own choosing.
void zax_flush_log(void);

// The library's version: the FCEUX version it forks and the build's configuration.
// NUL-terminated, static storage, never null.
const char *zax_version(void);

// --------------------------------------------------------------------------------------------
// The instance
// --------------------------------------------------------------------------------------------

// Creates the one emulator instance and initialises the core. Returns ZAX_OK, or
// ZAX_ERR_ALREADY_LIVE if one is already alive -- see the threading note at the top.
int32_t zax_create(void);

// Destroys the instance: closes any game, frees the core's buffers. Idempotent.
void zax_destroy(void);

// Whether an instance is alive (1) or not (0).
int32_t zax_is_live(void);

// --------------------------------------------------------------------------------------------
// The game
// --------------------------------------------------------------------------------------------

// Loads a ROM from memory: `image`/`image_len` are the iNES or NES 2.0 bytes, and `name` is the
// file name FCEUX reports and uses together with the image's MD5 to look the cartridge up in its
// own database (`ines-correct.h`). Nothing is read from or written to the filesystem.
//
// On success the machine is powered on, as FCEUI_LoadGame leaves it. On failure nothing is
// loaded and the reason has gone to the log sink.
int32_t zax_load_rom(const uint8_t *image, size_t image_len, const char *name);

// Closes the loaded game, if any. Idempotent.
void zax_close_rom(void);

// Whether a game is loaded (1) or not (0).
int32_t zax_has_rom(void);

// Power-cycles (zax_power) or taps the reset line (zax_reset) of the loaded machine.
int32_t zax_power(void);
int32_t zax_reset(void);

// The region in force, as a ZAX_REGION_* value, or ZAX_ERR_NO_INSTANCE.
int32_t zax_get_region(void);

// Sets the region. Call it before loading if you want to override what the ROM asked for:
// loading applies the ROM's own detected region.
int32_t zax_set_region(int32_t region);

// How power-on fills the work RAM, and the seed ZAX_RAM_INIT_RANDOM uses. Takes effect at the
// next power-on, so set it before loading. This is what a `.fm2` header carries; playing a movie
// back faithfully means passing it the movie's two values.
int32_t zax_set_ram_init(int32_t option, int32_t seed);

// --------------------------------------------------------------------------------------------
// A frame
// --------------------------------------------------------------------------------------------

#define ZAX_SCREEN_WIDTH  256
#define ZAX_SCREEN_HEIGHT 240

// The buttons of the two pads for the next frame: *A, B, Select, Start, Up, Down, Left, Right*
// from bit 0 to bit 7 of each byte, which is the order both FCEUX and Zaxnes shift them out in.
// `pad1` and `pad2` are the two ports. Latched by the next zax_run_frame.
int32_t zax_set_input(uint8_t pad1, uint8_t pad2);

// Runs exactly one frame. Afterwards the picture, the emphasis bits and the frame's audio are
// available from the three calls below.
int32_t zax_run_frame(void);

// How many frames have been run since power-on, or a negative error.
int64_t zax_frame_count(void);

// Copies the frame's picture into `out`: ZAX_SCREEN_WIDTH * ZAX_SCREEN_HEIGHT bytes, one NES
// colour index (0 to 63) per pixel, row-major with no padding. `out_len` must be at least
// 256*240; a smaller buffer gets ZAX_ERR_BUFFER_TOO_SMALL and is left alone.
//
// FCEUX's own frame buffer reserves indices 0-63 for overlay colours and shifts the palette by
// whole blocks of 64 for the emphasis variants (video.cpp:60-64); this call has already masked
// that off, so what arrives is the plain index. The per-pixel emphasis bits are separate, below.
int32_t zax_get_frame_indices(uint8_t *out, size_t out_len);

// Copies the frame's per-pixel emphasis bits into `out`, same geometry and same length rule:
// one byte a pixel, bits 0-2 being the $2001 emphasis bits (red, green, blue) in force when that
// pixel was drawn, 0 for no emphasis.
int32_t zax_get_frame_emphasis(uint8_t *out, size_t out_len);

// Sets the audio sample rate in Hz. FCEUX supports 44100, 48000 and 96000; 0 disables sound.
// Anything else gets ZAX_ERR_BAD_ARGUMENT.
int32_t zax_set_sample_rate(int32_t rate);

// The sample rate in force, or a negative error.
int32_t zax_get_sample_rate(void);

// Copies the samples the last frame produced into `out` and returns **how many samples were
// written**, or a negative error. Mono, one `int16_t` a sample, signed, host byte order; a frame
// at 48 kHz yields about 800. If `out_len` is smaller than the frame produced, the first
// `out_len` samples are written and the rest are dropped -- the core's buffer does not carry
// over, so there is nothing to read twice.
int32_t zax_get_audio(int16_t *out, size_t out_len);

// --------------------------------------------------------------------------------------------
// Tile records, for Zaxnes's 3D renderer (lot FCEUX-1 step 6 — a prototype)
//
// The 3D renderer does not draw the picture above; it needs the 8x8 **tiles** the frame was made
// of. FCEUX has nothing of the sort, so `zax/zaxtiles.cpp` adds it, following Zaxnes's own
// capture rules so that the two engines' records are comparable. Read that file for what is
// exact, what is approximate and what is missing.
// --------------------------------------------------------------------------------------------

#define ZAX_TILE_MIRROR_H   0x01  // bit 6 of the OAM attribute; never set on a background tile
#define ZAX_TILE_MIRROR_V   0x02  // bit 7 of the OAM attribute; never set on a background tile
#define ZAX_TILE_HIDDEN     0x04  // bit 5, "behind the background"; never set on a background tile
#define ZAX_TILE_BACKGROUND 0x08  // set for a background tile, clear for a sprite

// One 8x8 tile of a frame. The layout is Zaxnes's `TileRecord` field for field.
typedef struct zax_tile_record {
    // The sixteen CHR bytes, **flips not applied**: the byte of row r (0 = top) occupies bits
    // 8r..8r+7, and inside that byte bit 7 is the leftmost pixel. The colour of the source pixel
    // at (column c, row r) is bit(plane0, 8r+7-c) + 2*bit(plane1, 8r+7-c), 0 being transparent.
    uint64_t plane0;
    uint64_t plane1;
    int16_t x;        // screen x of the top-left pixel: -7..255 background, 0..255 sprite
    int16_t y;        // screen y of the top-left pixel: -1..238 background, 1..239 sprite
    int32_t index;    // background: row * 33 + column. Sprite: the OAM number, +64 for the
                      // lower half of an 8x16 one
    uint8_t flags;    // the ZAX_TILE_* bits above
    uint8_t palette;  // sub-palette, 0 to 3
} zax_tile_record;

// Receives one frame's records, in capture order: chronological by line, and for one band the
// sprites before the background row. `records` and `palette` are owned by the library and valid
// only for the duration of the call — copy what you keep. `palette` is the 32 bytes of
// $3F00-$3F1F, each a NES colour index 0 to 63.
typedef void (*zax_tiles_fn)(void *user, const zax_tile_record *records, size_t count,
    const uint8_t *palette);

// Installs (or, with a null sink, removes) the receiver of the frame's tile records. With no sink
// installed **nothing is captured at all**: the two per-scanline hooks return immediately, so a
// caller that only wants the picture pays nothing for this.
void zax_set_tile_sink(zax_tiles_fn sink, void *user);

// Whether a tile sink is installed (1) or not (0).
int32_t zax_tiles_enabled(void);

// --------------------------------------------------------------------------------------------
// Savestates
// --------------------------------------------------------------------------------------------

// An upper bound on what zax_save_state writes for the game currently loaded, so a caller can
// size a buffer once and reuse it. Negative on error.
int32_t zax_state_size_hint(void);

// Writes a savestate into the caller's buffer. On success returns ZAX_OK and `*out_len` is the
// number of bytes written. If the buffer is too small, returns ZAX_ERR_BUFFER_TOO_SMALL and
// `*out_len` is the size that would have been needed; `out` is untouched.
//
// The state is written uncompressed: zlib compression would make a rollback snapshot cost more
// than it saves, and Zaxnes compresses nothing in its own.
int32_t zax_save_state(uint8_t *out, size_t out_len, size_t *written);

// Loads a savestate from the caller's buffer. The bytes must be those zax_save_state wrote for
// the *same* ROM; FCEUX checks what it can and refuses the rest with ZAX_ERR_STATE_FAILED, in
// which case the machine may be left mid-way and should be powered on again.
int32_t zax_load_state(const uint8_t *data, size_t data_len);

// --------------------------------------------------------------------------------------------
// Memory, for Lua profiles and achievements
// --------------------------------------------------------------------------------------------

// Reads one byte of the CPU address space *without side effects*: no bank switch is triggered,
// no register is clocked, which is what a watch expression needs. Returns the byte (0 to 255) or
// a negative error.
int32_t zax_read_memory(uint16_t address);

// Writes one byte of the CPU address space as the CPU would, side effects included.
int32_t zax_write_memory(uint16_t address, uint8_t value);

// Zaxnes lot CHEATS: the Game Genie's codes, as FCEUX's substitute cheats. The CPU reads `value`
// at `address` while the cartridge holds `compare` there, or always when `compare` is -1. The
// list replaces the one before; zero patches remove them all. A new ROM starts without any.
typedef struct zax_read_patch
{
	uint16_t address;
	uint8_t value;
	int16_t compare;
} zax_read_patch;

int32_t zax_set_read_patches(const zax_read_patch* patches, size_t count);

// --------------------------------------------------------------------------------------------
// Battery-backed save memory
// --------------------------------------------------------------------------------------------
//
// The same bytes, in the same order, that FCEU_SaveGameSave writes to a `.sav` file
// (cart.cpp:539-562): the SaveGame buffers of the current cart, concatenated. A host that
// persists a game's save therefore reads and writes exactly what FCEUX itself would, and none of
// the three calls touches a file.
//
// `currCartInfo` is set by the iNES loader (ines.cpp:1108); a UNIF image leaves it as the last
// value, so these three answer only for iNES/NES 2.0 images, which is what every ROM Zaxnes
// loads is. That restriction is stated rather than worked around.

// Bytes the current cart's battery-backed memory occupies, 0 when it has none: no ROM loaded, no
// battery, or no buffer registered by the board. Negative on error.
int32_t zax_battery_ram_size(void);

// Copies the battery-backed memory into `out`. Returns the number of bytes written, 0 when the
// cart has none, ZAX_ERR_BUFFER_TOO_SMALL when `out_len` is below zax_battery_ram_size(), or
// another negative error.
int32_t zax_get_battery_ram(uint8_t *out, size_t out_len);

// Restores battery-backed memory saved by zax_get_battery_ram. `data_len` must equal
// zax_battery_ram_size() exactly, so that a save belonging to another board is refused rather
// than half-applied; ZAX_ERR_BAD_ARGUMENT otherwise. Returns the number of bytes written, or 0
// when the cart has no battery, in which case nothing is written.
int32_t zax_set_battery_ram(const uint8_t *data, size_t data_len);

// --------------------------------------------------------------------------------------------
// `.fm2` movie playback (lot FCEUX-48 step 3)
// --------------------------------------------------------------------------------------------
//
// Through FCEUX's **own** movie mode (`src/movie.cpp`), and that is not a convenience:
// `PowerNES` reseeds the random RAM fill from `rand()` on every power-on *unless a movie is
// active* (fceu.cpp:1031-1039), so a movie's `RAMInitSeed` can only be honoured from inside
// movie mode. Feeding a movie's inputs frame by frame through zax_set_input would replay a
// different machine.
//
// Everything else follows from FCEUX's own load path (`FCEUI_LoadMovie`): the movie's header
// decides the region (`palFlag`), the RAM initialisation (`RAMInitOption`/`RAMInitSeed`), the
// port devices, and whether the machine starts from power-on or from a savestate the movie
// carries. Playback then overrides whatever zax_set_input was given, FCEUX's
// `FCEUMOV_AddInputState` loading each frame's record over the logical pad state
// (movie.cpp:1245-1258).
//
// A movie whose header asks for something this build cannot do is **refused**, not played wrong.
// zax_movie_inspect is how a host finds out which thing it is.

#define ZAX_ERR_MOVIE_FORMAT      -8  // not a version-3 `.fm2`, or truncated
#define ZAX_ERR_MOVIE_ROM         -9  // recorded on another ROM (romChecksum mismatch)
#define ZAX_ERR_MOVIE_UNSUPPORTED -10 // the header asks for something this build cannot do
#define ZAX_ERR_NO_MOVIE          -11 // a call that needs a movie, with none loaded

// What zax_movie_mode reports. The values are not FCEUX's `EMOVIEMODE` bits: only playback
// exists here, recording and the TAS editor being out of this library.
#define ZAX_MOVIE_NONE     0  // no movie loaded
#define ZAX_MOVIE_PLAYING  1  // a movie is loaded and has frames left
#define ZAX_MOVIE_FINISHED 2  // a movie is loaded and has run out of frames

// A movie's header, as zax_movie_inspect reads it without touching the machine. The port fields
// carry FCEUX's own device numbers (git.h: `ESI` for the two pads, `ESIFC` for the expansion
// port), so that a refusal can name the device the movie wants.
typedef struct
{
	int32_t version;          // the `.fm2` format version; 3, a movie being refused otherwise
	int32_t frames;           // input records in the movie, which is its length
	int32_t region;           // ZAX_REGION_PAL when `palFlag` is set, ZAX_REGION_NTSC otherwise
	int32_t ram_init_option;  // ZAX_RAM_INIT_*
	int32_t ram_init_seed;    // only meaningful with ZAX_RAM_INIT_RANDOM
	int32_t new_ppu;          // 1 when the header asks for FCEUX's new PPU
	int32_t fds;              // 1 when the movie is of a Famicom Disk System game
	int32_t fourscore;        // 1 when four pads are logged per frame
	int32_t microphone;       // 1 when the Famicom microphone is logged
	int32_t port0;            // `ESI`: 1 is SI_GAMEPAD, the only one supported here
	int32_t port1;            // likewise
	int32_t port2;            // `ESIFC`: 0 is SIFC_NONE, the only one supported here
	int32_t from_savestate;   // 1 when the movie carries a savestate to start from
	int32_t from_saveram;     // 1 when it carries battery RAM to start from
	int32_t rerecord_count;   // the header's own figure, for a host that wants to show it
	uint8_t rom_md5[16];      // the movie's `romChecksum`; all zero when it states none
	int32_t rom_md5_known;    // 1 when `rom_md5` is stated, 0 when the movie gives none
	int32_t rom_md5_matches;  // 1 when it is the loaded ROM's, 0 when not, -1 when unknown
} zax_movie_info;

// Reads the header of the `.fm2` in `data` into `*out` without touching the machine: no movie is
// loaded, no power-on happens, and a movie already playing is undisturbed. ZAX_OK, or
// ZAX_ERR_MOVIE_FORMAT when it is not a version-3 `.fm2`, or ZAX_ERR_BAD_ARGUMENT.
//
// `rom_md5_matches` needs a loaded ROM to be 1 or 0; with none it is -1, as it is for a movie
// that states no checksum. An instance is required, FCEUX's parser being part of the library.
int32_t zax_movie_inspect(const uint8_t *data, size_t data_len, zax_movie_info *out);

// Loads the `.fm2` in `data` and starts playing it from its own beginning: the machine is
// re-powered (or restored from the movie's savestate) with the region and the RAM fill the
// header asks for, and the next zax_run_frame plays frame 0.
//
// Refuses rather than playing something else:
//
//   ZAX_ERR_MOVIE_FORMAT       not a version-3 `.fm2`, or truncated
//   ZAX_ERR_MOVIE_ROM          `romChecksum` is stated and is not the loaded ROM's
//   ZAX_ERR_MOVIE_UNSUPPORTED  `FDS`, `NewPPU`, `fourscore`, `microphone`, or a port device
//                              other than a standard pad on each of the two pad ports with
//                              nothing on the expansion port
//   ZAX_ERR_NO_ROM             no ROM loaded: a movie plays a cartridge, not nothing
//
// On any refusal the machine is left exactly as it was.
int32_t zax_movie_play(const uint8_t *data, size_t data_len);

// Stops playback and unloads the movie. The machine keeps running from where it is, which is
// FCEUX's own behaviour; a host that wants the game from the start calls zax_power after.
// ZAX_OK even with no movie loaded, so that stopping twice is not an error.
int32_t zax_movie_stop(void);

// ZAX_MOVIE_NONE, ZAX_MOVIE_PLAYING or ZAX_MOVIE_FINISHED; negative on error.
int32_t zax_movie_mode(void);

// Input records in the loaded movie, or ZAX_ERR_NO_MOVIE.
int64_t zax_movie_length(void);

// The frame of the movie the next zax_run_frame will play -- FCEUX's `currFrameCounter`, which is
// the movie's own clock and not zax_frame_count's. Equal to zax_movie_length() once playback has
// finished. ZAX_ERR_NO_MOVIE with no movie loaded.
int64_t zax_movie_frame(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // ZAXFCEUX_H
