// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// The implementation of the C API of `zaxfceux.h`. Everything here is a thin layer over FCEUX's
// own `FCEUI_*` entry points: this file decides nothing about emulation, it only translates
// between the C ABI and FCEUX's C++ globals, and holds the little state the API itself needs
// (whether an instance is live, the input word the core reads through a pointer, the frame
// counter, and the last frame's sound buffer).
//
// No exception may cross the ABI, so every entry point that touches C++ is wrapped: the
// `ZAX_GUARD` macro catches everything and reports it as an error code.

#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "types.h"
#include "version.h"
#include "fceu.h"
#include "git.h"
#include "driver.h"
#include "file.h"
#include "emufile.h"
#include "state.h"
#include "video.h"
#include "sound.h"
#include "ppu.h"
#include "debug.h"
#include "movie.h"
#include "cart.h"
#include "cheat.h"

#include "zaxfceux.h"

// Set in src/fceu.cpp by the one ZAX patch of the load path: an FCEUFILE put here is used by the
// next FCEUI_LoadGame instead of opening a path, and is consumed by it.
extern FCEUFILE *zax_rom_override;

// RAM initialisation, which FCEUX records in a `.fm2` header (fceu.cpp:919-920).
extern int RAMInitOption;
extern int RAMInitSeed;

// FCEUX's on-screen display. `vidGuiMsgEna` (video.cpp:75) is what gives a message its 180-frame
// life (video.cpp:404-406); with it false `guiMessage.howlong` stays 0 and DrawMessage draws
// nothing. `movieSubtitles` (fceu.cpp:116) is the other thing FCEU_PutImage can write into the
// frame. Both are off here -- see zax_create.
extern bool vidGuiMsgEna;
extern bool movieSubtitles;

// The tile-record capture of zax/zaxtiles.cpp. The two per-scanline hooks it exposes are called
// from ppu.cpp's DoLine; these three bracket the frame.
void zax_tiles_begin_frame(void);
void zax_tiles_end_frame(void);

namespace {

bool g_live = false;
int64_t g_frames = 0;

// The core reads the pads through a pointer it keeps (`FCEUI_SetInput`, input.cpp:629-634) and
// dereferences once a frame as a uint32: bits 0-7 are pad 1 and bits 8-15 pad 2, which is the
// layout `UpdateGP` expects for the two ports (input.cpp:246-269). It must outlive every frame,
// hence file scope.
uint32 g_pads = 0;

// The last frame's samples, as FCEUI_Emulate handed them over.
const int32 *g_sound = nullptr;
int32 g_sound_len = 0;

// What the API publishes as the sample rate. FSettings.SndRate is the core's own copy; this
// mirrors it so that `zax_get_sample_rate` answers before a game is loaded too.
int32_t g_rate = 48000;

} // namespace

// Nothing may propagate out of a C entry point. Every one of them that can touch C++ is wrapped
// in this.
#define ZAX_GUARD(body)                                  \
	try                                                  \
	{                                                    \
		body                                             \
	}                                                    \
	catch (const std::exception &error)                  \
	{                                                    \
		FCEUD_PrintError(error.what());                  \
		return ZAX_ERR_LOAD_FAILED;                      \
	}                                                    \
	catch (...)                                          \
	{                                                    \
		FCEUD_PrintError("unknown error in the core");   \
		return ZAX_ERR_LOAD_FAILED;                      \
	}

const char *zax_version(void)
{
	static char version[128] = {};
	if (version[0] == '\0')
	{
		snprintf(version, sizeof(version), "zaxfceux (FCEUX %d.%d.%d core, %s)",
			FCEU_VERSION_MAJOR, FCEU_VERSION_MINOR, FCEU_VERSION_PATCH,
#if defined(NDEBUG)
			"release"
#else
			"debug"
#endif
		);
	}

	return version;
}

// --------------------------------------------------------------------------------------------
// The instance
// --------------------------------------------------------------------------------------------

int32_t zax_create(void)
{
	// One per process, and this is where that is enforced. FCEUX's machine is a set of
	// file-scope globals (GameInfo, RAM, PPU[], XBuf, the sound buffers, a block of statics in
	// each board file); a second instance would be the same machine under another name.
	if (g_live)
	{
		return ZAX_ERR_ALREADY_LIVE;
	}

	ZAX_GUARD(
		if (!FCEUI_Initialize())
		{
			return ZAX_ERR_LOAD_FAILED;
		}

		g_live = true;
		g_frames = 0;
		g_pads = 0;
		g_sound = nullptr;
		g_sound_len = 0;

		FCEUI_Sound(g_rate);
		// The 8-sprite limit stays on: it is what the hardware does, and the comparison with
		// Zaxnes's core is only meaningful between two machines with the same rule.
		FCEUI_DisableSpriteLimitation(0);
		FCEUI_SetRenderPlanes(true, true);

		// **No on-screen display.** FCEU_PutImage runs at the end of every frame (fceu.cpp:840)
		// and draws FCEUX's own message text straight into XBuf -- "Power on", "Reset", "NTSC
		// mode set" -- for 180 frames each. A host that takes the frame for its own compositing
		// must not be handed emulator captions baked into the picture, and when lot FCEUX-1
		// compared the two engines they were the whole reason *no* ROM's frame 1 or frame 60
		// matched Zaxnes's while frame 300 matched exactly: the text had expired by then. It cost
		// 307 differing pixels over 11 rows on every ROM in the suite.
		vidGuiMsgEna = false;
		movieSubtitles = false;
		return ZAX_OK;
	)
}

void zax_destroy(void)
{
	if (!g_live)
	{
		return;
	}

	try
	{
		FCEUI_CloseGame();
		FCEUI_Kill();
	}
	catch (...)
	{
		// Nothing useful to do while tearing down, and nothing may escape.
	}

	g_live = false;
	g_frames = 0;
	g_sound = nullptr;
	g_sound_len = 0;
}

int32_t zax_is_live(void)
{
	return g_live ? 1 : 0;
}

// --------------------------------------------------------------------------------------------
// The game
// --------------------------------------------------------------------------------------------

int32_t zax_load_rom(const uint8_t *image, size_t image_len, const char *name)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (image == nullptr || image_len == 0 || name == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		// A FCEUFILE over a copy of the caller's bytes. FCEUX's load path reads the stream, and
		// its FCEU_fclose at the end of FCEUI_LoadGameVirtual deletes the file and with it the
		// stream, so ownership passes to the core the moment the override is set.
		FCEUFILE *file = new FCEUFILE();
		file->filename = name;
		file->logicalPath = name;
		file->fullFilename = name;
		file->archiveCount = -1;
		file->archiveIndex = 0;
		file->mode = FCEUFILE::READ;
		file->SetStream(new EMUFILE_MEMORY(const_cast<uint8_t *>(image), image_len));

		zax_rom_override = file;
		// OverwriteVidMode = 1 so the ROM's own region is applied, as FCEUX does when a user
		// opens a game; silent = false so a refusal reaches the log sink.
		FCEUGI *game = FCEUI_LoadGame(name, 1, false);
		if (zax_rom_override != nullptr)
		{
			// The load never reached the override (it cannot today, but a future FCEUX might
			// bail earlier); free it rather than leak it or leave it for the next load.
			delete zax_rom_override;
			zax_rom_override = nullptr;
		}

		// The load prints a dozen lines about the cartridge, the last of them without a trailing
		// newline; hand them all over before returning so the caller sees the whole thing,
		// whether the load worked or not.
		zax_flush_log();

		if (game == nullptr)
		{
			return ZAX_ERR_LOAD_FAILED;
		}

		// The ports. FCEUX expects its *driver* to plug devices in, and the core only ever asks
		// for that through FCEUD_SetInput, which it calls when a movie starts and at no other
		// time (movie.cpp:1116) -- so a library has to do it here, after every load, or both
		// ports stay unset and no button ever reaches the game. Two standard pads, both reading
		// the same word, which is the layout input.cpp:246-269 decodes.
		g_pads = 0;
		FCEUI_SetInput(0, SI_GAMEPAD, &g_pads, 0);
		FCEUI_SetInput(1, SI_GAMEPAD, &g_pads, 0);
		FCEUI_SetInputFourscore(false);

		g_frames = 0;
		g_sound = nullptr;
		g_sound_len = 0;
		return ZAX_OK;
	)
}

void zax_close_rom(void)
{
	if (!g_live)
	{
		return;
	}

	try
	{
		FCEUI_CloseGame();
	}
	catch (...)
	{
	}

	g_frames = 0;
	g_sound = nullptr;
	g_sound_len = 0;
}

int32_t zax_has_rom(void)
{
	return (g_live && GameInfo != nullptr) ? 1 : 0;
}

int32_t zax_power(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	ZAX_GUARD(
		FCEUI_PowerNES();
		g_frames = 0;
		g_sound = nullptr;
		g_sound_len = 0;
		return ZAX_OK;
	)
}

int32_t zax_reset(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	ZAX_GUARD(
		FCEUI_ResetNES();
		return ZAX_OK;
	)
}

int32_t zax_get_region(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	return FCEUI_GetRegion();
}

int32_t zax_set_region(int32_t region)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (region < ZAX_REGION_NTSC || region > ZAX_REGION_DENDY)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		// notify = 0: no "PAL mode set" message, which a library has nowhere to put.
		FCEUI_SetRegion(region, 0);
		return ZAX_OK;
	)
}

int32_t zax_set_ram_init(int32_t option, int32_t seed)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (option < ZAX_RAM_INIT_DEFAULT || option > ZAX_RAM_INIT_RANDOM)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	RAMInitOption = option;
	RAMInitSeed = seed;
	return ZAX_OK;
}

// --------------------------------------------------------------------------------------------
// A frame
// --------------------------------------------------------------------------------------------

int32_t zax_set_input(uint8_t pad1, uint8_t pad2)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	g_pads = static_cast<uint32>(pad1) | (static_cast<uint32>(pad2) << 8);
	return ZAX_OK;
}

int32_t zax_run_frame(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	ZAX_GUARD(
		uint8 *pixels = nullptr;
		int32 *sound = nullptr;
		int32 sound_len = 0;

		// The capture is bracketed here rather than inside the PPU: begin clears the frame's
		// records, end hands them to the sink with the palette. Both are cheap no-ops without
		// a sink installed.
		zax_tiles_begin_frame();
		FCEUI_Emulate(&pixels, &sound, &sound_len, 0);
		zax_tiles_end_frame();

		g_sound = sound;
		g_sound_len = (sound == nullptr) ? 0 : sound_len;
		g_frames++;
		return ZAX_OK;
	)
}

int64_t zax_frame_count(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	return g_frames;
}

int32_t zax_get_frame_indices(uint8_t *out, size_t out_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (out == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	const size_t needed = static_cast<size_t>(ZAX_SCREEN_WIDTH) * ZAX_SCREEN_HEIGHT;
	if (out_len < needed)
	{
		return ZAX_ERR_BUFFER_TOO_SMALL;
	}
	if (XBuf == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	// XBuf is 256 wide by *256* tall with 240 rows used, so the rows have to be copied one by
	// one. Each byte is masked to the plain NES index: FCEUX reserves 0-63 for its own overlay
	// colours and offsets the palette by whole blocks of 64 for the emphasis variants
	// (video.cpp:60-64), and the emphasis itself is in XDBuf.
	for (int row = 0; row < ZAX_SCREEN_HEIGHT; row++)
	{
		const uint8 *src = XBuf + (static_cast<size_t>(row) << 8);
		uint8_t *dst = out + (static_cast<size_t>(row) * ZAX_SCREEN_WIDTH);
		for (int x = 0; x < ZAX_SCREEN_WIDTH; x++)
		{
			dst[x] = static_cast<uint8_t>(src[x] & 0x3F);
		}
	}

	return ZAX_OK;
}

int32_t zax_get_frame_emphasis(uint8_t *out, size_t out_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (out == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	const size_t needed = static_cast<size_t>(ZAX_SCREEN_WIDTH) * ZAX_SCREEN_HEIGHT;
	if (out_len < needed)
	{
		return ZAX_ERR_BUFFER_TOO_SMALL;
	}
	if (XDBuf == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	// XDBuf carries `PPU[1] >> 5` per pixel -- the three $2001 emphasis bits in force when that
	// pixel was drawn (ppu.cpp:1367 for the old PPU, :2228 for the new one). Same geometry as
	// XBuf, so the same row-by-row copy.
	for (int row = 0; row < ZAX_SCREEN_HEIGHT; row++)
	{
		memcpy(out + (static_cast<size_t>(row) * ZAX_SCREEN_WIDTH),
			XDBuf + (static_cast<size_t>(row) << 8),
			ZAX_SCREEN_WIDTH);
	}

	return ZAX_OK;
}

int32_t zax_set_sample_rate(int32_t rate)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	// FCEUI_Sound's own contract (driver.h:152-154): 44100, 48000, 96000, or 0 for silence.
	if (rate != 0 && rate != 44100 && rate != 48000 && rate != 96000)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		FCEUI_Sound(rate);
		g_rate = rate;
		return ZAX_OK;
	)
}

int32_t zax_get_sample_rate(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	return g_rate;
}

int32_t zax_get_audio(int16_t *out, size_t out_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (out == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}
	if (g_sound == nullptr || g_sound_len <= 0)
	{
		return 0;
	}

	size_t count = static_cast<size_t>(g_sound_len);
	if (count > out_len)
	{
		count = out_len;
	}

	// FCEUX's WaveFinal is int32 but already scaled to the 16-bit range -- its own audio drivers
	// assign the values straight into an int16 (drivers/Qt/sdl-sound.cpp:137,160). The clamp is
	// belt and braces so a value out of range becomes the loudest sample rather than wrapping
	// round to the opposite sign.
	for (size_t i = 0; i < count; i++)
	{
		int32 sample = g_sound[i];
		if (sample > 32767)
		{
			sample = 32767;
		}
		else if (sample < -32768)
		{
			sample = -32768;
		}
		out[i] = static_cast<int16_t>(sample);
	}

	return static_cast<int32_t>(count);
}

// --------------------------------------------------------------------------------------------
// Savestates
// --------------------------------------------------------------------------------------------

int32_t zax_state_size_hint(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	// FCEUX announces no bound of its own, so this is a measurement: write one state and report
	// what it took, with room to spare. A state's size does not depend on what the game is
	// doing, only on the board, so one sample is representative for the whole session -- but a
	// caller that gets ZAX_ERR_BUFFER_TOO_SMALL must still believe the length it is handed back
	// rather than this hint.
	ZAX_GUARD(
		EMUFILE_MEMORY measure;
		if (!FCEUSS_SaveMS(&measure, 0))
		{
			return ZAX_ERR_STATE_FAILED;
		}

		const size_t size = measure.size();
		return static_cast<int32_t>(size + (size / 8) + 4096);
	)
}

int32_t zax_save_state(uint8_t *out, size_t out_len, size_t *written)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}
	if (written == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		// Compression level 0 (Z_NO_COMPRESSION) makes state.cpp take its uncompressed path
		// (state.cpp:449-468): a rollback snapshot is written and thrown away dozens of times a
		// second, so deflating it would cost far more than the memory it saves, and Zaxnes
		// compresses nothing in its own states either.
		EMUFILE_MEMORY buffer;
		if (!FCEUSS_SaveMS(&buffer, 0))
		{
			return ZAX_ERR_STATE_FAILED;
		}

		const size_t size = buffer.size();
		*written = size;
		if (out == nullptr || out_len < size)
		{
			return ZAX_ERR_BUFFER_TOO_SMALL;
		}

		memcpy(out, buffer.buf(), size);
		return ZAX_OK;
	)
}

int32_t zax_load_state(const uint8_t *data, size_t data_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}
	if (data == nullptr || data_len == 0)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		EMUFILE_MEMORY buffer(const_cast<uint8_t *>(data), data_len);
		// NOBACKUP: FCEUX's "backup" mode keeps the pre-load state around for its own undo
		// feature, which a library has no use for and which would double the cost of a rollback.
		if (!FCEUSS_LoadFP(&buffer, SSLOADPARAM_NOBACKUP))
		{
			return ZAX_ERR_STATE_FAILED;
		}

		return ZAX_OK;
	)
}

// --------------------------------------------------------------------------------------------
// Memory
// --------------------------------------------------------------------------------------------

int32_t zax_read_memory(uint16_t address)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	ZAX_GUARD(
		// GetMem is FCEUX's own side-effect-free read (debug.cpp:337-371): it answers the PPU
		// and APU registers from their shadow copies instead of clocking them, and raises
		// `fceuindbg` around the cartridge read so no board reacts to it. That is what a watch
		// expression needs -- `ARead[A](A)` on its own would switch banks.
		return static_cast<int32_t>(GetMem(address));
	)
}

int32_t zax_write_memory(uint16_t address, uint8_t value)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	ZAX_GUARD(
		// The CPU's own write path (fceu.h:83), side effects included: a write to a mapper
		// register switches banks, which is what a cheat or a Lua poke is asking for.
		BWrite[address](address, value);
		return ZAX_OK;
	)
}

// --------------------------------------------------------------------------------------------
// Game Genie (Zaxnes lot CHEATS)
// --------------------------------------------------------------------------------------------
//
// FCEUX's own "substitute" cheats (cheat.cpp, type 1): a read handler at the address returns
// the value, only while the cartridge's byte is the compare value when there is one. Zaxnes owns
// the whole list: it is replaced as a whole, and `savecheats` is put back to 0 so that closing
// the game never writes FCEUX's .cht file (FCEU_FlushGameCheats(0, 0) in FCEU_CloseGame).

extern int savecheats;
void RebuildSubCheats(void);

int32_t zax_set_read_patches(const zax_read_patch* patches, size_t count)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}
	if (count > 0 && patches == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		FCEU_FlushGameCheats(0, 1);
		for (size_t i = 0; i < count; i++)
		{
			FCEUI_AddCheat("zaxnes", patches[i].address, patches[i].value, patches[i].compare, 1, 1, false);
		}
		RebuildSubCheats();
		savecheats = 0;
		return ZAX_OK;
	)
}

// --------------------------------------------------------------------------------------------
// Battery-backed save memory
// --------------------------------------------------------------------------------------------
//
// The bytes of a `.sav` file, without a file: FCEU_SaveGameSave concatenates the current cart's
// SaveGame buffers (cart.cpp:539-562) and these three do the same in memory. movie.cpp's
// `write32le(currCartInfo->battery)` / per-buffer loop (movie.cpp:992-1030) is the same walk, so
// the layout is FCEUX's own in two places already.

namespace {

// Total length of the current cart's save buffers, and whether it has a battery at all.
// `currCartInfo` is only ever set by the iNES loader, so a null one means "nothing to save".
size_t zax_battery_len(void)
{
	if (currCartInfo == nullptr || !currCartInfo->battery)
	{
		return 0;
	}

	size_t total = 0;
	for (size_t i = 0; i < currCartInfo->SaveGame.size(); i++)
	{
		if (currCartInfo->SaveGame[i].bufptr != nullptr)
		{
			total += currCartInfo->SaveGame[i].buflen;
		}
	}
	return total;
}

} // namespace

int32_t zax_battery_ram_size(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (GameInfo == nullptr)
	{
		return 0;
	}

	ZAX_GUARD(
		return static_cast<int32_t>(zax_battery_len());
	)
}

int32_t zax_get_battery_ram(uint8_t *out, size_t out_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (out == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}
	if (GameInfo == nullptr)
	{
		return 0;
	}

	ZAX_GUARD(
		const size_t needed = zax_battery_len();
		if (needed == 0)
		{
			return 0;
		}
		if (out_len < needed)
		{
			return ZAX_ERR_BUFFER_TOO_SMALL;
		}

		size_t at = 0;
		for (size_t i = 0; i < currCartInfo->SaveGame.size(); i++)
		{
			if (currCartInfo->SaveGame[i].bufptr != nullptr)
			{
				memcpy(out + at, currCartInfo->SaveGame[i].bufptr,
					currCartInfo->SaveGame[i].buflen);
				at += currCartInfo->SaveGame[i].buflen;
			}
		}
		return static_cast<int32_t>(at);
	)
}

int32_t zax_set_battery_ram(const uint8_t *data, size_t data_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (data == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}
	if (GameInfo == nullptr)
	{
		return 0;
	}

	ZAX_GUARD(
		const size_t needed = zax_battery_len();
		if (needed == 0)
		{
			return 0;
		}
		// Exactly, not "at least": a save of the wrong length belongs to another board, and
		// applying its first bytes would corrupt the game rather than refuse it.
		if (data_len != needed)
		{
			return ZAX_ERR_BAD_ARGUMENT;
		}

		size_t at = 0;
		for (size_t i = 0; i < currCartInfo->SaveGame.size(); i++)
		{
			if (currCartInfo->SaveGame[i].bufptr != nullptr)
			{
				memcpy(currCartInfo->SaveGame[i].bufptr, data + at,
					currCartInfo->SaveGame[i].buflen);
				at += currCartInfo->SaveGame[i].buflen;
			}
		}
		return static_cast<int32_t>(at);
	)
}

// --------------------------------------------------------------------------------------------
// `.fm2` movie playback (lot FCEUX-48 step 3)
// --------------------------------------------------------------------------------------------

namespace {

// Reads the header of a `.fm2` into a MovieData of our own, without touching the machine.
// `LoadFM2` is FCEUX's own parser (movie.h:321) and the one `FCEUI_LoadMovie` uses, so what it
// accepts here is exactly what it will accept below.
bool zax_movie_parse(const uint8_t *data, size_t data_len, MovieData &out)
{
	EMUFILE_MEMORY stream(const_cast<uint8_t *>(data), static_cast<u32>(data_len));
	return LoadFM2(out, &stream, static_cast<int>(data_len), false);
}

// Fills the C view of a parsed header.
void zax_movie_describe(const MovieData &md, zax_movie_info *out)
{
	memset(out, 0, sizeof(*out));
	out->version = md.version;
	out->frames = static_cast<int32_t>(md.records.size());
	out->region = md.palFlag ? ZAX_REGION_PAL : ZAX_REGION_NTSC;
	out->ram_init_option = md.RAMInitOption;
	out->ram_init_seed = md.RAMInitSeed;
	out->new_ppu = md.PPUflag ? 1 : 0;
	out->fds = md.fds ? 1 : 0;
	out->fourscore = md.fourscore ? 1 : 0;
	out->microphone = md.microphone ? 1 : 0;
	out->port0 = md.ports[0];
	out->port1 = md.ports[1];
	out->port2 = md.ports[2];
	out->from_savestate = md.savestate.size() != 0 ? 1 : 0;
	out->from_saveram = md.saveram.size() != 0 ? 1 : 0;
	out->rerecord_count = md.rerecordCount;

	memcpy(out->rom_md5, md.romChecksum.data, 16);
	bool stated = false;
	for (int i = 0; i < 16; i++)
	{
		stated = stated || md.romChecksum.data[i] != 0;
	}
	out->rom_md5_known = stated ? 1 : 0;
	if (!stated || GameInfo == nullptr)
	{
		out->rom_md5_matches = -1;
	}
	else
	{
		out->rom_md5_matches =
			memcmp(out->rom_md5, GameInfo->MD5.data, 16) == 0 ? 1 : 0;
	}
}

// What this build can play, and nothing else -- the refusal of the header comment. Each of these
// would otherwise be a movie that desynchronises silently rather than one that is refused:
//
//   FDS         the fork loads iNES images and has no disk-system BIOS;
//   NewPPU      `newppu` is 0 here and the tile capture does nothing there anyway (§6 of
//               `docs/review/FCEUX-ENGINE.md`), so the movie would play on another PPU;
//   fourscore   four pads are logged per frame, and this library drives two;
//   microphone  the Famicom microphone is a third input this library has no word for;
//   the ports   anything but a standard pad or an empty socket is a device this API has no word
//               for, so the movie's records would be replayed against a standard pad.
//
// SI_NONE is accepted on either pad port, and that matters: a one-player `.fm2` records
// `port1 0`, which is the common case rather than an exotic one. zax_movie_play installs what the
// header asks for afterwards, so an empty socket reads as empty rather than as this API's own pad.
bool zax_movie_port_ok(int port)
{
	return port == SI_GAMEPAD || port == SI_NONE;
}

bool zax_movie_supported(const MovieData &md)
{
	return md.fds == 0
		&& !md.PPUflag
		&& !md.fourscore
		&& !md.microphone
		&& zax_movie_port_ok(md.ports[0])
		&& zax_movie_port_ok(md.ports[1])
		&& md.ports[2] == SIFC_NONE;
}

} // namespace

// Set in src/movie.cpp by the one ZAX patch of the movie load path: an FCEUFILE put here is used
// by the next FCEUI_LoadMovie instead of opening a path, and is consumed by it.
extern FCEUFILE *zax_movie_override;

int32_t zax_movie_inspect(const uint8_t *data, size_t data_len, zax_movie_info *out)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (data == nullptr || data_len == 0 || out == nullptr)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}

	ZAX_GUARD(
		MovieData md;
		if (!zax_movie_parse(data, data_len, md))
		{
			return ZAX_ERR_MOVIE_FORMAT;
		}
		zax_movie_describe(md, out);
		return ZAX_OK;
	)
}

int32_t zax_movie_play(const uint8_t *data, size_t data_len)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}
	if (data == nullptr || data_len == 0)
	{
		return ZAX_ERR_BAD_ARGUMENT;
	}
	if (GameInfo == nullptr)
	{
		return ZAX_ERR_NO_ROM;
	}

	ZAX_GUARD(
		// Parsed and judged *before* anything is committed: FCEUI_LoadMovie re-powers the
		// machine as its third act, so a refusal after it would leave the game restarted.
		MovieData md;
		if (!zax_movie_parse(data, data_len, md))
		{
			return ZAX_ERR_MOVIE_FORMAT;
		}
		if (md.version != 3)
		{
			return ZAX_ERR_MOVIE_FORMAT;
		}
		if (!zax_movie_supported(md))
		{
			return ZAX_ERR_MOVIE_UNSUPPORTED;
		}
		bool stated = false;
		for (int i = 0; i < 16; i++)
		{
			stated = stated || md.romChecksum.data[i] != 0;
		}
		if (stated && memcmp(md.romChecksum.data, GameInfo->MD5.data, 16) != 0)
		{
			return ZAX_ERR_MOVIE_ROM;
		}

		// A second stream: the one above was consumed by the parse, and FCEUI_LoadMovie parses
		// the bytes again itself -- which is the point, the movie being loaded by FCEUX's own
		// path and not by ours.
		FCEUFILE *file = new FCEUFILE();
		file->filename = "zax-movie.fm2";
		file->logicalPath = file->filename;
		file->fullFilename = file->filename;
		file->archiveCount = -1;
		file->archiveIndex = 0;
		file->mode = FCEUFILE::READ;
		file->SetStream(new EMUFILE_MEMORY(const_cast<uint8_t *>(data),
			static_cast<u32>(data_len)));

		zax_movie_override = file;
		// Read-only, and no pause frame: a host that wants to stop at a frame counts them
		// itself, and read+write would let playback become a recording.
		const bool opened = FCEUI_LoadMovie(file->filename.c_str(), true, 0);
		if (zax_movie_override != nullptr)
		{
			// The load never reached the override; free it rather than leak it.
			delete zax_movie_override;
			zax_movie_override = nullptr;
		}
		zax_flush_log();

		// FCEUI_LoadMovie answers `true` for "the file did not fail to open", which with an
		// override it never can, so its return value says little. What movie mode the core is
		// actually in afterwards says everything.
		if (!opened || !FCEUMOV_IsPlaying())
		{
			return ZAX_ERR_MOVIE_FORMAT;
		}

		// The devices the movie's header asks for, installed on the two pad ports. FCEUX asks
		// its *driver* to do this (`FCEUD_SetInput`, movie.cpp:1116) and this build's driver is
		// a no-op stub, so without these two lines a movie that records `port1 0` -- which every
		// one-player `.fm2` does -- would be replayed with this API's own pad still on port 2,
		// and a game that reads that port would see buttons the movie never recorded. Only the
		// two arrangements zax_movie_supported allows can arrive here.
		FCEUI_SetInput(0, (ESI)currMovieData.ports[0], &g_pads, 0);
		FCEUI_SetInput(1, (ESI)currMovieData.ports[1], &g_pads, 0);
		FCEUI_SetInputFourscore(false);

		// The movie's region, re-asserted on the driver side. FCEUI_LoadMovie applies `palFlag`
		// through FCEUI_SetVidSystem (movie.cpp:1108-1111), which reaches the *emulation* -- PAL,
		// the scanline counts, the sound -- but **not** `pal_emulation`, the driver-owned global
		// FCEUI_GetRegion reads. Left alone, zax_get_region would report the previous game's
		// region while the machine ran at the movie's, which is the same class of defect lot
		// FCEUX-23 step 8 found in the ROM load path. FCEUI_SetRegion sets both (it ends in
		// FCEUI_SetVidSystem itself) and no frame has run yet, so nothing is disturbed.
		FCEUI_SetRegion(currMovieData.palFlag ? ZAX_REGION_PAL : ZAX_REGION_NTSC, 0);

		// The load re-powered the machine (`poweron`, movie.cpp:1087), so the API's own frame
		// counter starts again with it -- as it does in zax_power.
		g_frames = 0;
		g_sound = nullptr;
		g_sound_len = 0;
		return ZAX_OK;
	)
}

int32_t zax_movie_stop(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	ZAX_GUARD(
		if (FCEUMOV_IsLoaded())
		{
			FCEUI_StopMovie();
		}
		// The two standard pads back, since a movie may have left an empty socket on port 2
		// (see zax_movie_play): the host's own input has to reach the game again.
		if (GameInfo != nullptr)
		{
			FCEUI_SetInput(0, SI_GAMEPAD, &g_pads, 0);
			FCEUI_SetInput(1, SI_GAMEPAD, &g_pads, 0);
			FCEUI_SetInputFourscore(false);
		}
		zax_flush_log();
		return ZAX_OK;
	)
}

int32_t zax_movie_mode(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	ZAX_GUARD(
		if (FCEUMOV_IsFinished())
		{
			return ZAX_MOVIE_FINISHED;
		}
		if (FCEUMOV_IsPlaying())
		{
			return ZAX_MOVIE_PLAYING;
		}
		return ZAX_MOVIE_NONE;
	)
}

int64_t zax_movie_length(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	ZAX_GUARD(
		if (!FCEUMOV_IsPlaying())
		{
			return ZAX_ERR_NO_MOVIE;
		}
		return static_cast<int64_t>(currMovieData.records.size());
	)
}

int64_t zax_movie_frame(void)
{
	if (!g_live)
	{
		return ZAX_ERR_NO_INSTANCE;
	}

	ZAX_GUARD(
		if (!FCEUMOV_IsPlaying())
		{
			return ZAX_ERR_NO_MOVIE;
		}
		return static_cast<int64_t>(currFrameCounter);
	)
}
