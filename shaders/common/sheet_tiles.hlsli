#ifndef RR_SHEET_TILES_HLSLI
#define RR_SHEET_TILES_HLSLI
// The water sheet's active tiles (shaders/sheet.hlsl CSSheetTiles and CSSheetStep): the substeps run only on the 16 x 16-cell tiles
// that water can reach this frame. A face moves water only when one of its two cells holds water that flows - a film of
// kSheetPrewetSheetDepth or more (common/sheet_flux.hlsli: thinner water stays put) -, so a cell gets that much only from such a
// neighbour, and the area of flowing water grows by at most one cell a substep: the substep s reads the state after s - 1 substeps,
// whose front lies at most s - 1 cells past the cells that held flowing water after the events pass. Around such a cell a substep reads
// at most three cells (the gate's donor depth along a face, the MUSCL states two away), so a tile no such cell comes within
// kSheetTileMargin of keeps every face at 0 in every substep: its cells never change and no water crosses its edges. ("Wet" below means
// that: a tile holding only cells under the wet depth but some film on the move runs too - with the old rule, a film flowing across a
// skipped tile's edge would have left the water one side of the face gave.) Shared with the unit tests (tests/test_sheet_tiles.cpp),
// which check that on the CPU reference (src/simulation/sheet_reference.h).
#include "common/compat.hlsli"
#include "common/sheet_flux.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST int kSheetTile = 16;      // cells along a tile's side: one CSSheetStep group
RR_CONST int kSheetTileMargin = 4;  // cells: how near a skipped tile no wet cell may come (one past what a substep reads around one)

// The rings of tiles around each tile that holds a wet cell after the events pass which the frame's `steps` substeps must run on. A
// wet cell lies at least kSheetTile r + 1 cells from the first tile past r rings; after s - 1 substeps it is s - 1 nearer, and that
// must stay at least kSheetTileMargin for every s up to steps: kSheetTile r >= steps + kSheetTileMargin - 2.
RR_FN int SheetTileRings(int steps) {
    return (int)((uint)max(steps + kSheetTileMargin - 2 + kSheetTile - 1, 0) / (uint)kSheetTile);
}

// Whether a tile's greatest depth (mm) makes it wet: it holds a cell whose water flows (kSheetPrewetSheetDepth or more).
RR_FN bool SheetTileWet(float maxMm) { return maxMm >= kSheetPrewetSheetDepth * 1000.0f; }

// A tile's entry in the list of tiles the substeps run on (x | y << 16), and back.
RR_FN uint SheetTilePack(uint x, uint y) { return x | (y << 16u); }
RR_FN uint2 SheetTileUnpack(uint v) {
    uint2 t;
    t.x = v & 0xFFFFu;
    t.y = v >> 16u;
    return t;
}

RR_NAMESPACE_END

#endif
