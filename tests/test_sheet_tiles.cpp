// The water sheet's active tiles (common/sheet_tiles.hlsli; shaders/sheet.hlsl CSSheetTiles and CSSheetStep): which 16 x 16-cell tiles a
// frame's substeps run on, and the seams between those and the tiles they skip. Checked on the CPU reference
// (src/simulation/sheet_reference.h), whose substep computes every face of the glass: in no substep of the frame may a face touching a
// skipped tile move water, nor a cell of a skipped tile change - then skipping them is exact and no water is made or lost at a seam.
#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "common/sheet_tiles.hlsli"
#include "simulation/sheet_reference.h"

namespace H = rr::hlsl;
using rr::hlsl::float2;
using rr::sim::SheetRefConfig;
using rr::sim::SheetReference;

namespace {

constexpr float kGt = 9.2184f; // m/s^2: gravity along a glass raked 20 deg from vertical (as tests/test_sheet_flux.cpp)
constexpr float kGn = 3.3552f; // m/s^2: across it

SheetRefConfig Glass(int nx, int ny) {
    SheetRefConfig c;
    c.nx = nx;
    c.ny = ny;
    c.gravity = float2(0.0f, -kGt);
    c.gravityPerp = kGn;
    return c;
}

// The tiles a frame of `steps` substeps runs on, by the GPU's rule with `rings` rings (SheetTileRings(steps) there): those within
// `rings` tiles of one that holds a wet cell now. Row-major over tilesX x tilesY.
std::vector<char> ActiveTiles(const SheetReference& s, int rings, int& tilesX, int& tilesY) {
    const SheetRefConfig& c = s.Config();
    tilesX = (c.nx + H::kSheetTile - 1) / H::kSheetTile;
    tilesY = (c.ny + H::kSheetTile - 1) / H::kSheetTile;
    std::vector<float> deepest(static_cast<size_t>(tilesX) * tilesY, 0.0f);
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i) {
            float& d = deepest[static_cast<size_t>(j / H::kSheetTile) * tilesX + i / H::kSheetTile];
            d = std::max(d, s.Depth()[s.Index(i, j)] * 1000.0f); // mm, as the events pass keeps it
        }
    std::vector<char> active(deepest.size(), 0);
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx)
            for (int y = std::max(ty - rings, 0); y <= std::min(ty + rings, tilesY - 1); ++y)
                for (int x = std::max(tx - rings, 0); x <= std::min(tx + rings, tilesX - 1); ++x)
                    if (H::SheetTileWet(deepest[static_cast<size_t>(y) * tilesX + x])) active[static_cast<size_t>(ty) * tilesX + tx] = 1;
    return active;
}

struct Seams {
    int skippedTiles = 0;  // tiles the rule skips this frame
    int changedCells = 0;  // cell-substeps where a skipped cell changed
    int movingFaces = 0;   // face-substeps where a face touching a skipped cell carried water
};

// One frame's substeps after its events: the tiles from `rings` rings, then `steps` substeps of dtSub, each checked.
Seams RunFrame(SheetReference& s, int rings, int steps, float dtSub) {
    const SheetRefConfig& c = s.Config();
    int tx = 0, ty = 0;
    const std::vector<char> active = ActiveTiles(s, rings, tx, ty);
    auto skipped = [&](int i, int j) {
        return i >= 0 && j >= 0 && i < c.nx && j < c.ny && !active[static_cast<size_t>(j / H::kSheetTile) * tx + i / H::kSheetTile];
    };
    Seams r;
    for (char a : active) r.skippedTiles += a ? 0 : 1;
    const std::vector<float> before = s.Depth();
    for (int k = 0; k < steps; ++k) {
        s.Substep(dtSub);
        for (int j = 0; j < c.ny; ++j)
            for (int i = 0; i < c.nx; ++i)
                if (skipped(i, j) && s.Depth()[s.Index(i, j)] != before[s.Index(i, j)]) ++r.changedCells;
        for (int j = 0; j < c.ny; ++j)
            for (int f = 0; f <= c.nx; ++f)
                if ((skipped(f - 1, j) || skipped(f, j)) && s.FacesX()[static_cast<size_t>(j) * (c.nx + 1) + f] != 0.0f) ++r.movingFaces;
        for (int j = 0; j <= c.ny; ++j)
            for (int i = 0; i < c.nx; ++i)
                if ((skipped(i, j - 1) || skipped(i, j)) && s.FacesY()[static_cast<size_t>(j) * c.nx + i] != 0.0f) ++r.movingFaces;
    }
    return r;
}

} // namespace

RR_TEST(SheetTiles_RingsCoverTheFront) {
    // Enough rings that no wet cell comes within kSheetTileMargin of a skipped tile in `steps` substeps, and no more.
    for (int steps = 0; steps <= 48; ++steps) {
        const int r = H::SheetTileRings(steps);
        RR_CHECK(H::kSheetTile * r + 2 - steps >= H::kSheetTileMargin);
        RR_CHECK(r == 0 || H::kSheetTile * (r - 1) + 2 - steps < H::kSheetTileMargin);
    }
    RR_CHECK_EQ(H::SheetTileRings(1), 1);
    RR_CHECK_EQ(H::SheetTileRings(14), 1);
    RR_CHECK_EQ(H::SheetTileRings(15), 2);
    RR_CHECK_EQ(H::SheetTileRings(H::kSheetMaxSubsteps), 2);
    for (H::uint y = 0; y < 300u; y += 7u)
        for (H::uint x = 0; x < 300u; x += 11u) {
            const H::uint2 t = H::SheetTileUnpack(H::SheetTilePack(x, y));
            RR_CHECK(t.x == x && t.y == y);
        }
}

// Every rule on, scenes with sheet patches, lines one cell wide, bodies, heads, a patch of film-level water thick enough to flow (10-20
// um) and thinner film-level water everywhere else (so a skipped tile still holds water), with and without air shear, over the frame's
// substep counts at 15 to 144 Hz: the skipped tiles' cells never change and no face touching them moves water. And the water is kept.
RR_TEST(SheetTiles_SkippedTilesNeverChange) {
    const int stepCounts[] = {1, 5, 9, 14, 15, 20, 24};
    int frames = 0, skipped = 0, changed = 0, moving = 0;
    double worstBalance = 0.0;
    for (int scene = 0; scene < 4; ++scene) {
        SheetRefConfig c = Glass(96, 80);
        c.blockBeads = true;
        c.shed = true;
        SheetReference s(c);
        std::mt19937 rng(101u + static_cast<unsigned>(scene));
        std::uniform_real_distribution<float> u(0.0f, 1.0f);
        // Wet water in two corners of the glass only, film-level water everywhere: most tiles are skipped at first.
        for (int j = 0; j < c.ny; ++j)
            for (int i = 0; i < c.nx; ++i) {
                const float r = u(rng);
                float h = 4e-6f + 5.5e-6f * u(rng); // film-level water too thin to flow
                if (i >= 22 && i < 40 && j >= 44 && j < 57) h = 10e-6f + 10e-6f * u(rng);       // a film that flows, by the patch
                if (i < 22 && j > 56) h = 0.05e-3f + 0.35e-3f * u(rng);                          // a sheet patch
                else if (j == 60 && i < 40) h = r < 0.85f ? 30e-6f + 0.2e-3f * u(rng) : h;       // a line across
                else if (i > 76 && j < 18 && r < 0.2f) h = 0.1e-3f + 1.2e-3f * u(rng);          // bodies and heads
                s.Depth()[s.Index(i, j)] = h;
            }
        // Scenes 1 and 3: the air at speed shears the water up the glass and to the side.
        if (scene % 2 == 1) s.SetShear(float2(0.8f, 1.6f));
        s.ResetLedger();
        for (int f = 0; f < 21; ++f) {
            const int steps = stepCounts[f % 7];
            s.Events(1.0f / 60.0f);
            const float rate = std::max(s.StateRate(), 1.0f);
            const Seams r = RunFrame(s, H::SheetTileRings(steps), steps, 0.48f / rate);
            ++frames;
            skipped += r.skippedTiles;
            changed += r.changedCells;
            moving += r.movingFaces;
        }
        const double water = s.Initial() + s.Ledger().deposited;
        worstBalance = std::max(worstBalance, std::fabs(s.Balance()) / water);
    }
    std::printf("    %d frames: %d tiles skipped (of %d), skipped cells that changed %d, faces at them that moved water %d, worst balance %.1e\n",
                frames, skipped, frames * 30, changed, moving, worstBalance);
    RR_CHECK(skipped > frames * 4); // (the flowing film's patch keeps the tiles around it running)
    RR_CHECK_EQ(changed, 0);
    RR_CHECK_EQ(moving, 0);
    RR_CHECK(worstBalance <= 1e-6);
}

// A fast front: a 1 mm band on dry glass, no gate to hold it, the air pushing it down, the frame's 24 substeps at the step rule's
// Courant number (0.48) and at the scheme's stability limit (0.9). A dry cell gets wet only from a wet neighbour, so a front moves at
// most one cell a substep (SheetTileRings rests on that bound; real fronts run slower) and the 24 substeps stay inside the tiles that
// run. With no ring at all the front leaves its tile at once and a skipped cell changes: the check sees a leak.
RR_TEST(SheetTiles_TheFastestFrontStaysInside) {
    struct Front {
        int advance = 0;  // cells the front ran in the frame
        int overruns = 0; // substeps after which it had run more cells than substeps
        int changed = 0;  // cell-substeps where a skipped cell changed
    };
    auto band = [](int rings, int steps, float courant) {
        SheetRefConfig c = Glass(32, 96);
        c.gate = false;
        c.pinMap = false;
        c.gravity = float2(0.0f, -9.81f);
        c.gravityPerp = 0.0f;
        SheetReference s(c);
        for (int j = 80; j < c.ny; ++j) // the top tile row: the front starts at its lower edge, row 80
            for (int i = 0; i < c.nx; ++i) s.Depth()[s.Index(i, j)] = 1.0e-3f;
        s.SetShear(float2(0.0f, -3.0f));
        s.ResetLedger();
        const float dtSub = courant / s.StateRate();
        int tx = 0, ty = 0;
        const std::vector<char> active = ActiveTiles(s, rings, tx, ty);
        const std::vector<float> before = s.Depth();
        Front f;
        int lowest = 80;
        for (int k = 0; k < steps; ++k) {
            s.Substep(dtSub);
            for (int j = 0; j < c.ny; ++j)
                for (int i = 0; i < c.nx; ++i) {
                    const float h = s.Depth()[s.Index(i, j)];
                    if (h >= H::kSheetWetDepth) lowest = std::min(lowest, j);
                    if (!active[static_cast<size_t>(j / H::kSheetTile) * tx + i / H::kSheetTile] && h != before[s.Index(i, j)]) ++f.changed;
                }
            if (80 - lowest > k + 1) ++f.overruns;
        }
        f.advance = 80 - lowest;
        return f;
    };
    const int steps = H::kSheetMaxSubsteps;
    const int rings = H::SheetTileRings(steps);
    const float rule = H::kSheetCfl / H::kSheetCflMargin;
    const Front ok = band(rings, steps, rule), fast = band(rings, steps, 0.9f), none = band(0, steps, rule);
    std::printf("    %d substeps: the front ran %d cells at Courant %.2f, %d at 0.9 (substeps ahead of one cell each: %d, %d); skipped cells that "
                "changed with %d rings %d and %d, with none %d\n",
                steps, ok.advance, rule, fast.advance, ok.overruns, fast.overruns, rings, ok.changed, fast.changed, none.changed);
    RR_CHECK(ok.advance > 0 && fast.advance >= ok.advance);
    RR_CHECK_EQ(ok.overruns, 0); // at most one cell a substep
    RR_CHECK_EQ(fast.overruns, 0);
    RR_CHECK_EQ(ok.changed, 0);
    RR_CHECK_EQ(fast.changed, 0);
    RR_CHECK(none.changed > 0);
}
