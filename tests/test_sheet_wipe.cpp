// The wiper blades' bow wave on the water sheet (the sheet plan's section 7; the code review's L6): the bins of a blade's load,
// what a cell gives, what a bin emits and carries over, the drain's walk, the water that rides on ahead of the blade and the balance
// of shaders/common/sheet_wipe.hlsli - the same code CSSheetEvents and CSSheetWipeEmit run (shaders/sheet.hlsl) - and the spawn
// record's tag of a carried drop (common/sim_shared.hlsli).
#include "test_framework.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <utility>
#include <vector>

#include "common/sheet_flux.hlsli"
#include "common/sheet_wipe.hlsli"
#include "common/sim_shared.hlsli"
#include "simulation/sheet_reference.h"

namespace H = rr::hlsl;

namespace {

// The lab's left blade (sim::DefaultTandemLayout on the 2.3 m glass): from 0.113 to 0.667 m, 8.7 mm a bin.
constexpr float kInner = 0.1134f, kOuter = 0.667f;
constexpr H::uint kSmallest = 4u;      // nL: drop1.x = 0.004 uL
constexpr H::uint kLargest = 120000u;  // nL: drop1.y = 120 uL
// nL: the largest bow-wave drop CSSheetWipeEmit makes, what a blade carries whole (2 kBankBead)
constexpr H::uint kCarriedWhole = static_cast<H::uint>(2.0f * H::kBankBead * 1000.0f);
// mm: the depth a ride fills its cells to - the sheet's shed depth (CSSheetWipeEmit takes it from S.breakup.y)
constexpr float kRideMm = H::kSheetShedDepth * 1000.0f;

// CSSheetWipeEmit's line of a bin: kWipeLineCells columns along the arc, each of its `rows` places on the glass (onGlass(column, row))
// filled up to the ride's depth over what it holds (holdsMm(column, row), mm); a place past the glass's edge takes all that is left (out
// over that edge). Returns what each place got (nL; place column x rows + row); `left` is what the line could not take (it stays with
// the blade, which throws it off where it turns back).
template <class Holds, class On>
std::vector<H::uint> LayLine(H::uint load, H::uint rows, float nlPerMm, Holds holdsMm, On onGlass, H::uint& left) {
    std::vector<H::uint> parts(H::kWipeLineCells * rows, 0u);
    left = load;
    for (H::uint k = 0; k < H::kWipeLineCells && left > 0u; ++k)
        for (H::uint j = 0; j < rows && left > 0u; ++j) {
            const H::uint part = onGlass(k, j) ? std::min(left, H::WipeRideRoom(holdsMm(k, j), kRideMm, nlPerMm)) : left;
            parts[k * rows + j] += part;
            left -= part;
        }
    return parts;
}

// CSSheetWipeEmit's throw at a stroke's end (step 3): up to kWipeThrowDrops drops of WipeThrowNl each from what a bin holds, while the
// frame's allowance lasts (allowance: drops left this frame, counted down). Returns what was thrown (nL); drops: how many.
H::uint ThrowRest(H::uint& load, H::uint minNl, H::uint maxNl, H::uint& allowance, H::uint& drops) {
    const H::uint each = H::WipeThrowNl(load, minNl, maxNl);
    H::uint thrown = 0u;
    for (H::uint q = 0; q < H::kWipeThrowDrops && each > 0u && load >= each && allowance > 0u; ++q) {
        --allowance;
        load -= each;
        thrown += each;
        ++drops;
    }
    return thrown;
}

// The lab's windshield (rain_lab: 512 x 256 cells on a 2.3 x 1.05 m pane, 4.49 x 4.10 mm) and its left blade's pivot, 3 cm under the
// bottom edge (sim::DefaultTandemLayout; the blades park at 0.03 rad, along the bottom edge, under the glass).
constexpr int kLabW = 512, kLabH = 256;
constexpr float kLabGlassW = 2.3f, kLabGlassH = 1.05f;
const H::float2 kLabPivot(-0.598f, -0.03f);
constexpr float kLabPark = 0.03f;

// shaders/sheet.hlsl SheetCellAt: the cell (column, row down the glass) under glass point g, held on the glass.
std::pair<int, int> LabCellAt(H::float2 g) {
    const float u = g.x / kLabGlassW + 0.5f, v = 1.0f - g.y / kLabGlassH;
    return {std::clamp(static_cast<int>(std::floor(u * kLabW)), 0, kLabW - 1), std::clamp(static_cast<int>(std::floor(v * kLabH)), 0, kLabH - 1)};
}
bool LabOnGlass(H::float2 g) { return std::fabs(g.x) <= 0.5f * kLabGlassW && g.y >= 0.0f && g.y <= kLabGlassH; }

// CSSheetWipeEmit's line of one bin of the lab's left blade (shaders/sheet.hlsl, step 2), cell by cell: the blade's sweep ends at angle
// `end` turning `way` (+-1), the bin's rows at radii `within` across their band; kWipeLineCells columns, each place on the glass filling
// its cell up to the ride's depth over what it holds (holdsMm, per cell, and what the line has laid this frame), a place past the glass's
// edge taking all that is left out over that edge (off: left, right, top, bottom, nL). laidNl: per cell. Returns what is left (it stays
// with the blade). placesIn: per cell, the places of the line on the glass that fell into it.
H::uint LabLine(H::uint bin, H::uint load, float end, float way, float within, const std::vector<float>& holdsMm, std::vector<std::uint64_t>& laidNl,
                std::array<std::uint64_t, 4>& off, std::vector<int>* placesIn = nullptr) {
    const float cellM = std::max(kLabGlassW / kLabW, kLabGlassH / kLabH);
    const float nlPerMm = (kLabGlassW / kLabW) * (kLabGlassH / kLabH) * 1e9f;
    const H::uint rows = H::WipeRideRows((kOuter - kInner) / H::kWipeLoadBins, cellM);
    H::uint left = load;
    for (H::uint k = 0; k < H::kWipeLineCells && left > 0u; ++k)
        for (H::uint j = 0; j < rows && left > 0u; ++j) {
            const float rj = std::max(H::WipeBinRadius(bin, kInner, kOuter, (static_cast<float>(j) + within) / static_cast<float>(rows)), 2e-3f);
            const float lead = H::WipeRideLead(rj, cellM, 0.0f), along = cellM / rj;
            const H::float2 at = H::WipeBladePoint(kLabPivot, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), end + way * (lead + static_cast<float>(k) * along), rj);
            const auto [cx, cy] = LabCellAt(at);
            const size_t ci = static_cast<size_t>(cy) * kLabW + static_cast<size_t>(cx);
            if (!LabOnGlass(at)) {
                off[H::WipeEdgePast(at, H::float2(kLabGlassW, kLabGlassH))] += left;
                left = 0u;
                break;
            }
            if (placesIn) ++(*placesIn)[ci];
            const H::uint part = std::min(left, H::WipeRideRoom(holdsMm[ci] + static_cast<float>(laidNl[ci]) / nlPerMm, kRideMm, nlPerMm));
            laidNl[ci] += part;
            left -= part;
        }
    return left;
}

} // namespace

RR_TEST(SheetWipe_BinOfARadius) {
    const H::uint last = H::kWipeLoadBins - 1u;
    RR_CHECK_EQ(H::WipeLoadBin(kInner, kInner, kOuter), 0u);
    RR_CHECK_EQ(H::WipeLoadBin(kOuter - 1e-5f, kInner, kOuter), last);
    RR_CHECK_EQ(H::WipeLoadBin(kOuter, kInner, kOuter), last);         // the tip itself: the end bin
    RR_CHECK_EQ(H::WipeLoadBin(kInner - 0.05f, kInner, kOuter), 0u);   // outside: the end bins
    RR_CHECK_EQ(H::WipeLoadBin(kOuter + 0.05f, kInner, kOuter), last);
    RR_CHECK_EQ(H::WipeLoadBin(kInner + 32.5f / 64.0f * (kOuter - kInner), kInner, kOuter), 32u); // the middle of bin 32
    // Every radius on the blade lies in its bin's span, and the drops' own rule (shaders/sim.hlsl: reach x bins) gives the same bin.
    std::mt19937 rng(7u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    int outside = 0, other = 0;
    for (int k = 0; k < 100000; ++k) {
        const float reach = uni(rng) * 0.999999f;
        const float rad = kInner + reach * (kOuter - kInner);
        const H::uint b = H::WipeLoadBin(rad, kInner, kOuter);
        const float lo = H::WipeBinRadius(b, kInner, kOuter, 0.0f), hi = H::WipeBinRadius(b, kInner, kOuter, 1.0f);
        if (rad < lo - 1e-6f || rad > hi + 1e-6f) ++outside;
        const float simReach = (rad - kInner) / std::max(kOuter - kInner, 1e-3f);
        if (static_cast<H::uint>(simReach * static_cast<float>(H::kWipeLoadBins)) != b) ++other;
    }
    std::printf("    100000 radii: %d outside their bin's span, %d in another bin than the drops' rule gives\n", outside, other);
    RR_CHECK_EQ(outside, 0);
    RR_CHECK(other <= 2); // (float rounding exactly at a bin's edge)
    // The bins tile the blade: each one 1/64 of it, the drop's radius jittered across the bin stays in it.
    RR_CHECK_NEAR(H::WipeBinRadius(0u, kInner, kOuter, 0.0f), kInner, 1e-6);
    RR_CHECK_NEAR(H::WipeBinRadius(last, kInner, kOuter, 1.0f), kOuter, 1e-6);
    RR_CHECK_NEAR(H::WipeBinRadius(10u, kInner, kOuter, 1.0f) - H::WipeBinRadius(10u, kInner, kOuter, 0.0f), (kOuter - kInner) / 64.0f, 1e-6);
}

RR_TEST(SheetWipe_CellGivesWholeNanolitres) {
    // What a cell gives is a whole number of nL, the excess rounded up or down with the fraction as the odds: exact on average,
    // never more than a nanolitre off.
    std::mt19937 rng(11u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    for (float excess : {0.0f, 0.3f, 1.0f, 17.55f, 1755.4f, 21060.25f}) {
        double sum = 0.0;
        int off = 0;
        constexpr int kN = 200000;
        for (int k = 0; k < kN; ++k) {
            const H::uint nl = H::WipeTakeNl(excess, uni(rng));
            sum += nl;
            if (static_cast<double>(nl) < std::floor(excess) || static_cast<double>(nl) > std::floor(excess) + 1.0) ++off;
        }
        std::printf("    excess %.2f nL: mean taken %.4f nL\n", excess, sum / kN);
        RR_CHECK_EQ(off, 0);
        RR_CHECK_NEAR(sum / kN, excess, 0.005 + 1e-6 * excess);
    }
    RR_CHECK_EQ(H::WipeTakeNl(-3.0f, 0.99f), 0u); // nothing over what the blade leaves: nothing taken
}

RR_TEST(SheetWipe_BinCarriesOverWhatItCannotEmit) {
    const H::uint minNl = H::kWipeEmitMinNl;
    // Under 1 uL a bin waits; it emits all of it once the blade has swept enough into it.
    H::uint load = 600u;
    RR_CHECK_EQ(H::WipeEmitNl(load, minNl, kLargest, true), 0u);
    load += 600u; // the next frame's sweep
    const H::uint out = H::WipeEmitNl(load, minNl, kLargest, true);
    RR_CHECK_EQ(out, 1200u);
    load -= out;
    RR_CHECK_EQ(load, 0u);
    // What the budget refuses waits, whole, for the next frame.
    load = 5000u;
    RR_CHECK_EQ(H::WipeEmitNl(load, minNl, kLargest, false), 0u);
    RR_CHECK_EQ(H::WipeEmitNl(load, minNl, kLargest, true), 5000u);
    // More than the largest drop: one largest drop a frame, the rest waits.
    load = 300000u;
    H::uint frames = 0, emitted = 0;
    while (load > 0u && frames < 10u) {
        const H::uint e = H::WipeEmitNl(load, minNl, kLargest, true);
        RR_CHECK(e <= kLargest);
        load -= e;
        emitted += e;
        ++frames;
    }
    RR_CHECK_EQ(frames, 3u);
    RR_CHECK_EQ(emitted, 300000u);
    // The kernel's drops take no more than a blade carries whole (2 kBankBead = 8 uL): 37 uL makes an 8 uL drop, 29 uL go on.
    RR_CHECK_EQ(kCarriedWhole, 8000u);
    RR_CHECK_EQ(H::WipeEmitNl(37000u, minNl, kCarriedWhole, true), 8000u);
    // Draining (the solver stopped), the minimum is the smallest drop.
    RR_CHECK_EQ(H::WipeEmitNl(5u, kSmallest, kLargest, true), 5u);
    RR_CHECK_EQ(H::WipeEmitNl(3u, kSmallest, kLargest, true), 0u);
}

RR_TEST(SheetWipe_DrainLeavesLessThanADrop) {
    // The drain's walk hands what is under the smallest drop outward along the blade: the arm's water is kept, every bin but the
    // tip ends empty or able to make a drop, and after one emission what is left of the arm is under the smallest drop.
    std::mt19937 rng(23u);
    std::uniform_int_distribution<int> small(0, 6), big(0, 4000);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    int bad = 0, kept = 0;
    H::uint worstLeft = 0;
    for (int trial = 0; trial < 2000; ++trial) {
        std::vector<H::uint> bins(H::kWipeLoadBins);
        std::uint64_t before = 0;
        for (auto& b : bins) {
            const float pick = uni(rng);
            b = pick < 0.6f ? static_cast<H::uint>(small(rng)) : (pick < 0.9f ? 0u : static_cast<H::uint>(big(rng)));
            before += b;
        }
        H::uint carry = 0;
        for (H::uint k = 0; k < H::kWipeLoadBins; ++k) bins[k] = H::WipeDrainKeep(bins[k] + carry, kSmallest, k + 1u == H::kWipeLoadBins, carry);
        std::uint64_t after = 0;
        for (H::uint k = 0; k < H::kWipeLoadBins; ++k) {
            after += bins[k];
            if (k + 1u < H::kWipeLoadBins && bins[k] != 0u && bins[k] < kSmallest) ++bad;
        }
        if (after != before) ++kept;
        std::uint64_t left = 0;
        for (auto& b : bins) left += b - H::WipeEmitNl(b, kSmallest, kLargest, true);
        worstLeft = std::max(worstLeft, static_cast<H::uint>(left));
    }
    std::printf("    2000 random arms: %d bins under a drop before the tip, %d arms not kept, most left after one emission %u nL\n", bad, kept,
                worstLeft);
    RR_CHECK_EQ(bad, 0);
    RR_CHECK_EQ(kept, 0);
    RR_CHECK(worstLeft < kSmallest);
}

RR_TEST(SheetWipe_WaterBalances) {
    // A blade over many frames, both ways the kernel treats what makes no drop: kept in the bins (the A/B), or riding on ahead of the
    // blade in the sheet as its line (the source, laid into its cells the next frame, which the blade sweeps up again), what the line
    // cannot take staying with the blade and thrown off as drops on the frames it turns back. Cells under the sweep give whole nanolitres
    // (the events pass); a bin makes one drop once it holds 1 uL, of no more than a blade carries whole, when the budget lets it
    // (CSSheetWipeEmit). At every frame: the cells' loss = what the bins gained = the ledger's wiped; wiped = emitted (the thrown drops
    // included) + returned + held; returned = what was laid back into cells + what is still riding. All exact, in whole nanolitres.
    for (int ride = 0; ride < 2; ++ride) {
        std::mt19937 rng(31u + static_cast<unsigned>(ride));
        std::uniform_real_distribution<float> uni(0.0f, 1.0f);
        std::vector<H::uint> bins(2 * H::kWipeLoadBins, 0u);
        struct Part {
            size_t bin; // arm x kWipeLoadBins + bin
            H::uint nl;
        };
        std::vector<Part> source; // the line's cells: what each bin laid ahead of its blade, part by part (the next frame's events pass)
        double cellLossMm = 0.0, cellLossNl = 0.0;
        std::uint64_t wiped = 0, emitted = 0, returned = 0, laidBack = 0, retaken = 0, drops = 0, refused = 0, spillIn = 0, thrown = 0;
        int badDrops = 0, unbalanced = 0, rideOff = 0, worstRetake = 0, tooDeep = 0, strokeEnds = 0;
        double deepestMm = 0.0;
        const float nlPerMm = 17.55f * 1000.0f; // a 4.5 x 3.9 mm cell: 17.55 uL per mm of depth
        const float keepMm = H::kSheetTrailDepth * 1000.0f; // the trail film (the rubber's own film is the film field's)
        const H::uint rows = H::WipeRideRows((kOuter - kInner) / H::kWipeLoadBins, 0.0045f);
        const float capNl = kRideMm * nlPerMm;
        for (int frame = 0; frame < 3000; ++frame) {
            // The events pass: last frame's ride is laid into its cells (on the film the blade left there) and swept up again as the
            // blade comes on, with up to 900 new cells per arm, 0 to 0.3 mm deep (light parts and the pass's thick ones).
            struct Cell {
                float h, rad;
                int arm;
                H::uint laid; // nL of the ride laid into it this frame (0: a new cell)
            };
            std::vector<Cell> swept;
            for (const Part& part : source) {
                if (part.nl == 0u) continue;
                swept.push_back({keepMm + static_cast<float>(part.nl) / nlPerMm, H::WipeBinRadius(static_cast<H::uint>(part.bin % H::kWipeLoadBins), kInner, kOuter, 0.5f),
                                 static_cast<int>(part.bin / H::kWipeLoadBins), part.nl});
                laidBack += part.nl;
            }
            source.clear();
            for (int arm = 0; arm < 2; ++arm) {
                const int cells = static_cast<int>(uni(rng) * 900.0f);
                for (int c = 0; c < cells; ++c) {
                    const float h = uni(rng) < 0.3f ? 0.0f : uni(rng) * uni(rng) * 0.3f;
                    if (h > keepMm) swept.push_back({h, kInner + uni(rng) * (kOuter - kInner), arm, 0u});
                }
            }
            for (const Cell& c : swept) {
                const H::uint nl = H::WipeTakeNl((c.h - keepMm) * nlPerMm, uni(rng));
                const float hAfter = c.h - static_cast<float>(nl) / nlPerMm;
                RR_CHECK(hAfter > 0.0f);
                cellLossMm += c.h - hAfter;
                cellLossNl += nl;
                if (c.laid > 0u) { // the ride comes back whole, but for the float depth's rounding
                    retaken += nl;
                    // (a cell under the ride's depth: the tip's last cell of this model, where everything the others cannot take ends,
                    // grows to metres of depth, whose float carries tens of nanolitres of rounding)
                    if (c.laid <= static_cast<H::uint>(capNl))
                        worstRetake = std::max(worstRetake, std::abs(static_cast<int>(nl) - static_cast<int>(c.laid)));
                }
                bins[static_cast<size_t>(c.arm) * H::kWipeLoadBins + H::WipeLoadBin(c.rad, kInner, kOuter)] += nl;
                wiped += nl;
            }
            // The emission: the budget lets through a random share of the candidates; the rest rides on or waits. Riding on (the
            // solver runs), the load first takes back what the carried drops spilled at this bin (up to 20 uL now and then).
            const float budgetShare = uni(rng);
            std::uint64_t held = 0, riding = 0;
            for (size_t b = 0; b < bins.size(); ++b) {
                if (ride && uni(rng) < 0.1f) {
                    const H::uint spill = static_cast<H::uint>(uni(rng) * 20000.0f);
                    bins[b] += spill;
                    spillIn += spill;
                }
                const bool allowed = uni(rng) < budgetShare;
                const H::uint want = H::WipeEmitNl(bins[b], H::kWipeEmitMinNl, kCarriedWhole, true);
                const H::uint e = H::WipeEmitNl(bins[b], H::kWipeEmitMinNl, kCarriedWhole, allowed);
                if (want > 0u && e == 0u) ++refused;
                if (e > 0u) {
                    if (e < H::kWipeEmitMinNl || e > kCarriedWhole) ++badDrops;
                    ++drops;
                }
                bins[b] -= e;
                emitted += e;
            }
            if (ride) {
                // Riding on: each bin's line over its rows, kWipeLineCells columns at the ride's depth; the rest stays with the blade. (The
                // line's cells lie past the blade, on glass it has not swept yet: empty and on the glass in this model.) One frame in ten
                // the blade turns back: each bin throws what is left as up to kWipeThrowDrops drops while a random allowance lasts.
                const bool strokeEnd = uni(rng) < 0.1f;
                strokeEnds += strokeEnd ? 1 : 0;
                H::uint allowance = static_cast<H::uint>(uni(rng) * static_cast<float>(H::kWipeThrowAllowance));
                for (size_t b = 0; b < bins.size(); ++b) {
                    if (bins[b] == 0u) continue;
                    H::uint left = 0u;
                    const std::vector<H::uint> parts =
                        LayLine(bins[b], rows, nlPerMm, [](H::uint, H::uint) { return 0.0f; }, [](H::uint, H::uint) { return true; }, left);
                    // No place deeper than the ride's depth (the cells are empty and on the glass here: each takes capNl at most).
                    for (H::uint part : parts) {
                        if (part == 0u) continue;
                        if (part > static_cast<H::uint>(capNl)) ++tooDeep;
                        deepestMm = std::max(deepestMm, static_cast<double>(part) / nlPerMm);
                        source.push_back({b, part});
                        returned += part;
                    }
                    bins[b] = left;
                    if (strokeEnd) {
                        H::uint n = 0u;
                        const H::uint t = ThrowRest(bins[b], H::kWipeEmitMinNl, kLargest, allowance, n);
                        thrown += t;
                        emitted += t;
                        drops += n;
                    }
                }
            }
            for (auto v : bins) held += v;
            for (const Part& part : source) riding += part.nl;
            if (wiped + spillIn != emitted + returned + held) ++unbalanced;
            if (returned != laidBack + riding) ++rideOff;
        }
        std::uint64_t held = 0, riding = 0;
        for (auto b : bins) held += b;
        for (const Part& part : source) riding += part.nl;
        std::printf("    %s, 3000 frames: wiped %.3f mL (+ %.3f mL of drops' spill), emitted %.3f mL in %llu drops (thrown at %d stroke ends "
                    "%.3f mL), rode on %.3f mL (swept up again %.3f mL, riding at the end %.4f mL), held %.4f mL, %llu bins refused; cells lost "
                    "%.3f mL (%.6f mL off the whole nL); a line swept up again within %d nL; the deepest line cell %.3f mm\n",
                    ride ? "riding on" : "kept in the bins", wiped * 1e-6, spillIn * 1e-6, emitted * 1e-6, static_cast<unsigned long long>(drops),
                    strokeEnds, thrown * 1e-6, returned * 1e-6, retaken * 1e-6, riding * 1e-6, held * 1e-6, static_cast<unsigned long long>(refused),
                    cellLossMm * nlPerMm * 1e-6, (cellLossMm * nlPerMm - cellLossNl) * 1e-6, worstRetake, deepestMm);
        RR_CHECK_EQ(unbalanced, 0);
        RR_CHECK_EQ(rideOff, 0);
        RR_CHECK_EQ(badDrops, 0);
        RR_CHECK_EQ(tooDeep, 0); // (per place; per cell with the lab's geometry: SheetWipe_LineInCellsWithTheLabsBlades)
        RR_CHECK_EQ(wiped + spillIn, emitted + returned + held);
        RR_CHECK_EQ(static_cast<std::uint64_t>(cellLossNl), wiped);
        // The cells' loss in float mm matches the whole nanolitres to the float's rounding.
        RR_CHECK(std::fabs(cellLossMm * nlPerMm - cellLossNl) < 1e-4 * cellLossNl);
        if (ride) {
            RR_CHECK(thrown > 0u);       // the stroke ends threw what the line could not take
            RR_CHECK(worstRetake <= 2);  // a laid line is a float depth: a nanolitre or two of rounding either way
            RR_CHECK(deepestMm <= kRideMm + 1e-4);
        } else {
            RR_CHECK(returned == 0u && riding == 0u && spillIn == 0u); // kept (and draining), the spill is not taken back
        }
    }
}

RR_TEST(SheetWipe_DropIsBornAheadOfTheBlade) {
    // The bin's drop lies on the blade's line at its radius, kWipeLead ahead of the sweep's end in the stroke's way: along the arm
    // (offset 0) and with the blade beside its arm's line.
    const H::float2 pivot(-0.598f, -0.03f);
    for (float offset : {0.0f, 0.02f, -0.015f}) {
        for (float way : {1.0f, -1.0f}) {
            const float end = 0.9f, rad = 0.4f;
            const H::float2 p = H::WipeBladePoint(pivot, offset, H::float4(0.0f, 0.0f, 0.0f, 0.0f), end + H::kWipeLead * way, rad);
            const H::float2 rel = p - pivot;
            RR_CHECK_NEAR(H::length(rel), rad, 1e-5);
            // The blade angle that brings the blade to it (shaders/sim.hlsl PastBlade): the sweep's end plus the lead.
            const float blade = std::atan2(rel.y, rel.x) - std::asin(offset / rad);
            RR_CHECK_NEAR(blade, end + H::kWipeLead * way, 1e-5);
            // It lies offset beside the arm's line at that angle (left of the blade's direction).
            const float a = end + H::kWipeLead * way;
            const float beside = -std::sin(a) * rel.x + std::cos(a) * rel.y;
            RR_CHECK_NEAR(beside, offset, 1e-5);
        }
    }
    // 0.02 rad at 0.4 m is 8 mm ahead of the blade.
    RR_CHECK_NEAR(H::kWipeLead * 0.4f, 0.008, 1e-6);
}

RR_TEST(SheetWipe_LineLiesPastTheBlade) {
    // The line a blade lays ahead of itself lies at least kWipeRideCellsAhead cells past the blade's line at the sweep's end (so the
    // cell's centre lies ahead of the blade, where the next frames' sweep reaches it), never nearer than kWipeLead, kWipeLineCells
    // columns wide. Where the blade turns back, the line left past the stroke's end lies beyond the next stroke's reach back
    // (kWipeBackCells): the nearest line cell's centre is at least half a cell short of the line's lead. And a blade's sweep reaches
    // ahead of where it started the frame at least past the cells of the line it laid last frame (WipeLineReach): a slow blade gathers
    // its last line up again, so its last frames' lines do not stack into a band at its stroke's end.
    const float cell = 0.0045f;
    RR_CHECK(H::kWipeRideCellsAhead - 0.5f > H::kWipeBackCells);
    RR_CHECK_EQ(H::kWipeLineCells, 1u);
    for (float rad : {0.05f, 0.1134f, 0.2f, 0.4f, 0.667f}) {
        const float lead = H::WipeRideLead(rad, cell, 0.0f);
        RR_CHECK(lead >= H::kWipeLead);
        RR_CHECK(lead * rad >= H::kWipeRideCellsAhead * cell - 1e-7f);
        RR_CHECK(lead * rad - 0.5f * cell > H::kWipeBackCells * cell);
        const float far = lead + static_cast<float>(H::kWipeLineCells) * cell / rad; // the line's far side
        RR_CHECK(H::WipeLineReach(rad, cell, 0.0f) * rad >= (lead + 0.5f * cell / rad) * rad + 1e-6f);
        std::printf("    radius %.3f m: line from %.1f to %.1f mm past the blade (the sweep reaches %.1f mm back and, from where it started the frame, "
                    "%.1f mm ahead)\n",
                    rad, (lead - 0.5f * cell / rad) * rad * 1000.0f, (far - 0.5f * cell / rad) * rad * 1000.0f, H::kWipeBackCells * cell * 1000.0f,
                    H::WipeLineReach(rad, cell, 0.0f) * rad * 1000.0f);
    }
    // At the tip of the lab's blade 2.5 cells is 11.25 mm, under kWipeLead's 13.3 mm: the lead wins.
    RR_CHECK_NEAR(H::WipeRideLead(0.667f, cell, 0.0f), H::kWipeLead, 1e-7);
    // A blade that moved less than the line's reach in the frame sweeps up to it; one that moved further sweeps up to where it is.
    {
        float rad = 0.0f;
        const float r = 0.4f, from = 1.0f, lineAt = from + H::WipeRideLead(r, cell, 0.0f); // last frame's line, laid ahead of this frame's start
        const H::float2 line = H::WipeBladePoint(kLabPivot, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), lineAt, r);
        RR_CHECK(H::WipeSweepHolds(line, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, from + 0.2f * cell / r, cell, 0.0f, rad));   // crawling: gathered
        RR_CHECK(!H::WipeSweepHolds(line, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, from - 0.2f * cell / r, cell, 0.0f, rad));  // turned back: kept
        const H::float2 beyond = H::WipeBladePoint(kLabPivot, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from + 10.0f * cell / r, r);
        RR_CHECK(!H::WipeSweepHolds(beyond, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, from + 0.2f * cell / r, cell, 0.0f, rad)); // not further
        RR_CHECK(H::WipeSweepHolds(beyond, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, from + 10.5f * cell / r, cell, 0.0f, rad)); // a fast blade
    }
    const H::uint parts = 64u;
    for (H::uint total : {0u, 1u, 2u, 3u, 7999u, 8000u, 123457u}) {
        H::uint sum = 0, lo = ~0u, hi = 0;
        for (H::uint k = 0; k < parts; ++k) {
            const H::uint part = H::WipeSplitNl(total, parts, k);
            sum += part;
            lo = std::min(lo, part);
            hi = std::max(hi, part);
        }
        RR_CHECK_EQ(sum, total);
        RR_CHECK(hi - lo <= 1u);
    }
}

RR_TEST(SheetWipe_TheGamesLaneLeadIsTheSameAtEveryRadius) {
    // A blade fed by the engine's own blades pushes its water to the game's lane: its glass config's drops_moving_offset ahead of the
    // blade's line, the same in metres at every radius (2026-11-15; ETS2 15 mm, ATS 10 mm). The drop a bin makes lies exactly there; the
    // line ridden in the sheet there too, but never nearer than kWipeRideCellsAhead cells, so the invariants above hold with any lead.
    const float cell = 0.0045f;
    for (float laneM : {0.010f, 0.015f, 0.03f}) {
        for (float rad : {0.05f, 0.1134f, 0.2f, 0.4f, 0.667f, 1.0f}) {
            RR_CHECK_NEAR(H::WipeLeadAngle(rad, laneM) * rad, laneM, 1e-7);
            const float lead = H::WipeRideLead(rad, cell, laneM);
            RR_CHECK_NEAR(lead * rad, std::max(laneM, H::kWipeRideCellsAhead * cell), 1e-7);
            RR_CHECK(lead * rad - 0.5f * cell > H::kWipeBackCells * cell);
            RR_CHECK(H::WipeLineReach(rad, cell, laneM) * rad >= (lead + 0.5f * cell / rad) * rad + 1e-6f);
        }
    }
    // ETS2's 15 mm is past the 4.5 mm map's floor (11.25 mm) and taken as it is; ATS's 10 mm is under it and the line keeps the floor.
    RR_CHECK_NEAR(H::WipeRideLead(0.667f, cell, 0.015f) * 0.667f, 0.015, 1e-7);
    RR_CHECK_NEAR(H::WipeRideLead(0.667f, cell, 0.010f) * 0.667f, H::kWipeRideCellsAhead * cell, 1e-7);
    // None known: the old angle.
    RR_CHECK_NEAR(H::WipeLeadAngle(0.4f, 0.0f), H::kWipeLead, 1e-9);
    // The sweep gathers the line laid at the lane's lead last frame when it crawls, and keeps it when it turns back.
    {
        float rad = 0.0f;
        const float r = 0.4f, from = 1.0f, laneM = 0.015f, lineAt = from + H::WipeRideLead(r, cell, laneM);
        const H::float2 line = H::WipeBladePoint(kLabPivot, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), lineAt, r);
        RR_CHECK(H::WipeSweepHolds(line, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, from + 0.2f * cell / r, cell, laneM, rad));
        RR_CHECK(!H::WipeSweepHolds(line, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, from - 0.2f * cell / r, cell, laneM, rad));
    }
}

RR_TEST(SheetWipe_LineStaysUnderTheShedDepth) {
    // The line a blade lays ahead of itself fills its cells on the glass no deeper than the sheet's shed depth (kRideMm) over what they
    // hold, kWipeLineCells columns along the arc; a place past the glass's edge takes all that is left (the blade pushing it off), and
    // what the line cannot take stays with the blade. Random loads on the lab's blade (8.65 mm bins, rows of 4.5 mm cells) up to a bin's
    // whole stroke (a few mL), on cells holding random water already (a stroke's end the blade slows at, frame after frame), the line past
    // the glass's edge now and then: every nanolitre is laid, pushed off or kept, and no cell goes deeper than the ride's depth (or what it
    // held). (Before, up to 32 columns filled to that depth and the rest spread over them: a band 3-5 cm wide at a slow stroke's end.)
    const float nlPerMm = 17.55f * 1000.0f, capNl = kRideMm * nlPerMm;
    const H::uint rows = H::WipeRideRows((kOuter - kInner) / H::kWipeLoadBins, 0.0045f);
    RR_CHECK_EQ(rows, 2u);
    RR_CHECK_EQ(H::WipeRideRows(0.002f, 0.0045f), 1u); // a band narrower than a cell: one row
    std::mt19937 rng(77u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    int lost = 0, deep = 0, offRides = 0, kept = 0;
    double deepestMm = 0.0;
    for (int trial = 0; trial < 2000; ++trial) {
        const float scale = uni(rng) < 0.5f ? 3.0e5f : 3.0e6f; // up to 0.3 or 3 mL
        const H::uint load = static_cast<H::uint>(uni(rng) * uni(rng) * scale);
        // What the cells ahead hold already: up to 3 mm (some over the ride's depth: those take nothing); the line past the glass's edge
        // one time in ten.
        std::vector<float> holds(H::kWipeLineCells * rows);
        for (auto& h : holds) h = uni(rng) < 0.5f ? 0.0f : 3.0f * uni(rng) * uni(rng);
        const bool past = uni(rng) < 0.1f;
        auto on = [&](H::uint, H::uint j) { return !(past && j == rows - 1u); };
        H::uint left = 0u;
        const std::vector<H::uint> parts = LayLine(load, rows, nlPerMm, [&](H::uint k, H::uint j) { return holds[k * rows + j]; }, on, left);
        std::uint64_t laid = 0, off = 0;
        for (size_t c = 0; c < parts.size(); ++c) {
            if (!on(0u, static_cast<H::uint>(c) % rows)) {
                off += parts[c];
                continue;
            }
            laid += parts[c];
            const double mm = holds[c] + parts[c] / nlPerMm;
            if (parts[c] > 0u) deepestMm = std::max(deepestMm, mm);
            if (parts[c] > 0u && mm > std::max(static_cast<double>(kRideMm), static_cast<double>(holds[c])) + 1.0 / nlPerMm) ++deep;
        }
        if (laid + off + left != load || (past && left != 0u)) ++lost; // past the edge: nothing is kept
        offRides += off > 0u ? 1 : 0;
        kept += left > 0u ? 1 : 0;
    }
    std::printf("    2000 lines on wet cells: the deepest cell %.4f mm; %d pushed water off the glass, %d left some with the blade\n", deepestMm,
                offRides, kept);
    RR_CHECK_EQ(lost, 0);
    RR_CHECK_EQ(deep, 0);
    RR_CHECK(deepestMm <= kRideMm + 1e-4);
    RR_CHECK(offRides > 0 && kept > 0); // both ways were exercised
    // A cell at or over the ride's depth takes nothing; an empty one its depth's worth.
    RR_CHECK_EQ(H::WipeRideRoom(kRideMm, kRideMm, nlPerMm), 0u);
    RR_CHECK_EQ(H::WipeRideRoom(4.0f, kRideMm, nlPerMm), 0u);
    RR_CHECK_EQ(H::WipeRideRoom(0.0f, kRideMm, nlPerMm), static_cast<H::uint>(capNl));
    // What the line cannot take is thrown off in drops of the largest drop at most, evenly, up to kWipeThrowDrops of them; under the
    // smallest drop nothing.
    RR_CHECK_EQ(H::WipeThrowNl(500u, 1000u, kLargest), 0u);
    RR_CHECK_EQ(H::WipeThrowNl(30000u, 1000u, kLargest), 30000u);
    RR_CHECK_EQ(H::WipeThrowNl(200000u, 1000u, kLargest), 100000u);                // 2 drops of 100 uL
    RR_CHECK_EQ(H::WipeThrowNl(1000000u, 1000u, kLargest), 250000u > kLargest ? kLargest : 250000u); // 4 drops, each at most 120 uL
    for (H::uint load : {1000u, 7777u, 120000u, 120001u, 359999u, 480000u, 2000000u}) {
        const H::uint each = H::WipeThrowNl(load, 1000u, kLargest);
        RR_CHECK(each >= 1000u && each <= kLargest);
        RR_CHECK(static_cast<std::uint64_t>(each) * H::kWipeThrowDrops >= std::min<std::uint64_t>(load, std::uint64_t{H::kWipeThrowDrops} * kLargest) - H::kWipeThrowDrops);
    }
}

RR_TEST(SheetWipe_LineInCellsWithTheLabsBlades) {
    // The line per cell, not per place (the review's B), with the lab's geometry: the left blade's pivot 3 cm under the bottom edge, so
    // that near its park the arc runs almost straight off the glass. Every bin of the blade, its sweep ending from the park to 0.4 rad
    // either way, loads up to a few mL, cells ahead holding random water (some at and over the ride's depth). Every nanolitre goes into a
    // cell on the glass, out over an edge, or stays with the blade; a line reaching past the edge pushes all the bin's water off; no cell
    // goes over the ride's depth (or what it held), and no more than two places of a line fall in one cell. Into the edge's cell, what
    // went off would have piled up centimetres deep: printed.
    const float nlPerMm = (kLabGlassW / kLabW) * (kLabGlassH / kLabH) * 1e9f;
    std::mt19937 rng(131u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    std::vector<float> holds(static_cast<size_t>(kLabW) * kLabH, 0.0f);
    int lost = 0, deep = 0, crowded = 0, offRides = 0, mostPlaces = 0;
    double deepestMm = 0.0, pileMm = 0.0;
    std::uint64_t offTotal = 0, offBottom = 0;
    for (int trial = 0; trial < 3000; ++trial) {
        const H::uint bin = static_cast<H::uint>(uni(rng) * H::kWipeLoadBins) % H::kWipeLoadBins;
        const float way = uni(rng) < 0.5f ? -1.0f : 1.0f;
        const float end = kLabPark + (uni(rng) < 0.5f ? 0.08f : 0.4f) * uni(rng);
        const float within = uni(rng);
        const H::uint load = static_cast<H::uint>(uni(rng) * uni(rng) * (uni(rng) < 0.5f ? 3.0e5f : 4.0e6f));
        // Random water already in the cells of the blade's lower part (the band a stroke end leaves): up to 2 mm.
        std::fill(holds.begin(), holds.end(), 0.0f);
        for (int y = kLabH - 40; y < kLabH; ++y)
            for (int x = 0; x < kLabW / 2; ++x)
                if (uni(rng) < 0.3f) holds[static_cast<size_t>(y) * kLabW + x] = 2.0f * uni(rng) * uni(rng);
        std::vector<std::uint64_t> laid(holds.size(), 0u);
        std::vector<int> placesIn(holds.size(), 0);
        std::array<std::uint64_t, 4> off{};
        const H::uint left = LabLine(bin, load, end, way, within, holds, laid, off, &placesIn);
        std::uint64_t sum = off[0] + off[1] + off[2] + off[3];
        for (auto v : laid) sum += v;
        if (sum + left != load) ++lost; // what the line cannot take stays with the blade
        const std::uint64_t offNl = off[0] + off[1] + off[2] + off[3];
        offTotal += offNl;
        offBottom += off[3];
        offRides += offNl > 0u ? 1 : 0;
        if (offNl > 0u && left != 0u) ++lost; // a line past the edge pushes everything off
        for (size_t c = 0; c < holds.size(); ++c) {
            mostPlaces = std::max(mostPlaces, placesIn[c]);
            if (placesIn[c] > 2) ++crowded;
            if (laid[c] == 0u) continue;
            const double mm = holds[c] + static_cast<double>(laid[c]) / nlPerMm;
            deepestMm = std::max(deepestMm, mm);
            if (mm > std::max(static_cast<double>(kRideMm), static_cast<double>(holds[c])) + 1.0 / nlPerMm + 1e-6) ++deep;
        }
        // Into the edge's cell (the review's B), the water pushed off in one line would have made it this deep (mm).
        pileMm = std::max(pileMm, static_cast<double>(offNl) / nlPerMm);
    }
    std::printf("    3000 lines of the lab's blade: %d off the balance; %d pushed water off the glass (%.1f mL, %.1f mL over the bottom edge); "
                "deepest cell %.3f mm, at most %d places of a line in one cell; pushed off in one line %.1f mm of a cell\n",
                lost, offRides, offTotal * 1e-6, offBottom * 1e-6, deepestMm, mostPlaces, pileMm);
    RR_CHECK_EQ(lost, 0);
    RR_CHECK_EQ(deep, 0);
    RR_CHECK_EQ(crowded, 0);
    RR_CHECK(deepestMm <= kRideMm + 1e-3);
    RR_CHECK(offRides > 0);      // the edge was reached ...
    RR_CHECK(offBottom > 0u);    // ... the bottom one near the park
    RR_CHECK(pileMm > 10.0);     // and what went over it would have made an edge cell centimetres deep
    // A line near the park turning toward it lies wholly under the glass: all of it goes out over the bottom edge.
    {
        std::fill(holds.begin(), holds.end(), 0.0f);
        std::vector<std::uint64_t> laid(holds.size(), 0u);
        std::array<std::uint64_t, 4> off{};
        RR_CHECK_EQ(LabLine(40u, 500000u, kLabPark + 0.01f, -1.0f, 0.5f, holds, laid, off), 0u);
        std::uint64_t inCells = 0;
        for (auto v : laid) inCells += v;
        RR_CHECK_EQ(inCells, std::uint64_t{0});
        RR_CHECK_EQ(off[3], std::uint64_t{500000});
    }
}

// ---- the stroke's end (visual3's fifth lack): a thin line, the rest thrown off
// The lab's left blade on its slow upstroke (sim::DefaultTandemLayout on the 2.3 x 1.05 m glass; sim::WiperModel: park 0.03 rad, 100 deg,
// 2 s a cycle, a raised cosine) through a sheet 0.12 mm deep (a hit's mean), at 60 Hz from the park to past the top reversal: each frame
// the events pass's sweep (WipeSweepHolds: the line laid last frame is in the cells) gives the swept water to the bins, then each bin lays
// its line (LabLine) and, on the frame the blade turns back, throws what the line could not take (ThrowRest, the allowance of a frame).
// No spawn budget (heavy rain): no carried drops. After the reversal the band past the stroke's end - cells deeper than the sheet around
// them - must be the line: at most two cells wide along the arc at any radius, no deeper than the shed depth; the rest thrown or kept by
// the blade, the water exact. The sweep without its reach ahead (WipeLineReach) is run too: its last frames' lines stack into a band.
namespace {
struct StrokeEnd {
    int bandCells = 0, widest = 0;        // cells of the band past the stroke's end; its widest run along the arc (cells) at one radius
    double deepestMm = 0.0, bandMl = 0.0; // its deepest cell (mm) and its water (mL)
    double thrownMl = 0.0, keptMl = 0.0, offMl = 0.0;
    double overflowMl = 0.0;              // what the bow wave could not hold, sent off the blade's end during the stroke (as runners)
    double heldMaxMl = 0.0;               // the most the bins kept after a frame's emission (the blade's hidden load)
    int overCap = 0;                      // bins that kept more than the bow wave holds after a frame
    std::vector<std::pair<H::float2, float>> thrown; // the stroke end's thrown drops: glass point (m, the glass's centre line) and uL
    std::uint64_t throws = 0;
    double balanceNl = 0.0;               // water made or lost (nL)
};
StrokeEnd RunStrokeEnd(bool reachAhead, bool capped = true) {
    const float cellX = kLabGlassW / kLabW, cellY = kLabGlassH / kLabH, cellM = std::max(cellX, cellY);
    const float nlPerMm = cellX * cellY * 1e9f;
    const float park = kLabPark, sweepAngle = 100.0f * 3.14159265f / 180.0f;
    auto angleAt = [&](int frame) { return park + sweepAngle * 0.5f * (1.0f - std::cos(6.2831853f * static_cast<float>(frame) / 120.0f)); };
    // The cells the blade can reach: x < 0.1 m, y < 0.7 m (its tip at 0.667 m from (-0.598, -0.03)).
    const int x1 = static_cast<int>((0.1f / kLabGlassW + 0.5f) * kLabW), y0 = static_cast<int>((1.0f - 0.7f / kLabGlassH) * kLabH);
    std::vector<float> h(static_cast<size_t>(kLabW) * kLabH, 0.12f); // mm
    std::vector<std::uint64_t> source(h.size(), 0u);                  // the line laid this frame (nL), laid by the next events pass
    std::vector<H::uint> bins(H::kWipeLoadBins, 0u);
    std::mt19937 rng(5u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    double before = 0.0;
    for (float v : h) before += v * nlPerMm;
    std::array<std::uint64_t, 4> off{};
    StrokeEnd r;
    float lastWay = 0.0f;
    const float keepMm = H::kSheetTrailDepth * 1000.0f;
    const int frames = 64; // the top reversal is at frame 60
    for (int f = 1; f <= frames; ++f) {
        const float from = angleAt(f - 1), to = angleAt(f), way = to > from ? 1.0f : -1.0f;
        // The events pass: the line of last frame into its cells, then the sweep (without its reach ahead: the old rule's interval).
        for (size_t c = 0; c < h.size(); ++c) {
            h[c] += static_cast<float>(source[c]) / nlPerMm;
            source[c] = 0u;
        }
        for (int y = y0; y < kLabH; ++y)
            for (int x = 0; x <= x1; ++x) {
                const size_t c = static_cast<size_t>(y) * kLabW + static_cast<size_t>(x);
                if (!(h[c] > keepMm)) continue;
                const H::float2 g((static_cast<float>(x) + 0.5f) * cellX - 0.5f * kLabGlassW, (static_cast<float>(kLabH - y) - 0.5f) * cellY);
                float rad = 0.0f;
                bool swept = H::WipeSweepHolds(g, kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, to, cellM, 0.0f, rad);
                if (!reachAhead && swept) { // the old interval: from kWipeBackCells back to where the blade is
                    const H::float2 rel = g - kLabPivot;
                    float into = std::atan2(rel.y, rel.x) - (from - way * H::kWipeBackCells * cellM / rad);
                    into -= 6.2831853f * std::floor((into + 3.14159265f) / 6.2831853f);
                    const float span = (to - from) + way * H::kWipeBackCells * cellM / rad;
                    swept = into * span >= 0.0f && std::fabs(into) <= std::fabs(span);
                }
                if (!swept) continue;
                const H::uint nl = H::WipeTakeNl((h[c] - keepMm) * nlPerMm, uni(rng));
                h[c] -= static_cast<float>(nl) / nlPerMm;
                bins[H::WipeLoadBin(rad, kInner, kOuter)] += nl;
            }
        // The emission: each bin's line, what its bow wave cannot hold off the blade's end (2b), and where the blade turns back the throw.
        const bool strokeEnd = lastWay != 0.0f && way != lastWay;
        H::uint allowance = H::kWipeThrowAllowance;
        const H::uint bowCap = H::WipeBowCapNl((kOuter - kInner) / H::kWipeLoadBins);
        std::uint64_t heldNow = 0;
        for (H::uint b = 0; b < H::kWipeLoadBins; ++b) {
            if (bins[b] == 0u) continue;
            // (a cell holds the sheet after the events pass and what the other bins' lines laid this frame: the kernel's g_sourceOut)
            const H::uint loadBefore = bins[b];
            bins[b] = LabLine(b, bins[b], to, way, uni(rng), h, source, off);
            const H::uint cap = H::WipeHeldCapNl(bowCap, loadBefore - bins[b]);
            if (capped && bins[b] > cap) {
                r.overflowMl += (bins[b] - cap) * 1e-6;
                bins[b] = cap;
            }
            if (strokeEnd) {
                const H::uint each = H::WipeThrowNl(bins[b], H::kWipeEmitMinNl, kLargest);
                H::uint n = 0u;
                r.thrownMl += ThrowRest(bins[b], H::kWipeEmitMinNl, kLargest, allowance, n) * 1e-6;
                r.throws += n;
                for (H::uint q = 0; q < n; ++q) { // where CSSheetWipeEmit puts them: on the line the blade left, jittered across the bin and along
                    const float rad = H::WipeBinRadius(b, kInner, kOuter, uni(rng));
                    const float along = (uni(rng) - 0.5f) * cellM / rad;
                    r.thrown.push_back({H::WipeBladePoint(kLabPivot, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from + lastWay * (H::WipeRideLead(rad, cellM, 0.0f) + along), rad),
                                        static_cast<float>(each) * 1e-3f});
                }
            }
            if (bins[b] > bowCap) ++r.overCap;
            heldNow += bins[b];
        }
        r.heldMaxMl = std::max(r.heldMaxMl, heldNow * 1e-6);
        lastWay = way;
    }
    for (size_t c = 0; c < h.size(); ++c) h[c] += static_cast<float>(source[c]) / nlPerMm; // the last line laid
    // The band past the stroke's end: cells past the reversal's angle (by half a cell at their radius) deeper than the sheet left there.
    const float top = angleAt(60);
    double after = 0.0;
    std::map<int, std::pair<int, int>> spanAt; // radius in cells -> nearest and farthest band cell past the stroke's end (cells along the arc)
    for (int y = 0; y < kLabH; ++y)
        for (int x = 0; x < kLabW; ++x) {
            const size_t c = static_cast<size_t>(y) * kLabW + static_cast<size_t>(x);
            after += h[c] * nlPerMm;
            const H::float2 g((static_cast<float>(x) + 0.5f) * cellX - 0.5f * kLabGlassW, (static_cast<float>(kLabH - y) - 0.5f) * cellY);
            const H::float2 rel = g - kLabPivot;
            const float rad = H::length(rel), past = (std::atan2(rel.y, rel.x) - top) * rad / cellM; // cells along the arc past the end
            if (rad < kInner || rad > kOuter || past < 0.5f || !(h[c] > 0.12f + 0.05f)) continue;
            ++r.bandCells;
            r.bandMl += (h[c] - 0.12f) * nlPerMm * 1e-6;
            r.deepestMm = std::max(r.deepestMm, static_cast<double>(h[c]));
            const int k = static_cast<int>(rad / cellM), p = static_cast<int>(std::floor(past));
            auto it = spanAt.find(k);
            if (it == spanAt.end()) spanAt[k] = {p, p};
            else it->second = {std::min(it->second.first, p), std::max(it->second.second, p)};
        }
    for (const auto& [k, s] : spanAt) r.widest = std::max(r.widest, s.second - s.first + 1);
    std::uint64_t kept = 0;
    for (auto v : bins) kept += v;
    r.keptMl = kept * 1e-6;
    r.offMl = (off[0] + off[1] + off[2] + off[3]) * 1e-6;
    r.balanceNl = after + static_cast<double>(kept) + r.thrownMl * 1e6 + r.offMl * 1e6 + r.overflowMl * 1e6 - before;
    return r;
}
} // namespace

RR_TEST(SheetWipe_StrokeEndLeavesALine) {
    const StrokeEnd now = RunStrokeEnd(true), old = RunStrokeEnd(false), uncapped = RunStrokeEnd(true, false);
    for (const auto* r : {&now, &old, &uncapped})
        std::printf("    %s: band past the stroke's end %d cells (%.2f mL), widest %d cells along the arc, deepest %.3f mm; thrown %.2f mL in %llu "
                    "drops, kept by the blade %.2f mL (at most %.2f mL after a frame), sent off its end during the stroke %.2f mL, pushed off %.2f "
                    "mL; water %+.1f nL\n",
                    r == &now ? "the sweep reaching its last line" : (r == &old ? "the sweep up to the blade only" : "no bow-wave cap (fix3a)"),
                    r->bandCells, r->bandMl, r->widest, r->deepestMm, r->thrownMl, static_cast<unsigned long long>(r->throws), r->keptMl, r->heldMaxMl,
                    r->overflowMl, r->offMl, r->balanceNl);
    RR_CHECK(now.bandCells > 0);              // a line is left ...
    RR_CHECK(now.widest <= 2);                // ... a cell or two wide along the arc ...
    RR_CHECK(now.deepestMm <= kRideMm + 1e-3); // ... no deeper than the shed depth
    RR_CHECK(now.throws > 0u && now.thrownMl > 0.5 * now.keptMl); // the rest mostly thrown off
    RR_CHECK(old.widest > now.widest);         // without the reach ahead the last frames' lines stack into a band
    // The bow wave holds what it can (11 mL a metre of rubber): the blade never keeps more, the rest left during the stroke, and the throw
    // at the stroke's end is what the bins kept besides the line - a fraction of fix3a's.
    const double bladeCapMl = H::WipeBowCapNl((kOuter - kInner) / H::kWipeLoadBins) * 1e-6 * H::kWipeLoadBins;
    RR_CHECK_EQ(now.overCap, 0);
    RR_CHECK(now.heldMaxMl <= bladeCapMl + 1e-9);
    RR_CHECK(now.overflowMl > 0.5 * uncapped.thrownMl);
    RR_CHECK(now.thrownMl < 0.25 * uncapped.thrownMl);
    // The water kept to the float depths' rounding (0.12 mm on 131,072 cells: 2.9e8 nL).
    const double sheetNl = 0.12 * static_cast<double>(kLabW) * kLabH * (kLabGlassW / kLabW) * (kLabGlassH / kLabH) * 1e9;
    RR_CHECK(std::fabs(now.balanceNl) < 1e-6 * sheetNl);
    RR_CHECK(std::fabs(old.balanceNl) < 1e-6 * sheetNl);
    RR_CHECK(std::fabs(uncapped.balanceNl) < 1e-6 * sheetNl);
}

// The held load (the review's R4S-3): a bin keeps no more than its bow wave holds less the line it laid (WipeHeldCapNl), whatever it is
// swept, and what it cannot hold leaves - nothing is lost: over random frames of a blade (sweeps of 0 to 0.3 mm over up to 900 cells, the
// carried drops' spill now and then, lines on empty glass or on cells already deep), every frame's wiped + spill = emitted + rode on +
// held + overflow, and no bin ever holds more than the bow wave's capacity. The way the overflow runs along the rubber (WipeOverflowOut):
// down to the inner end on a slow blade standing up the glass, out to the tip where a fast blade's turn flings it, either way by the drive.
RR_TEST(SheetWipe_HeldLoadStaysInTheBowWave) {
    const float nlPerMm = 17.55f * 1000.0f;
    const H::uint rows = H::WipeRideRows((kOuter - kInner) / H::kWipeLoadBins, 0.0045f);
    const H::uint bowCap = H::WipeBowCapNl((kOuter - kInner) / H::kWipeLoadBins);
    // 11 uL a millimetre over the lab's 8.65 mm bins: 95 uL; the line over its two rows at the shed depth takes 42 uL of it.
    RR_CHECK_NEAR(bowCap, 11.0 * (kOuter - kInner) / H::kWipeLoadBins * 1e6, 1.0);
    RR_CHECK(H::WipeHeldCapNl(bowCap, 0u) == bowCap && H::WipeHeldCapNl(bowCap, 2u * bowCap) == 0u);
    std::mt19937 rng(4711u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    std::vector<H::uint> bins(H::kWipeLoadBins, 0u);
    std::uint64_t wiped = 0, spill = 0, emitted = 0, rode = 0, overflow = 0;
    int overCap = 0, unbalanced = 0;
    H::uint mostHeld = 0;
    for (int frame = 0; frame < 4000; ++frame) {
        for (H::uint b = 0; b < H::kWipeLoadBins; ++b) {
            // up to 10 cells of 0.3 mm: a slow blade sweeps some 2-3 cells of a bin's band a frame at 60 Hz, four times that at 15 Hz
            const H::uint swept = uni(rng) < 0.3f ? 0u : static_cast<H::uint>(uni(rng) * uni(rng) * 0.3f * nlPerMm * 10.0f);
            const H::uint s = uni(rng) < 0.05f ? static_cast<H::uint>(uni(rng) * 20000.0f) : 0u;
            bins[b] += swept + s;
            wiped += swept;
            spill += s;
            const H::uint e = H::WipeEmitNl(bins[b], H::kWipeEmitMinNl, kCarriedWhole, uni(rng) < 0.2f);
            bins[b] -= e;
            emitted += e;
            const float deep = uni(rng) < 0.3f ? 1.5f * uni(rng) : 0.0f; // the line's cells: empty or holding water already
            H::uint left = 0u;
            LayLine(bins[b], rows, nlPerMm, [&](H::uint, H::uint) { return deep; }, [](H::uint, H::uint) { return true; }, left);
            const H::uint took = bins[b] - left;
            rode += took;
            const H::uint cap = H::WipeHeldCapNl(bowCap, took);
            const H::uint over = left > cap ? left - cap : 0u;
            overflow += over;
            bins[b] = left - over;
            if (bins[b] > bowCap) ++overCap;
            mostHeld = std::max(mostHeld, bins[b]);
        }
        std::uint64_t held = 0;
        for (auto v : bins) held += v;
        // The line is swept up again next frame (rode on, then wiped again): booked as the kernel books it, a flow each frame.
        if (wiped + spill != emitted + rode + held + overflow) ++unbalanced;
    }
    std::printf("    4000 frames of a blade: wiped %.1f mL (+ %.1f mL spill), emitted %.1f mL, rode on %.1f mL, sent off its ends %.1f mL; the most a bin "
                "held %.1f uL (its bow wave holds %.1f uL)\n",
                wiped * 1e-6, spill * 1e-6, emitted * 1e-6, rode * 1e-6, overflow * 1e-6, mostHeld * 1e-3, bowCap * 1e-3);
    RR_CHECK_EQ(overCap, 0);
    RR_CHECK_EQ(unbalanced, 0);
    RR_CHECK(overflow > 0u);
    // Where the overflow runs: g along the glass (-y), the lab's blade standing up the glass (pi/2), at its middle (0.39 m).
    const H::float2 g(0.0f, -9.22f);
    RR_CHECK(!H::WipeOverflowOut(g, 1.5708f, 2.7f, 0.39f));  // the slow blade's fastest (2.7 rad/s): 2.8 m/s^2 out, 9.2 in: inward
    RR_CHECK(H::WipeOverflowOut(g, 1.5708f, 5.5f, 0.63f));   // the fast blade's (5.5 rad/s) at its tip: 19 m/s^2 out: flung off the tip
    RR_CHECK(H::WipeOverflowOut(g, 0.03f, 1.5f, 0.39f));     // lying along the bottom edge (0.28 m/s^2 along it): its turn wins (0.88)
    RR_CHECK(!H::WipeOverflowOut(g, 1.0f, 0.0f, 0.39f));     // standing: down along the rubber
    // Runners leave past the blade's ends, out of its reach (the drops' blade contact takes inner .. outer).
    const float cellM = 0.0045f;
    RR_CHECK(H::WipeRunnerRadius(false, kInner, kOuter, 0.0f, cellM) <= kInner - 1.4f * cellM);
    RR_CHECK(H::WipeRunnerRadius(true, kInner, kOuter, 0.0f, cellM) >= kOuter + 1.4f * cellM);
    RR_CHECK(H::WipeRunnerRadius(false, 0.004f, kOuter, 0.003f, cellM) > 0.003f); // (held over the blade's offset)
    // The overflow split into runners: evenly, the largest drop at most, kWipeRunnerDrops of them at most; nothing under the smallest.
    RR_CHECK_EQ(H::WipeRunnerNl(3u, 4u, kLargest), 0u);
    RR_CHECK_EQ(H::WipeRunnerNl(50000u, 4u, kLargest), 50000u);
    RR_CHECK_EQ(H::WipeRunnerNl(300000u, 4u, kLargest), 100000u);
    RR_CHECK_EQ(H::WipeRunnerNl(10000000u, 4u, kLargest), kLargest);
}

// One stroke end's water does not rejoin the sheet in one frame (the review's RV4-4): the slow blade's stroke end of RunStrokeEnd throws
// what its bins kept (each drop a blade's, kSheetBladeTheta, with its own seed), and the drops join the unwiped sheet (0.15 mm, the lab's
// windshield) from their own ages (SheetJoinAge: 0.3-0.8 s) as they come of age, a 60 Hz frame at a time, through JoinDrops (the frame's
// joins reserve their cells): spread over many frames, no frame takes more than a share of it, and no cell goes past the shed depth. At one
// shared age (fix3c's rule) they all joined in one frame.
RR_TEST(SheetWipe_StrokeEndRejoinsOverTime) {
    using rr::sim::SheetRefConfig;
    using rr::sim::SheetRefDrop;
    using rr::sim::SheetReference;
    const StrokeEnd end = RunStrokeEnd(true);
    RR_CHECK(!end.thrown.empty());
    const float theta = 49.5f * 3.14159265f / 180.0f;
    // The join ages: within [kSheetAbsorbAge, + kSheetBladeJoinSpread], evenly; the events pass's own drops keep kSheetAbsorbAge.
    {
        float lo = 1e9f, hi = 0.0f;
        int quarter[4] = {0, 0, 0, 0};
        for (std::uint32_t s = 0; s < 40000u; ++s) {
            const float a = H::SheetJoinAge(true, H::rr_hash(s));
            lo = std::min(lo, a);
            hi = std::max(hi, a);
            ++quarter[std::clamp(static_cast<int>((a - H::kSheetAbsorbAge) / H::kSheetBladeJoinSpread * 4.0f), 0, 3)];
        }
        RR_CHECK(lo >= H::kSheetAbsorbAge && hi <= H::kSheetAbsorbAge + H::kSheetBladeJoinSpread);
        for (int q = 0; q < 4; ++q) RR_CHECK(std::abs(quarter[q] - 10000) < 400);
        RR_CHECK_EQ(H::SheetJoinAge(false, 12345u), H::kSheetAbsorbAge);
        RR_CHECK(H::SheetBladeDrop(H::kSheetBladeTheta) && H::SheetMadeDrop(H::kSheetBladeTheta));
        RR_CHECK(!H::SheetBladeDrop(H::kSheetMadeTheta) && !H::SheetBladeDrop(0.0f) && !H::SheetBladeDrop(theta));
    }
    auto run = [&](bool ownAges, int& frames, double& mostShare, double& deepestMm, double& joinedMl) {
        SheetRefConfig c;
        c.nx = kLabW;
        c.ny = kLabH;
        c.dx = kLabGlassW / kLabW;
        c.dy = kLabGlassH / kLabH;
        c.pinMap = false;
        SheetReference s(c);
        for (auto& h : s.Depth()) h = 0.15e-3f;
        s.ResetLedger();
        std::vector<SheetRefDrop> drops;
        double total = 0.0;
        for (size_t k = 0; k < end.thrown.size(); ++k) {
            SheetRefDrop d;
            d.x = end.thrown[k].first.x + 0.5f * kLabGlassW;
            d.y = end.thrown[k].first.y;
            d.volumeUl = end.thrown[k].second;
            d.theta = theta;
            d.madeBySheet = true;
            d.blade = ownAges;
            d.seed = H::rr_hash(static_cast<std::uint32_t>(k) * 2654435761u);
            d.age = 0.0f;
            if (LabOnGlass(end.thrown[k].first)) {
                drops.push_back(d);
                total += d.volumeUl;
            }
        }
        frames = 0;
        mostShare = 0.0;
        deepestMm = 0.0;
        double joined = 0.0;
        for (int f = 0; f < 90 && !drops.empty(); ++f) {
            for (auto& d : drops) d.age += 1.0f / 60.0f;
            std::vector<std::uint32_t> each;
            const std::uint32_t nl = s.JoinDrops(drops, true, 1e9f, &each);
            if (nl > 0u) ++frames;
            mostShare = std::max(mostShare, nl * 1e-3 / total);
            joined += nl * 1e-3;
            deepestMm = std::max(deepestMm, static_cast<double>(s.MaxDepth()) * 1e3);
            std::vector<SheetRefDrop> still;
            for (size_t k = 0; k < drops.size(); ++k) {
                const float left = drops[k].volumeUl - each[k] * 1e-3f;
                if (left > 1e-3f) {
                    drops[k].volumeUl = left;
                    still.push_back(drops[k]);
                }
            }
            drops.swap(still);
        }
        joinedMl = joined * 1e-3;
        return std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + s.Ledger().absorbed);
    };
    int framesOwn = 0, framesOne = 0;
    double mostOwn = 0.0, mostOne = 0.0, deepOwn = 0.0, deepOne = 0.0, mlOwn = 0.0, mlOne = 0.0;
    const bool keptOwn = run(true, framesOwn, mostOwn, deepOwn, mlOwn), keptOne = run(false, framesOne, mostOne, deepOne, mlOne);
    std::printf("    the stroke end's throw: %zu drops, %.2f mL; joining from their own ages: over %d frames, at most %.1f %% of it in one, deepest cell "
                "%.3f mm (%.2f mL joined); at one age: over %d frames, at most %.1f %% in one, deepest %.3f mm\n",
                end.thrown.size(), end.thrownMl, framesOwn, 100.0 * mostOwn, deepOwn, mlOwn, framesOne, 100.0 * mostOne, deepOne);
    RR_CHECK(keptOwn && keptOne);
    RR_CHECK(framesOwn >= 15);
    RR_CHECK(mostOwn <= 0.2);
    RR_CHECK(mostOne > mostOwn); // (at one age all come of age in one frame; the reservation alone spreads what overlaps)
    RR_CHECK(deepOwn < H::kSheetShedDepth * 1000.0f);
    RR_CHECK(mlOwn > 0.95 * end.thrownMl * (1.0 - 1e-6) - 0.01);
}

RR_TEST(SheetWipe_EdgePastNamesTheNearestEdge) {
    const H::float2 size(2.3f, 1.05f);
    RR_CHECK_EQ(H::WipeEdgePast(H::float2(-1.2f, 0.5f), size), 0u);  // left
    RR_CHECK_EQ(H::WipeEdgePast(H::float2(1.17f, 0.5f), size), 1u);  // right
    RR_CHECK_EQ(H::WipeEdgePast(H::float2(0.0f, 1.06f), size), 2u);  // top
    RR_CHECK_EQ(H::WipeEdgePast(H::float2(0.3f, -0.01f), size), 3u); // bottom
    // Past a corner: the edge it lies furthest past.
    RR_CHECK_EQ(H::WipeEdgePast(H::float2(-1.16f, -0.05f), size), 3u);
    RR_CHECK_EQ(H::WipeEdgePast(H::float2(-1.25f, -0.05f), size), 0u);
    // Its order is the ledger's edge words'.
    RR_CHECK_EQ(H::kLedgerOutLeft + 1u, H::kLedgerOutRight);
    RR_CHECK_EQ(H::kLedgerOutLeft + 2u, H::kLedgerOutTop);
    RR_CHECK_EQ(H::kLedgerOutLeft + 3u, H::kLedgerOutBottom);
}

RR_TEST(SheetWipe_SweepNearNeverMissesASweptCell) {
    // The events pass skips the blades for a tile whose loaded cells WipeSweepNear says no sweep reaches: it must never say so where a
    // cell's centre in the box is swept (WipeSweepHolds). Brute force over every cell centre of random boxes (an events tile's reach of
    // 16 cells up to 64), for random arms (pivots under, beside and on the glass; offsets either side), sweeps of a few thousandths of a
    // radian to a whole stroke either way, some past +-pi, the reach back included. Nor may it say yes everywhere.
    std::mt19937 rng(91u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    const float cellX = kLabGlassW / kLabW, cellY = kLabGlassH / kLabH, cellM = std::max(cellX, cellY);
    int boxes = 0, swept = 0, missed = 0, skipped = 0;
    for (int trial = 0; trial < 6000; ++trial) {
        const H::float2 pivot(-1.2f + 2.4f * uni(rng), -0.1f + 0.6f * uni(rng));
        const float inner = 0.01f + 0.15f * uni(rng), outer = inner + 0.2f + 0.6f * uni(rng);
        const float offset = (uni(rng) - 0.5f) * 0.06f;
        const float from = -3.6f + 7.2f * uni(rng);
        const float span = (uni(rng) < 0.5f ? 0.002f + 0.05f * uni(rng) : 0.1f + 1.8f * uni(rng)) * (uni(rng) < 0.5f ? -1.0f : 1.0f);
        const float to = from + span;
        const float w = cellX * (16.0f + 48.0f * uni(rng)), h = cellY * (16.0f + 48.0f * uni(rng));
        const H::float2 lo(pivot.x - 1.0f + 2.0f * uni(rng), pivot.y - 1.0f + 2.0f * uni(rng));
        const H::float2 hi(lo.x + w, lo.y + h);
        const float laneM = trial % 3 == 0 ? 0.0f : (trial % 3 == 1 ? 0.010f : 0.015f); // (none known, ATS's lane, ETS2's)
        const bool near = H::WipeSweepNear(lo, hi, pivot, inner, outer, offset, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, to, cellM, laneM);
        bool any = false;
        for (float y = lo.y + 0.5f * cellY; y < hi.y && !any; y += cellY)
            for (float x = lo.x + 0.5f * cellX; x < hi.x && !any; x += cellX) {
                float rad = 0.0f;
                any = H::WipeSweepHolds(H::float2(x, y), pivot, inner, outer, offset, H::float4(0.0f, 0.0f, 0.0f, 0.0f), from, to, cellM, laneM, rad);
            }
        ++boxes;
        swept += any ? 1 : 0;
        missed += any && !near ? 1 : 0;
        skipped += near ? 0 : 1;
    }
    std::printf("    %d boxes: %d hold a swept cell centre, %d of those missed; %d skipped\n", boxes, swept, missed, skipped);
    RR_CHECK_EQ(missed, 0);
    RR_CHECK(swept > boxes / 20);
    RR_CHECK(skipped > boxes / 4);
    // A blade standing still sweeps nothing, near nothing.
    float rad = 0.0f;
    RR_CHECK(!H::WipeSweepNear(H::float2(-1.0f, 0.0f), H::float2(1.0f, 1.0f), kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), 0.5f, 0.5f, cellM, 0.0f));
    RR_CHECK(!H::WipeSweepHolds(H::float2(-0.3f, 0.2f), kLabPivot, kInner, kOuter, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), 0.5f, 0.5f, cellM, 0.0f, rad));
}

RR_TEST(SheetWipe_SpawnTagNamesTheArm) {
    // A bow-wave drop's spawn record carries its arm in sheet.x < 0 (CSSpawn makes it carried by that arm); impact sheets stay > 0.
    for (H::uint arm = 0; arm < 4u; ++arm) {
        const float x = H::SpawnCarriedBy(arm);
        RR_CHECK(x < 0.0f);
        RR_CHECK_EQ(H::SpawnCarrier(x), arm);
    }
    RR_CHECK(H::kWipeLoadWords == 4u * H::kWipeLoadBins + 4u);
    RR_CHECK(H::kWipeDirWord + 3u < H::kWipeLoadWords);
}

// The water one stroke end throws does not pile up (the fix3c step). The fast blades' first stroke end after spray_truck_80's pass threw
// 33 mL in 432 drops (rain_lab, High 15 Hz): laid on the line within half a cell of it, they touch at birth and merge the next frame into
// some 35 of up to 3 mL, which run down the line and join the unwiped sheet below. Here the lab's left blade's half of it - 16.5 mL in its
// bins, each bin's share as its radius (the area it swept), what the line on the wiped side takes laid there - is thrown as
// CSSheetWipeEmit throws it (WipeThrowNl, up to four drops a bin, the frame's allowance) past the top reversal, the drops that touch merged
// as the drops' simulation merges them, and all of them join the unwiped sheet (0.15 mm) in one frame (the CPU reference's JoinDrops: each
// footprint from the sheet as the frame found it): its deepest cell stays under the shed depth. Over their own footprints, a puddle's
// height from 0.6 mL on (the fix3a step's join), the same drops left cells over 2 mm.
RR_TEST(SheetWipe_ThrowDoesNotPileUp) {
    using rr::sim::SheetRefConfig;
    using rr::sim::SheetRefDrop;
    using rr::sim::SheetReference;
    const float theta = 49.5f * 3.14159265f / 180.0f;
    const float cellM = std::max(kLabGlassW / kLabW, kLabGlassH / kLabH);
    const float top = kLabPark + 100.0f * 3.14159265f / 180.0f; // where the stroke turned back
    const float lastWay = 1.0f;                                 // the way it swept up to it
    const H::uint minNl = std::max(H::kWipeEmitMinNl, kSmallest);
    double radii = 0.0;
    for (H::uint b = 0; b < H::kWipeLoadBins; ++b) radii += H::WipeBinRadius(b, kInner, kOuter, 0.5f);
    std::mt19937 rng(1433u);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    struct Thrown {
        H::float2 at{0.0f, 0.0f};
        float ul = 0.0f;
    };
    std::vector<Thrown> row;
    double thrownMl = 0.0;
    H::uint allowance = H::kWipeThrowAllowance, drops = 0u;
    std::vector<float> wiped(static_cast<size_t>(kLabW) * kLabH, 0.0f); // the line is laid on the wiped side, from where the blade turns back
    std::vector<std::uint64_t> laid(wiped.size(), 0u);
    std::array<std::uint64_t, 4> off{};
    for (H::uint b = 0; b < H::kWipeLoadBins; ++b) {
        const H::uint share = static_cast<H::uint>(16.5e6 * H::WipeBinRadius(b, kInner, kOuter, 0.5f) / radii); // nL
        H::uint load = LabLine(b, share, top, -lastWay, u01(rng), wiped, laid, off);
        const H::uint each = H::WipeThrowNl(load, minNl, kLargest);
        for (H::uint q = 0; q < H::kWipeThrowDrops && each > 0u && load >= each && allowance > 0u; ++q) {
            --allowance;
            ++drops;
            load -= each;
            thrownMl += each * 1e-6;
            const float rad = H::WipeBinRadius(b, kInner, kOuter, u01(rng));
            const float along = (u01(rng) - 0.5f) * cellM / rad;
            row.push_back({H::WipeBladePoint(kLabPivot, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), top + lastWay * (H::WipeRideLead(rad, cellM, 0.0f) + along), rad), each * 1e-3f});
        }
    }
    // The drops that touch (their contact discs overlap) merged, each group into one drop at its centre of mass.
    std::vector<int> group(row.size());
    for (size_t k = 0; k < row.size(); ++k) group[k] = static_cast<int>(k);
    std::function<int(int)> root = [&](int k) { return group[k] == k ? k : group[k] = root(group[k]); };
    int touching = 0;
    for (size_t a = 0; a < row.size(); ++a)
        for (size_t b = a + 1; b < row.size(); ++b)
            if (H::length(row[a].at - row[b].at) * 1000.0f < H::ContactRadiusMm(row[a].ul, theta) + H::ContactRadiusMm(row[b].ul, theta)) {
                group[root(static_cast<int>(a))] = root(static_cast<int>(b));
                ++touching;
            }
    std::map<int, Thrown> groups;
    for (size_t k = 0; k < row.size(); ++k) {
        Thrown& m = groups[root(static_cast<int>(k))];
        m.at = (m.at * m.ul + row[k].at * row[k].ul) / (m.ul + row[k].ul);
        m.ul += row[k].ul;
    }
    std::vector<SheetRefDrop> merged;
    float largest = 0.0f;
    for (const auto& [k, m] : groups) {
        if (!LabOnGlass(m.at)) continue;
        SheetRefDrop d;
        d.x = m.at.x + 0.5f * kLabGlassW;
        d.y = m.at.y;
        d.volumeUl = m.ul;
        d.theta = theta;
        d.madeBySheet = true; // a stroke end's throw (kSheetMadeTheta)
        d.age = H::kSheetAbsorbAge; // as old as they join at
        merged.push_back(d);
        largest = std::max(largest, m.ul);
    }
    // Joining the unwiped sheet in one frame: now, and over the drops' own footprints (the fix3a step's join, AbsorbDrop).
    auto sheet = [&] {
        SheetRefConfig c;
        c.nx = kLabW;
        c.ny = kLabH;
        c.dx = kLabGlassW / kLabW;
        c.dy = kLabGlassH / kLabH;
        c.pinMap = false;
        SheetReference s(c);
        for (auto& h : s.Depth()) h = 0.15e-3f;
        s.ResetLedger();
        return s;
    };
    SheetReference now = sheet(), own = sheet();
    const std::uint32_t nl = now.JoinDrops(merged);
    for (const SheetRefDrop& d : merged) own.AbsorbDrop(d.x, d.y, d.volumeUl, d.theta);
    auto over = [&](const SheetReference& s, float mm) {
        int n = 0;
        for (float h : s.Depth()) n += h * 1000.0f > mm ? 1 : 0;
        return n;
    };
    std::printf("    stroke end throws %.2f mL in %u drops (the line laid %.2f mL); %d touching pairs at birth merge them into %zu drops of up to %.0f uL; "
                "joined in one frame onto 0.15 mm: deepest %.3f mm, cells over 1.2 mm %d (over their own footprints: %.3f mm, %d over 1.2 mm, %d over 2 mm)\n",
                thrownMl, drops, [&] { std::uint64_t t = 0; for (auto v : laid) t += v; return t * 1e-6; }(), touching, merged.size(), largest,
                now.MaxDepth() * 1000.0f, over(now, 1.2f), own.MaxDepth() * 1000.0f, over(own, 1.2f), over(own, 2.0f));
    RR_CHECK(thrownMl > 10.0);
    RR_CHECK(nl > 0u);
    RR_CHECK(std::fabs(now.Balance()) <= 1e-6 * (now.Initial() + now.Ledger().absorbed));
    RR_CHECK(now.MaxDepth() * 1000.0f < H::kSheetShedDepth * 1000.0f);
    RR_CHECK(over(own, 2.0f) > 0); // what it was
}
