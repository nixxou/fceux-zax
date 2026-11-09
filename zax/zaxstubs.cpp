// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// The driver side of `src/driver.h` for the core-only build.
//
// FCEUX splits its symbols in two: `FCEUI_*` is the core, which we call, and `FCEUD_*` is the
// *driver*, which the core calls and which every host -- Qt, the old Windows UI, SDL -- supplies
// itself. A library with no GUI still has to supply them or nothing links, so this file is that
// host, reduced to the least that keeps the emulation correct:
//
//   * everything that would open a window, a dialog or a file picker does nothing;
//   * everything to do with the debugger views, the trace logger, AVI recording and netplay
//     transport does nothing (netplay's two transport calls report failure rather than silently
//     succeeding on a socket that does not exist);
//   * the three that the core genuinely reads an answer from are implemented for real:
//     FCEUD_UTF8fopen / FCEUD_UTF8_fstream (the core still loads `disksys.rom`, a palette file
//     and `.fm2` movies through them), FCEUD_GetPalette / FCEUD_SetPalette (the core's own
//     palette pipeline round-trips through the driver), and FCEUD_ScanArchive, which must report
//     "not an archive" so that FCEU_fopen takes its plain-file path.
//
// Diagnostics are not thrown away: FCEUD_PrintError and FCEUD_Message, and the core's own
// FCEU_printf, are routed to a callback the C API installs, so a Rust caller can see why a ROM
// was refused. `zax_log_sink` is the one piece of state here; it is written once before a core
// exists and read from the emulation thread only.

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>

#include "types.h"
#include "git.h"
#include "file.h"
#include "driver.h"
#include "fceu.h"
#include "state.h"
#include "movie.h"

#include "zaxfceux.h"

// --------------------------------------------------------------------------------------------
// Driver-owned state the core reads and writes.
//
// `pal_emulation` is declared and defined by each driver for itself
// (drivers/{sdl,Qt,win}/main.h), yet the core reads it in FCEUI_GetRegion and assigns it in
// FCEUI_SetRegion (fceu.cpp:1161,1181,1215) -- it is the region the host asked for. The same
// goes for `RefreshThrottleFPS`, which the core calls whenever the region changes and which has
// nothing to refresh here.
// --------------------------------------------------------------------------------------------

// Each of these is declared and defined by every driver for itself; `drivers/Qt/fceuWrapper.cpp`
// is the clearest list of them (lines 86-95). The types and the initial values here are that
// file's, so the core starts from the state it starts from under the Qt driver.
int pal_emulation = 0;
int dendy = 0;                 // the third region, beside PAL and NTSC (fceu.cpp:1161,1185)
bool turbo = false;            // the host's fast-forward key; the core only reads it
bool swapDuty = 0;             // the APU duty-cycle swap of some famiclones (sound.cpp)
int eoptions = 0;              // host option bits; the core sets bit 15 by itself at ines.cpp:285
int closeFinishedMovie = 0;    // whether playback closes the game at the end of a movie
int KillFCEUXonFrame = 0;      // a test-harness switch: quit once this frame is reached

void RefreshThrottleFPS(void) {}

// The host's monotonic clock, used by video.cpp only to put an FPS figure on screen. A frequency
// of one tick per microsecond with a counter that never moves is enough for that and keeps the
// library free of any platform timer.
uint64 FCEUD_GetTimeFreq(void)
{
	return 1000000;
}

// Board 178 (Tennis with a VR sensor) polls the host's mouse directly (boards/178.cpp:33,155).
// No mouse here: the sensor sees no click, which is how the board behaves when nothing waves at
// it.
void GetMouseData(uint32 (&md)[3])
{
	md[0] = 0;
	md[1] = 0;
	md[2] = 0;
}

uint64 FCEUD_GetTime(void)
{
	return 0;
}

// Declared in driver.h:85 but implemented by the drivers: the host's saved input presets.
void FCEUI_UseInputPreset(int /*preset*/) {}

// Board `transformer` (the Famicom Transformer keyboard) reads the host's keyboard straight out
// of the driver (boards/transformer.cpp:26,36) and indexes 0..255 of what it gets back
// (`:38-39`). A zeroed array of that length is "no key is down", and it must stay allocated for
// the board's lifetime because the board keeps the pointer.
unsigned int *GetKeyboard(void)
{
	static unsigned int keys[256] = {};
	return keys;
}

// Declared extern in ppu.h:41, defined by drivers/common/vidblit.cpp:75: whether the two PAL
// deemphasis bits are swapped. The core reads it when it writes XDBuf; 0 is the unswapped
// default every driver starts from.
bool paldeemphswap = 0;

// vidblit.cpp's deemphasis-aware colour lookup is further down, next to the palette it reads.

// --------------------------------------------------------------------------------------------
// Diagnostics
// --------------------------------------------------------------------------------------------

namespace {

zax_log_fn zax_log_sink = nullptr;
void *zax_log_sink_user = nullptr;

// FCEU_printf (fceu.cpp:1116) formats and forwards straight to FCEUD_Message, and the core calls
// it with *fragments*: the ROM's MD5 arrives as sixteen separate two-character calls, and a
// newline of its own. Handing each fragment to the caller as a "line" is useless, so they are
// accumulated here and a line is emitted when a '\n' arrives or the buffer fills. Whatever is
// left unterminated is flushed by zax_flush_log, which the API calls once a load has finished.
std::string zax_log_line;

void zax_push(const char *text)
{
	if (!zax_log_sink || !text)
	{
		return;
	}

	for (const char *c = text; *c != '\0'; c++)
	{
		if (*c == '\n')
		{
			if (!zax_log_line.empty())
			{
				zax_log_sink(zax_log_sink_user, zax_log_line.c_str());
				zax_log_line.clear();
			}
		}
		else if (*c != '\r')
		{
			zax_log_line.push_back(*c);
			if (zax_log_line.size() >= 2048)
			{
				zax_log_sink(zax_log_sink_user, zax_log_line.c_str());
				zax_log_line.clear();
			}
		}
	}
}

} // namespace

void zax_set_log_sink(zax_log_fn sink, void *user)
{
	zax_flush_log();
	zax_log_sink = sink;
	zax_log_sink_user = user;
}

void zax_flush_log(void)
{
	if (zax_log_sink && !zax_log_line.empty())
	{
		zax_log_sink(zax_log_sink_user, zax_log_line.c_str());
	}
	zax_log_line.clear();
}

// FCEU_printf and FCEU_DispMessage are declared in driver.h but *defined by the core*
// (fceu.cpp, video.cpp), so they are not stubbed here. FCEU_printf ends up calling
// FCEUD_Message, which is ours.

void FCEUD_PrintError(const char *s)
{
	zax_push(s);
	// An error is a complete thought, not a fragment: do not make the caller wait for a newline
	// the core may never send.
	zax_flush_log();
}

void FCEUD_Message(const char *s)
{
	zax_push(s);
}

const char *FCEUD_GetCompilerString()
{
	return "zaxfceux core-only build";
}

// --------------------------------------------------------------------------------------------
// Files. The core opens a handful of real files of its own accord (disksys.rom for the FDS, a
// user palette, a .fm2 movie); these are the plain implementations the SDL driver also uses.
// --------------------------------------------------------------------------------------------

FILE *FCEUD_UTF8fopen(const char *fn, const char *mode)
{
	return ::fopen(fn, mode);
}

EMUFILE_FILE *FCEUD_UTF8_fstream(const char *fn, const char *mode)
{
	std::ios_base::openmode flags = std::ios_base::binary;
	if (!strcmp(mode, "r") || !strcmp(mode, "rb"))
	{
		flags |= std::ios_base::in;
	}
	else if (!strcmp(mode, "w") || !strcmp(mode, "wb"))
	{
		flags |= std::ios_base::out | std::ios_base::trunc;
	}
	else if (!strcmp(mode, "a") || !strcmp(mode, "ab"))
	{
		flags |= std::ios_base::out | std::ios_base::app;
	}
	else if (!strcmp(mode, "r+") || !strcmp(mode, "r+b"))
	{
		flags |= std::ios_base::in | std::ios_base::out;
	}
	else if (!strcmp(mode, "w+") || !strcmp(mode, "w+b"))
	{
		flags |= std::ios_base::in | std::ios_base::out | std::ios_base::trunc;
	}
	else if (!strcmp(mode, "a+") || !strcmp(mode, "a+b"))
	{
		flags |= std::ios_base::in | std::ios_base::out | std::ios_base::app;
	}

	return new EMUFILE_FILE(fn, mode);
}

// FCEUI_UTF8fopen_C is *not* stubbed here: driver.h:374 declares it but the core defines it
// itself at fceu.cpp:274, as a thin wrapper over the FCEUD_UTF8fopen just above.

// Archives: the C API loads ROMs from memory, so this build has no zip support at all. Reporting
// type -1 is how FCEU_fopen is told "not an archive" (file.cpp checks asr.type before trying to
// open anything), and the Open* calls can then never be reached.

ArchiveScanRecord FCEUD_ScanArchive(std::string /*fname*/)
{
	return ArchiveScanRecord();
}

FCEUFILE *FCEUD_OpenArchive(ArchiveScanRecord & /*asr*/, std::string & /*fname*/,
	std::string * /*innerFilename*/)
{
	return nullptr;
}

FCEUFILE *FCEUD_OpenArchive(ArchiveScanRecord & /*asr*/, std::string & /*fname*/,
	std::string * /*innerFilename*/, int * /*userCancel*/)
{
	return nullptr;
}

FCEUFILE *FCEUD_OpenArchiveIndex(ArchiveScanRecord & /*asr*/, std::string & /*fname*/,
	int /*innerIndex*/)
{
	return nullptr;
}

FCEUFILE *FCEUD_OpenArchiveIndex(ArchiveScanRecord & /*asr*/, std::string & /*fname*/,
	int /*innerIndex*/, int * /*userCancel*/)
{
	return nullptr;
}

// --------------------------------------------------------------------------------------------
// Palette. The core hands the driver the palette it computed and reads it back when it needs a
// colour (FCEU_ResetPalette -> FCEUD_SetPalette, and the NTSC filter -> FCEUD_GetPalette), so
// this pair has to store what it is given and return it unchanged. The C API never consumes
// these: it hands Zaxnes the raw indices of XBuf and lets Zaxnes's own palette do the work.
// --------------------------------------------------------------------------------------------

namespace {

uint8 zax_palette[256][3] = {};

} // namespace

void FCEUD_SetPalette(uint8 index, uint8 r, uint8 g, uint8 b)
{
	zax_palette[index][0] = r;
	zax_palette[index][1] = g;
	zax_palette[index][2] = b;
}

void FCEUD_GetPalette(uint8 index, uint8 *r, uint8 *g, uint8 *b)
{
	*r = zax_palette[index][0];
	*g = zax_palette[index][1];
	*b = zax_palette[index][2];
}

// vidblit.cpp's deemphasis-aware colour lookup. Its **only** caller is FCEUX's own PPM
// screenshot writer (video.cpp:584), which this library never invokes: Zaxnes takes the raw
// palette indices of XBuf and the emphasis bits of XDBuf and does its own colour. Compiling the
// real one would mean compiling drivers/common/vidblit.cpp, and with it scalebit, hq2x, hq3x and
// nes_ntsc -- the whole host scaler set this build exists to leave out. So this returns the
// plain colour of the pixel from the palette the core handed the driver, with no deemphasis
// blending: a screenshot saved by FCEUX itself would lose the emphasis tint, nothing else.
u32 ModernDeemphColorMap(const u8 *src, const u8 * /*srcbuf*/, int /*scale*/)
{
	const u8 pixel = *src;
	return (static_cast<u32>(zax_palette[pixel][0]) << 16)
		| (static_cast<u32>(zax_palette[pixel][1]) << 8)
		| static_cast<u32>(zax_palette[pixel][2]);
}

// --------------------------------------------------------------------------------------------
// Netplay transport. netplay.cpp is compiled (the core calls FCEU_NetplayUpdate from its input
// path) but there is no socket: sending and receiving fail, which is what the core treats as
// "network play is not running".
// --------------------------------------------------------------------------------------------

int FCEUD_SendData(void * /*data*/, uint32 /*len*/)
{
	return 0;
}

int FCEUD_RecvData(void * /*data*/, uint32 /*len*/)
{
	return 0;
}

void FCEUD_NetplayText(uint8 * /*text*/) {}
void FCEUD_NetworkClose(void) {}

// --------------------------------------------------------------------------------------------
// Everything a GUI would do, and does not here.
// --------------------------------------------------------------------------------------------

void FCEUD_SetInput(bool /*fourscore*/, bool /*microphone*/, ESI /*port0*/, ESI /*port1*/,
	ESIFC /*fcexp*/)
{
}

void FCEUD_SoundToggle(void) {}
void FCEUD_SoundVolumeAdjust(int /*n*/) {}

void FCEUD_SaveStateAs(void) {}
void FCEUD_LoadStateFrom(void) {}

void FCEUD_MovieRecordTo(void) {}
void FCEUD_MovieReplayFrom(void) {}
void FCEUD_LuaRunFrom(void) {}

void FCEUD_AviRecordTo(void) {}
void FCEUD_AviStop(void) {}

void FCEUD_SetEmulationSpeed(int /*cmd*/) {}
void FCEUD_TurboOn(void) {}
void FCEUD_TurboOff(void) {}
void FCEUD_TurboToggle(void) {}

int FCEUD_ShowStatusIcon(void) { return 0; }
void FCEUD_ToggleStatusIcon(void) {}
void FCEUD_HideMenuToggle(void) {}
void FCEUD_CmdOpen(void) {}

bool FCEUD_ShouldDrawInputAids() { return false; }
void FCEUD_OnCloseGame(void) {}
void FCEUD_VideoChanged(void) {}

// The core reads this one: false means "do not pause when a movie ends", which is the only
// sensible answer for a library that is driven a frame at a time.
bool FCEUD_PauseAfterPlayback() { return false; }

// --------------------------------------------------------------------------------------------
// Debugger and trace logger. debug.cpp is compiled -- the core's breakpoint and CDL hooks live
// there -- but nothing listens.
// --------------------------------------------------------------------------------------------

void FCEUD_DebugBreakpoint(int /*bp_num*/) {}
void FCEUD_TraceInstruction(uint8 * /*opcode*/, int /*size*/) {}
void FCEUD_FlushTrace() {}
void FCEUD_UpdateNTView(int /*scanline*/, bool /*drawall*/) {}
void FCEUD_UpdatePPUView(int /*scanline*/, int /*drawall*/) {}

// --------------------------------------------------------------------------------------------
// AVI recording. Declared `FCEUI_*` in driver.h but implemented by the drivers all the same
// (src/drivers/win/aviout.cpp, src/drivers/Qt/AviRecord.cpp), so the core-only build owes them.
// --------------------------------------------------------------------------------------------

int FCEUI_AviBegin(const char * /*fname*/) { return 0; }
void FCEUI_AviEnd(void) {}
void FCEUI_AviVideoUpdate(const unsigned char * /*buffer*/) {}
void FCEUI_AviSoundUpdate(void * /*soundData*/, int /*soundLen*/) {}
bool FCEUI_AviIsRecording(void) { return false; }
bool FCEUI_AviEnableHUDrecording(void) { return false; }
void FCEUI_SetAviEnableHUDrecording(bool /*enable*/) {}
bool FCEUI_AviDisableMovieMessages(void) { return false; }
void FCEUI_SetAviDisableMovieMessages(bool /*disable*/) {}
