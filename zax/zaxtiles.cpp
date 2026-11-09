// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// THE TILE-RECORD CAPTURE (lot FCEUX-1 step 6) — a prototype.
//
// Zaxnes's 3D renderer does not draw FCEUX's picture. It needs, every frame, the **tile records**
// its own core produces (REQ-CORE-033/034/035): for each 8x8 tile shown, the two CHR bit planes
// unflipped, where it sits, its sub-palette, its flips, and whether it is background or sprite.
// FCEUX produces nothing of the sort, so this file adds it.
//
// WHERE THE RECORDS COME FROM, AND WHY NOT FROM `pputile.inc`
//
// The obvious capture point is FCEUX's own background fetch, `pputile.inc`, which runs once per
// tile. It is the wrong one, for three reasons:
//
//   1. it only has the **two** pattern bytes of the line being drawn, and a record needs all
//      sixteen — the whole tile;
//   2. the pixels written at iteration X1 come from the tiles fetched two iterations earlier
//      (the shift-register pipeline, `pputile.inc:17-41`), so a record built there has to undo
//      that offset to know where it is on screen;
//   3. it runs ten times over in `RefreshLine` (`ppu.cpp:1171-1233`), once per MMC5 / hook /
//      PEC586 / VRC5 variant, so a hook there is ten hooks.
//
// So this captures the way **Zaxnes itself** does, which is also what makes the two comparable:
// it reads the PPU's own state at two moments a scanline and walks the nametable, the attribute
// table and CHR directly. Zaxnes's rules, followed to the letter
// (`zax-nes/src/ppu/tiles.rs:100-146`):
//
//   * **sprites** at the *start* of a visible line when `(line & 7) == 7`: every OAM entry whose
//     8-pixel band starts in `line / 8`, all 64 of them — the eight-per-line hardware limit is
//     deliberately not applied, which is what stops 3D sprites flickering (REQ-CORE-041);
//   * **the background row** at the *end* of a visible line whose fine Y scroll is 1, 33 tiles
//     of it, at `y = line - 1` (REQ-CORE-037, REQ-CORE-038, R2-005);
//   * sprites before the background row of the same line (REQ-CORE-044).
//
// THE SCROLL THE ROW IS READ WITH (lot FCEUX-6 step 2)
//
// AMD-021 R2-005: the row of line L is the left-edge shadow of the internal address at the **end**
// of line L, so a `$2006` write made during line L reaches the row of line L itself, while the
// vertical increment and the horizontal reload at the end of the line only reach line L + 1.
// FCEUX's `RefreshAddr` cannot answer that question on its own: the fetch pipeline increments its
// coarse X as it walks the line, `Fixit1` adds the vertical increment and `Fixit2` reloads the
// horizontal half, and all three land in it. So `src/ppu.cpp` keeps the pair `zax_row_start` /
// `zax_row_next` beside it — Zaxnes's own two fields, maintained by the same rules — and this file
// reads `zax_row_start`. Five one-line hooks in `ppu.cpp` do it; `zax/README.md` lists them.
//
// Lot FCEUX-1's prototype read `RefreshAddr` at the START of the line instead, which is the value
// of the row **before** any write made during the line. That is the "mid-frame scroll" item of
// `docs/review/FCEUX-ENGINE.md` §6, and it was the single largest source of differing records.
//
// WHAT IS EXACT, WHAT IS APPROXIMATE, WHAT IS MISSING — see `docs/review/FCEUX-ENGINE.md` in the
// Zaxnes repository.

#include <cstring>

#include "types.h"
#include "fceu.h"
#include "ppu.h"
#include "cart.h"

#include "zaxfceux.h"

// FCEUX's PPU state. Every one of these is a plain global of `ppu.cpp` or `cart.cpp`, so the
// capture needs no patch to read them — only the two call sites in `DoLine` that drive it.
extern uint8 PALRAM[0x20];
extern uint8 UPALRAM[0x03];
extern uint8 SPRAM[0x100];
extern uint8 XOffset;

// The two row-address fields `src/ppu.cpp` maintains beside `RefreshAddr`, which are Zaxnes's
// `v_row_start` and `v_row_next` (AMD-021 R2-005; see the header comment and `zax/README.md`).
// They are defined here, not there, so that the whole of the capture's state lives in this file.
uint32 zax_row_start = 0;
uint32 zax_row_next = 0;

// The MMC2/MMC4 $FD/$FE latch, from `src/boards/mmc2and4.cpp` (lot FCEUX-6 step 4). All three
// answer "not this board" unless an MMC2 or MMC4 cart is live — they compare `PPU_hook` against
// the board's own hook — so every other board pays one load and one comparison per captured tile
// and nothing else. The accessors have to live in that file because `latch0` and `latch1` are
// file-static there.
int zax_mmc2_latches(void);
void zax_mmc2_set_latches(int state);
void zax_mmc2_advance_latch(int pattern_table, int tile);

namespace {

// The hardware's own limits, not ours.
const int kVisibleLines = 240;
const int kColumns = 33;        // 32, or 33 when the fine X scroll is not 0 (REQ-CORE-038)
const int kMaxRecords = 4096;   // 31 rows x 33 + 128 sprite halves, with room to spare

zax_tiles_fn g_sink = nullptr;
void *g_sink_user = nullptr;

// Whether the nametables are laid out vertically ($2000 = $2800, $2400 = $2C00), which is
// `NametableMirroring::Vertical` in Zaxnes. FCEUX keeps no mode value a board cannot override --
// `setmirrorw` and `SetupCartMirroring`'s four-screen arm write `vnapage` directly and leave
// `setmirror`'s switch untouched -- so the layout is read back from the four pointers themselves,
// which is true whichever way a board set them.
bool vertical_mirroring(void)
{
	return vnapage[0] == vnapage[2] && vnapage[1] == vnapage[3] && vnapage[0] != vnapage[1];
}

zax_tile_record g_records[kMaxRecords];
size_t g_count = 0;

void add(uint64_t plane0, uint64_t plane1, int x, int y, int32_t index,
	uint8_t flags, uint8_t palette)
{
	if (g_count >= kMaxRecords)
	{
		return;
	}

	zax_tile_record &record = g_records[g_count++];
	record.plane0 = plane0;
	record.plane1 = plane1;
	record.x = static_cast<int16_t>(x);
	record.y = static_cast<int16_t>(y);
	record.index = index;
	record.flags = flags;
	record.palette = palette;
}

// The sixteen CHR bytes at `address`, packed as REQ-CORE-034 requires: the byte of row r goes to
// bits 8r..8r+7 of its plane, and the flips are **not** applied.
//
// Read through VPage, which is the same 1 KiB-granular view the PPU itself fetches through, so
// whatever bank is mapped at this moment is what the record carries. There is no side-effect-free
// path to ask instead -- FCEUX has no equivalent of Zaxnes's `chr_peek_view` -- but VPage is a
// plain pointer table, so reading it switches nothing either.
void read_planes(uint32 address, uint64_t *plane0, uint64_t *plane1)
{
	uint8_t low[8];
	uint8_t high[8];
	for (int row = 0; row < 8; row++)
	{
		const uint32 at = (address + row) & 0x3FFF;
		low[row] = *(VPage[at >> 10] + at);
		const uint32 at8 = (address + row + 8) & 0x3FFF;
		high[row] = *(VPage[at8 >> 10] + at8);
	}

	uint64_t packed0 = 0;
	uint64_t packed1 = 0;
	for (int row = 0; row < 8; row++)
	{
		packed0 |= static_cast<uint64_t>(low[row]) << (8 * row);
		packed1 |= static_cast<uint64_t>(high[row]) << (8 * row);
	}

	*plane0 = packed0;
	*plane1 = packed1;
}

// One 8x8 half of a sprite, and the MMC2/MMC4 latch moved on as its fetch would move it
// (REQ-CORE-039), exactly as Zaxnes's `emit_sprite` does.
void emit_sprite(int32_t index, int y, uint32 pattern, int x, uint8_t attribute)
{
	uint64_t plane0 = 0;
	uint64_t plane1 = 0;
	read_planes(pattern, &plane0, &plane1);
	zax_mmc2_advance_latch(static_cast<int>(pattern & 0x1000), static_cast<int>((pattern >> 4) & 0xFF));

	uint8_t flags = 0;
	if (attribute & 0x40) flags |= ZAX_TILE_MIRROR_H;
	if (attribute & 0x80) flags |= ZAX_TILE_MIRROR_V;
	if (attribute & 0x20) flags |= ZAX_TILE_HIDDEN;
	add(plane0, plane1, x, y, index, flags, attribute & 0x03);
}

} // namespace

void zax_set_tile_sink(zax_tiles_fn sink, void *user)
{
	g_sink = sink;
	g_sink_user = user;
}

int32_t zax_tiles_enabled(void)
{
	return g_sink != nullptr ? 1 : 0;
}

void zax_tiles_begin_frame(void)
{
	g_count = 0;
}

// Sprites of the band `line / 8`, at the start of the line where `(line & 7) == 7`.
void zax_tiles_capture_sprites(int line)
{
	if (g_sink == nullptr || !(PPU[1] & 0x10) || line < 0 || line >= kVisibleLines)
	{
		return;
	}
	if ((line & 7) != 7)
	{
		return;
	}

	const int band = line / 8;
	const uint32 table = (PPU[0] & 0x08) != 0 ? 0x1000u : 0x0000u;
	const bool tall = (PPU[0] & 0x20) != 0;

	// The sprites of this band, in OAM order.
	int order[64];
	int count = 0;
	for (int n = 0; n < 64; n++)
	{
		const int top = static_cast<int>(SPRAM[(n * 4) + 0]) + 1;
		if (top < kVisibleLines && (top / 8) == band)
		{
			order[count++] = n;
		}
	}

	// REQ-CORE-039 and REQ-CORE-044: on MMC2 and MMC4 the pattern a tile shows depends on the
	// tiles fetched before it on the line, through the $FD/$FE latches. The capture therefore
	// walks the line in DISPLAY order and moves the latch forward as it goes, which is why the
	// sprites of one capture must be emitted by increasing x on those two boards, OAM number
	// breaking ties. An insertion sort, because the order has to be stable so that equal x values
	// stay in OAM order (REQ-ARCH-012) -- Zaxnes's `sort_sprites_by_x` is the same algorithm for
	// the same reason.
	const int saved_latches = zax_mmc2_latches();
	if (saved_latches != 0)
	{
		for (int i = 1; i < count; i++)
		{
			const int current = order[i];
			const uint8_t current_x = SPRAM[(current * 4) + 3];
			int j = i;
			while (j > 0 && SPRAM[(order[j - 1] * 4) + 3] > current_x)
			{
				order[j] = order[j - 1];
				j--;
			}
			order[j] = current;
		}
	}

	for (int i = 0; i < count; i++)
	{
		const int n = order[i];
		const int top = static_cast<int>(SPRAM[(n * 4) + 0]) + 1;
		const uint32 tile = SPRAM[(n * 4) + 1];
		const uint8_t attribute = SPRAM[(n * 4) + 2];
		const int x = SPRAM[(n * 4) + 3];

		if (!tall)
		{
			emit_sprite(n, top, table + (tile * 16), x, attribute);
			continue;
		}

		// 8x16: the table is bit 0 of the tile number and the pair is (T & $FE, T | 1); a
		// vertical flip swaps the halves as well as flipping each. The lower half is a record
		// of its own, numbered 64 + n, which is Zaxnes's numbering (REQ-CORE-043).
		const uint32 tall_table = (tile & 1) != 0 ? 0x1000u : 0x0000u;
		const bool flipped = (attribute & 0x80) != 0;
		const uint32 upper = flipped ? (tile | 1) : (tile & 0xFE);
		const uint32 lower = flipped ? (tile & 0xFE) : (tile | 1);

		emit_sprite(n, top, tall_table + (upper * 16), x, attribute);
		if (top + 8 < kVisibleLines)
		{
			emit_sprite(64 + n, top + 8, tall_table + (lower * 16), x, attribute);
		}
	}

	// And the latch put back, so that the emulation is unchanged whether or not records were
	// built (REQ-CORE-033). A state of 0 means another board and does nothing.
	zax_mmc2_set_latches(saved_latches);
}

// The 33-tile background row owed by `line`, when the fine Y scroll of its row address is 1.
// Called from zax_tiles_end_line, which is the last thing DoLine does (R2-005).
static void zax_tiles_capture_background(int line)
{
	if (g_sink == nullptr || !(PPU[1] & 0x08) || line < 0 || line >= kVisibleLines)
	{
		return;
	}

	const uint32 v = zax_row_start;
	if (((v >> 12) & 0x07) != 1)
	{
		return;
	}

	// The exception of the original (REQ-CORE-037, justification; zax-nes/src/ppu/tiles.rs:227):
	// no row is captured on line 0 under vertical mirroring. Lot FCEUX-6 step 3 found this
	// missing on `other/high-hopes.nes`, where FCEUX emitted a 33rd row at y = -1 that Zaxnes
	// does not -- 32 records of a row the game does not show.
	if (line == 0 && vertical_mirroring())
	{
		return;
	}

	const uint32 coarse_x = v & 0x1F;
	const uint32 coarse_y = (v >> 5) & 0x1F;
	const uint32 nametable = (v >> 10) & 0x03;
	const int fine_x = XOffset;
	const uint32 pattern_table = (PPU[0] & 0x10) != 0 ? 0x1000u : 0x0000u;
	const int row_index = line / 8;
	const int y = line - 1;

	// REQ-CORE-039: on MMC2 and MMC4 the row is walked in display order with the $FD/$FE latch
	// moving forward tile by tile, and the real latch put back afterwards (REQ-CORE-033). The
	// loop below already goes left to right, so only the save and the restore are needed here.
	const int saved_latches = zax_mmc2_latches();

	for (int k = 0; k < kColumns; k++)
	{
		const int x = (8 * k) - fine_x;
		if (x >= 256)
		{
			// k = 32 with fine X at 0: a row has 32 records, otherwise 33 (REQ-CORE-038).
			continue;
		}

		uint32 column = (coarse_x + static_cast<uint32>(k)) & 0x3F;
		uint32 table = nametable;
		if (column > 31)
		{
			// The horizontally neighbouring nametable; the cart's mirroring then applies,
			// which is what reading through vnapage does for us.
			table ^= 1;
			column -= 32;
		}

		const uint32 nametable_address = 0x2000u | (table << 10) | (coarse_y << 5) | column;
		const uint8_t tile = vnapage[(nametable_address >> 10) & 3][nametable_address & 0x3FF];

		const uint32 attribute_address =
			0x23C0u | (table << 10) | ((coarse_y & 0x1C) << 1) | (column >> 2);
		const uint8_t attribute =
			vnapage[(attribute_address >> 10) & 3][attribute_address & 0x3FF];
		const uint32 shift = ((coarse_y & 0x02) << 1) | (column & 0x02);
		const uint8_t palette = (attribute >> shift) & 0x03;

		uint64_t plane0 = 0;
		uint64_t plane1 = 0;
		read_planes(pattern_table + (static_cast<uint32>(tile) * 16), &plane0, &plane1);
		zax_mmc2_advance_latch(static_cast<int>(pattern_table), static_cast<int>(tile));

		add(plane0, plane1, x, y, (row_index * kColumns) + k, ZAX_TILE_BACKGROUND, palette);
	}

	zax_mmc2_set_latches(saved_latches);
}

// The last thing DoLine does: the background row owed by the line that has just finished, then
// `zax_row_next` becomes `zax_row_start` — which is Zaxnes's own order at the last dot of a line
// (`end_capture_line` then `v_row_start = v_row_next`, zax-nes/src/ppu/mod.rs:1125-1131).
//
// The move happens whether or not a sink is installed, so that the pair is right the moment one
// is: two stores a line, which is nothing.
void zax_tiles_end_line(int line)
{
	zax_tiles_capture_background(line);
	zax_row_start = zax_row_next;
}

void zax_tiles_end_frame(void)
{
	if (g_sink == nullptr)
	{
		return;
	}

	// The 32 bytes of palette RAM as REQ-CORE-045 wants them: $3F00-$3F1F. FCEUX mirrors the
	// backdrop into PALRAM[$04], [$08] and [$0C] and keeps what the game actually wrote to
	// $3F04/$3F08/$3F0C in UPALRAM (ppu.cpp:378,449), so those three are put back here -- a
	// consumer that reads a sub-palette's colour 0 must see the backdrop, which it does either
	// way, but one that reads the raw table must see what was written.
	uint8_t palette[32];
	memcpy(palette, PALRAM, sizeof(palette));

	// FCEUX keeps what the game wrote to $3F04/$3F08/$3F0C in UPALRAM and leaves the backdrop
	// in PALRAM at those offsets (ppu.cpp:378,449), so those three are put back.
	palette[0x04] = UPALRAM[0];
	palette[0x08] = UPALRAM[1];
	palette[0x0C] = UPALRAM[2];

	// The sprite half's four "colour 0" entries, $3F10/$3F14/$3F18/$3F1C, are mirrors of the
	// background half's and FCEUX does not keep them at all -- it writes the backdrop to both
	// halves at once on a $3F00 write (ppu.cpp:445-446) and never reads the sprite copies back.
	// They read 0, which a consumer of the raw table would take for colour 0 (dark grey) rather
	// than the backdrop. Mirroring them here is what makes the table mean what REQ-CORE-045 says
	// it means; without it four of SMB's 32 entries disagreed with Zaxnes's.
	palette[0x10] = palette[0x00];
	palette[0x14] = palette[0x04];
	palette[0x18] = palette[0x08];
	palette[0x1C] = palette[0x0C];

	for (int i = 0; i < 32; i++)
	{
		palette[i] &= 0x3F;
	}

	g_sink(g_sink_user, g_records, g_count, palette);
}
