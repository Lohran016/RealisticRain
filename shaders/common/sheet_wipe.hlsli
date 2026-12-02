#ifndef RR_SHEET_WIPE_HLSLI
#define RR_SHEET_WIPE_HLSLI
// The wiper blades' bow wave on the water sheet (the sheet plan's section 7; the code review's L6): a blade does not delete the sheet
// water it sweeps, it pushes it ahead of itself. CSSheetEvents (shaders/sheet.hlsl) takes what a blade sweeps this frame from each
// cell (WipeSweepHolds), down to the trail film (the rubber's own residual film is the film field's, shaders/fields.hlsl), and books
// it in whole nanolitres into the blade's load: kWipeLoadBins bins along each arm's blade from its inner radius to its tip (the bins
// of the drops' own bow wave, common/streaks.hlsli). CSSheetWipeEmit then makes each bin that holds kWipeEmitMinNl or more into one drop on
// the blade's leading edge, born carried by that blade: the drops' blade contact (shaders/sim.hlsl) pushes it on as the bow wave and
// leaves it at the stroke's end. A drop takes no more than the blade carries whole (2 kBankBead: a larger carried bead spreads, and
// the bow wave's load cap spills what a drop's share of the rubber cannot hold); of what the frame's spawn budget refuses, and what
// makes no drop, a line rides on ahead of the blade in the sheet: it goes into the sheet's source just past the blade's leading edge,
// the next frame's events pass lays it there and the blade sweeps it up again as it comes - so the line goes along with the blade and
// is left past the stroke's end, where the blade turns back. The rest stays with the blade up to what its bow wave holds (kWipeBowUlPerMm),
// and where it turns back the bin throws it off as drops (kWipeLineCells, kWipeThrowDrops below); what the bow wave cannot hold runs along
// the rubber and off the blade's end as runners every frame. While the sheet runs, the load also takes back what the carried drops'
// load cap spills (shaders/sim.hlsl, kWipeSpillOffset), so nothing the blades meet vanishes at them. (Measured first, rain_lab
// spray_truck_80_wipers at High 60 Hz: with every bin made into a drop of all it held and the rest waiting in the bins, the spawn
// budget of heavy rain held up to 28 mL in the bins, and the drops' load cap spilled about 107 mL - more than the 89 mL emitted:
// the drops a blade meets join its bow wave; with the ride alone it still spilled about 76 mL.)
// Shared by the shaders and the unit tests (tests/test_sheet_wipe.cpp).
#include "common/compat.hlsli"
#include "common/streaks.hlsli"
#include "common/arm_space.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kWipeLead = 0.02f;       // rad: a bin's drop is born this far ahead of where the blade's sweep ends, in the stroke's way
RR_CONST uint kWipeEmitMinNl = 1000u;    // nL: a bin makes its drop once it holds this (1 uL); less waits for more
// The line of water a blade leaves at the end of its stroke: what rides on ahead of it (in the sheet's source) is laid from
// kWipeRideCellsAhead cells past the sweep's end (at least kWipeLead), cells whose centres lie past the blade, which the next frames'
// sweep reaches, in kWipeLineCells columns along the arc only - a line a few millimetres wide along the blade -, each cell on the glass
// filled no deeper than the sheet holds water as sheet (the depth over which it sheds a head into a drop: shaders/sheet.hlsl
// S.breakup.y, kSheetShedDepth 1.2 mm) over what it already holds (WipeRideRoom), across the bin's band of the blade (WipeRideRows, at
// radii jittered within it each frame). A place of the line past the glass's edge is the blade pushing its water off the glass: all of
// the bin's water left goes out over that edge at once (WipeEdgePast), booked as out. What the line cannot take stays with the blade
// (its load) while it sweeps on - its bow wave, pushed along, which the next sweeps add to - and where the blade turns back or stands,
// the bin throws it off at the stroke's end as a few drops (kWipeThrowDrops, WipeThrowNl), as many as the frame's throw allowance
// lets it; the rest stays with the blade. So a stroke's end keeps a line about a cell wide at the shed depth at most, which drains as
// runners and beads, and the thrown drops run down from it. (Up to 32 columns of the reach filled to the shed depth, and what they
// could not take spread over the reach at about that depth, a slow blade turning back left a band 3-5 cm wide,
// 1940 cells over 1 mm at the top reversal (about 40 mL): a glassy lens strip whose refraction was 9.2 px on the median, 19.5 % of it
// past 25 px (rain_lab spray_truck_80_wipers_slow, High 60 Hz, pass + 1.5 s; visual3's fifth lack).) (Put into the edge's cell instead,
// the places past the edge along an arc that runs almost straight off the glass - the lab's blades near their park, pivots 3 cm under
// the bottom edge - landed 28-31 to a cell: 21-55 mm deep at the park end; the review's B.)
RR_CONST float kWipeRideCellsAhead = 2.5f;
RR_CONST uint kWipeLineCells = 1u;
// Drops a bin throws a frame where its blade turns back or stands (each of WipeThrowNl).
RR_CONST uint kWipeThrowDrops = 4u;
// The drops a pane's blades may throw in a frame (SheetConstants.limits.x, from the host): apart from the sheet's spawn budget - heavy
// rain keeps the pane's drops near 60 % of its capacity, where that budget is 0 -, while the pane's drops stay well under its capacity
// (the host's kSheetThrowCapacity: the free list then takes them whole). The stroke ends' throws and the overflow's runners (below) share
// it.
RR_CONST uint kWipeThrowAllowance = 512u;

// What a blade's bow wave holds: a bead against the rubber about a puddle's height high (2 l_c sin(theta / 2), 2.3 mm at the drops' 49.5
// deg) and some 5 mm wide, 11 uL a millimetre of blade (11 mL a metre) [derived]: the line it lays ahead of itself (one cell at most the
// shed depth, 1.2 mm over 4.5 mm: 5.4 mL a metre) and what its bin keeps besides (its load, which nothing draws until the stroke's end).
// What the bow wave cannot hold leaves during the stroke: it runs along the rubber to the end it is driven to - the lower end by gravity, the
// tip where a fast blade's turn flings it out - and off it as runners (WipeOverflowOut, WipeRunnerRadius). Kept in the bins instead, all
// a stroke swept beyond its line rode on unseen - up to 140 mL with the slow blades after a heavy pass, 15-30 times what a bow wave carries
// - and came off at the stroke's end as a burst of drops (rain_lab spray_truck_80_wipers_slow, High 60 Hz; the review's R4S-3 and RV4-4).
RR_CONST float kWipeBowUlPerMm = 11.0f;
// The most a bin of a blade binLenM (m) long holds in its bow wave (nL).
RR_FN uint WipeBowCapNl(float binLenM) { return (uint)(kWipeBowUlPerMm * max(binLenM, 0.0f) * 1.0e6f); }
// What a bin may keep in its load (nL) after its line took rodeNl this frame: the bow wave's capacity less the line.
RR_FN uint WipeHeldCapNl(uint bowCapNl, uint rodeNl) { return bowCapNl > rodeNl ? bowCapNl - rodeNl : 0u; }
// Whether a bin's overflow runs out to the blade's tip (true) or in to its inner end: the drive along the rubber at s (m from the pivot along
// the blade's line), gravity and the truck's inertia along the blade's line (g, glass m/s^2; the blade lying at `angle`, rad) and the
// centrifugal pull omega^2 s of a blade turning at omega (rad/s). The water's own contact line holds against a weak drive, which the bow
// wave's flow along the blade overcomes; only its way matters here.
RR_FN bool WipeOverflowOut(float2 g, float angle, float omega, float s) {
    return dot(g, float2(cos(angle), sin(angle))) + omega * omega * s >= 0.0f;
}
// How far past a blade's end its runners leave it (cells): out of every blade's reach (the drops' blade contact takes inner .. outer only);
// they spread kWipeRunnerSpread cells on from there along the blade's line, and a cell either way across it, so that a frame's runners do
// not all merge at birth into one lump.
RR_CONST float kWipeRunnerCells = 1.5f;
RR_CONST float kWipeRunnerSpread = 3.0f;
// The radius (m) at which runners leave a blade from inner to outer (m) at its tip (tip) or its inner end, on cells of cellM (m): past the
// end by kWipeRunnerCells, held over the blade's offset from its arm's line.
RR_FN float WipeRunnerRadius(bool tip, float inner, float outer, float offset, float cellM) {
    return tip ? outer + kWipeRunnerCells * cellM : max(inner - kWipeRunnerCells * cellM, abs(offset) + 2e-3f);
}
// The most runners an end of a blade sends off in a frame (7.7 mL of the largest drops: a slow blade's overflow at 15 Hz after a heavy pass
// reached some 7 mL a frame at one end, rain_lab spray_truck_80_wipers_slow); what the overflow holds past them, and what the frame's
// allowance refuses, rides on in the sheet past that end (CSSheetWipeEmit: kWipeRunnerLineCells cells along the blade's line).
RR_CONST uint kWipeRunnerDrops = 64u;
RR_CONST uint kWipeRunnerLineCells = 32u;
// What each of the runners an end sends off holds (nL): the overflow split evenly over as few drops as hold it at maxNl each, at most
// kWipeRunnerDrops; nothing under minNl (it waits in the end's bin).
RR_FN uint WipeRunnerNl(uint overNl, uint minNl, uint maxNl) {
    if (overNl < minNl) return 0u;
    uint drops = min((overNl + maxNl - 1u) / max(maxNl, 1u), kWipeRunnerDrops);
    return min(overNl / max(drops, 1u), maxNl);
}

// What each of the drops a bin throws holds (nL): the bin's water split evenly over as few drops as hold it at maxNl each (the largest
// drop CSSpawn makes), at most kWipeThrowDrops; nothing under minNl. The rest (count x the share's rounding, and what four drops cannot
// take) stays with the blade.
RR_FN uint WipeThrowNl(uint leftNl, uint minNl, uint maxNl) {
    if (leftNl < minNl) return 0u;
    uint drops = min((leftNl + maxNl - 1u) / max(maxNl, 1u), kWipeThrowDrops);
    return min(leftNl / max(drops, 1u), maxNl);
}
// The sheet's solver has no wall where the blade is: water ahead of a slow blade (near its pivot, at high frame rates, where the
// line waits a frame or two) flows downhill across its line during the substeps, and lay as streaks in the wiped glass behind it
// (rain_lab spray_truck_80_wipers_slow, High 60 Hz). So a blade's sweep reaches this many cells back behind where it started the
// frame (CSSheetEvents): what crossed the rubber goes back into its load. Less than the line's lead: the line a stroke leaves past its
// end lies beyond the next stroke's reach back.
RR_CONST float kWipeBackCells = 1.5f;
// The load buffer (RWByteAddressBuffer, one per pane, kept from frame to frame): 4 arms x kWipeLoadBins bins (nL), then per arm the
// way its blade last turned (asuint of +1 or -1; 0 none yet), where a standing blade's load goes.
RR_CONST uint kWipeDirWord = 4u * kWipeLoadBins;
RR_CONST uint kWipeLoadWords = kWipeDirWord + 4u;
// While the sheet's solver is not running, the bins drain (CSSheetWipeEmit, down to the smallest drop) for as long as the ledger reads
// at least this much in them (nL): draining leaves an arm less than its smallest drop (4 nL) only, which waits for the blades.
RR_CONST uint kWipeIdleHeldNl = 16u;

// The bin of a blade's load that a point at radius rad (m) from the pivot falls into: kWipeLoadBins over [inner, outer) (m), the
// drops' own rule (shaders/sim.hlsl, the bow wave's load); a radius outside falls into the end bin.
RR_FN uint WipeLoadBin(float rad, float inner, float outer) {
    float u = (rad - inner) / max(outer - inner, 1e-4f);
    return (uint)clamp(floor(u * (float)kWipeLoadBins), 0.0f, (float)kWipeLoadBins - 1.0f);
}

// The radius (m) of a point `within` (0..1) across bin `bin` of a blade from inner to outer (m).
RR_FN float WipeBinRadius(uint bin, float inner, float outer, float within) {
    return inner + ((float)bin + within) * (outer - inner) / (float)kWipeLoadBins;
}

// The whole nanolitres a blade takes from a cell holding excessNl over what the blade leaves: rounded down or up at random with the
// fraction as the odds (u uniform in [0, 1)), so that the total over cells and frames is exact on average and the cell loses exactly
// what the bin gains (never more than the excess and a nanolitre).
RR_FN uint WipeTakeNl(float excessNl, float u) {
    return (uint)floor(max(excessNl, 0.0f) + u);
}

// What a bin holding loadNl emits this frame as its one drop (nL): nothing under minNl or when the budget refuses it (allowed false),
// else all of it up to the largest drop (maxNl). The rest waits in the bin.
RR_FN uint WipeEmitNl(uint loadNl, uint minNl, uint maxNl, bool allowed) {
    return (allowed && loadNl >= minNl) ? min(loadNl, maxNl) : 0u;
}

// One bin of the drain's walk outward along a blade (CSSheetWipeEmit while the solver is not running): v is the bin's load with what
// the bins inward of it handed on. Under the smallest drop the bin hands it all on (carry), but at the tip, which keeps whatever it
// gets: the arm's water ends in bins that can each make a drop, all of it unless the arm holds less than one. Returns what the bin keeps.
RR_FN uint WipeDrainKeep(uint v, uint smallest, bool tip, RR_OUT(uint) carry) {
    bool onward = v < smallest && !tip;
    carry = onward ? v : 0u;
    return onward ? 0u : v;
}

// How far past the sweep's end (rad, at radius rad, m) a blade's pushed water lies: the game's lane lead laneM (m) - its glass
// config's drops_moving_offset, the same at every radius (the lane is the blade's line moved, not turned; SimConstants.view.y, set
// while the blade is the engine's own: 2026-11-15) - or, with none known (laneM 0), kWipeLead.
RR_FN float WipeLeadAngle(float rad, float laneM) { return laneM > 0.0f ? laneM / max(rad, 1e-3f) : kWipeLead; }

// The angle (rad) past the sweep's end at which the water riding on ahead of a blade starts, at radius rad (m), on cells of cellM (m):
// the lane (WipeLeadAngle), but no nearer than kWipeRideCellsAhead cells - the next frame's sweep must reach the line's cells (on a
// 4.5 mm map that floor, 11.25 mm, is under ETS2's 15 mm lane and over ATS's 10 mm one).
RR_FN float WipeRideLead(float rad, float cellM, float laneM) {
    return max(WipeLeadAngle(rad, laneM), kWipeRideCellsAhead * cellM / max(rad, 1e-3f));
}

// Part k of `parts` of totalNl (nL), whole: the parts sum to the total exactly.
RR_FN uint WipeSplitNl(uint totalNl, uint parts, uint k) {
    return totalNl / parts + (k < totalNl % parts ? 1u : 0u);
}

// The cells across a bin's band of the blade (binWidthM, m) the ride is laid over: the band's width in cells of cellM (m), at least 1
// (two on a High windshield: 8.65 mm bins, 4.5 mm cells).
RR_FN uint WipeRideRows(float binWidthM, float cellM) { return max((uint)(binWidthM / max(cellM, 1e-4f) + 0.5f), 1u); }

// The nL a ride may add to a cell that holds holdsMm (mm) already, of nlPerMm nL per mm of depth: up to depthMm (the shed depth).
RR_FN uint WipeRideRoom(float holdsMm, float depthMm, float nlPerMm) { return (uint)max((depthMm - max(holdsMm, 0.0f)) * nlPerMm, 0.0f); }


// The point of a blade at radius rad (m) from its pivot when the blade lies at `angle` (rad): the blade's line runs `offset` (m)
// beside its arm's (left of the blade's direction), so the point lies asin(offset / rad) beyond the blade angle (shaders/sim.hlsl
// PastBlade, shaders/wiper.hlsl BladeAngleAt). rad must exceed |offset|. A pantograph's (panto.x > 0): rad in its arm's space
// (common/arm_space.hlsli ArmPoint).
RR_FN float2 WipeBladePoint(float2 pivot, float offset, float4 panto, float angle, float rad) {
    return ArmPoint(pivot, offset, panto, angle, rad);
}

// How far ahead of where a blade started the frame its sweep reaches at least (rad, at radius r, m, on cells of cellM, m): to the far
// side of the cells of the line it laid last frame (WipeRideLead past its sweep's end then, which is where it started this frame).
RR_CONST float kWipeLineReachCells = 0.75f; // cells past the line's lead: the far side of its cells, on the arc's diagonal through them
RR_FN float WipeLineReach(float r, float cellM, float laneM) { return WipeRideLead(r, cellM, laneM) + kWipeLineReachCells * cellM / max(r, 1e-3f); }

// Whether glass point g (m) lies under a blade's sweep this frame - the field's test (shaders/fields.hlsl), reaching kWipeBackCells
// cells of cellM (m) back behind where the blade started the frame (what flowed across its line during the last substeps), and ahead
// at least as far as the line it laid last frame (WipeLineReach): a blade that moves less than that in a frame gathers its last line up
// again before it lays the next one, so that the lines of a slow blade's last frames do not stack into a band at its stroke's end (as
// wide as the line's lead, 3-4 cells, laid while the blade moved less than the lead a frame), and where the blade turns back only the
// last line is left. The blade's arm turns about `pivot` (m), its rubber from `inner` to `outer` (m) along a line `offset`
// (m) beside the arm's, from blade angle `from` to `to` (rad) this frame. rad: g's distance from the pivot (m) - a pantograph's
// (panto.x > 0): its radius in the arm's space (common/arm_space.hlsli), the blade then reaching from inner to outer there too.
// (CSSheetEvents takes the first working arm that sweeps a cell.) laneM: the game's lane lead (m, WipeLeadAngle; 0 none).
RR_FN bool WipeSweepHolds(float2 g, float2 pivot, float inner, float outer, float offset, float4 panto, float from, float to, float cellM,
                          float laneM, RR_OUT(float) rad) {
    float ang;
    if (!ArmPolar(g, pivot, offset, panto, rad, ang) || rad < inner || rad > outer) return false;
    float r = ArmSpeedRadius(panto, rad); // m the blade moves here per radian
    float span = to - from;
    float way = sign(span);
    float back = way * kWipeBackCells * cellM / r;    // rad, the way back
    float ahead = way * WipeLineReach(r, cellM, laneM); // rad, the least reach ahead
    float start = from - back;
    float reach = (abs(span) >= abs(ahead) ? span : ahead) + back;
    float into = ang - start;
    into -= 6.2831853f * floor((into + 3.14159265f) / 6.2831853f);
    return abs(span) > 1e-5f && into * reach >= 0.0f && abs(into) <= abs(reach);
}

// Whether the glass box [lo, hi] (m) may hold a point that a blade's sweep holds (WipeSweepHolds, the same blade): the swept annulus
// sector - reaching kWipeBackCells back and the line's reach ahead at its inner radius (where both are widest), widened by the blade's
// offset from its arm's line - bounded by a box (its corners and the outer circle's extremes within it, angles k pi / 2: a sweep may run
// past +-pi), with a cell of margin, against the box. Never false where a point of the box is swept (tests/test_sheet_wipe.cpp); the
// events pass skips the blades for a tile and its reach far from every sweep - a frame's sweep crosses few of them.
RR_FN bool WipeSweepNear(float2 lo, float2 hi, float2 pivot, float innerR, float outer, float offset, float4 panto, float from, float to,
                         float cellM, float laneM) {
    float span = to - from;
    if (abs(span) <= 1e-5f) return false;
    if (panto.x > 0.0f) {
        // A pantograph's blade (common/arm_space.hlsli): its middle runs on the circle of radius panto.x, the blade from innerR - panto.z
        // to outer - panto.z along its fixed direction from there - the box of the middle's arc moved by the blade's two ends.
        float backP = sign(span) * kWipeBackCells * cellM / panto.x;
        float aheadP = from + sign(span) * WipeLineReach(panto.x, cellM, laneM);
        float p0 = min(min(from - backP, to), aheadP), p1 = max(max(from - backP, to), aheadP);
        float2 mmin = float2(1e9f, 1e9f), mmax = float2(-1e9f, -1e9f);
        for (uint k = 0; k < 2u; ++k) {
            float a = k == 0u ? p0 : p1;
            float2 m = pivot + float2(cos(a), sin(a)) * panto.x;
            mmin = min(mmin, m);
            mmax = max(mmax, m);
        }
        for (int q = -8; q <= 8; ++q) {
            float a = 1.5707963f * (float)q;
            if (a < p0 || a > p1) continue;
            float2 m = pivot + float2(cos(a), sin(a)) * panto.x;
            mmin = min(mmin, m);
            mmax = max(mmax, m);
        }
        float2 d = float2(cos(panto.y), sin(panto.y));
        float2 e0 = d * (innerR - panto.z), e1 = d * (outer - panto.z);
        float2 pmin = mmin + min(e0, e1), pmax = mmax + max(e0, e1);
        return hi.x >= pmin.x - cellM && hi.y >= pmin.y - cellM && lo.x <= pmax.x + cellM && lo.y <= pmax.y + cellM;
    }
    float inner = max(max(innerR, abs(offset)), 1e-3f); // (WipeSweepHolds takes radii from both on)
    float back = sign(span) * kWipeBackCells * cellM / inner;
    float ahead = from + sign(span) * WipeLineReach(inner, cellM, laneM);
    float widen = asin(saturate(abs(offset) / inner));
    float a0 = min(min(from - back, to), ahead) - widen, a1 = max(max(from - back, to), ahead) + widen;
    float2 bmin = float2(1e9f, 1e9f), bmax = float2(-1e9f, -1e9f);
    for (uint k = 0; k < 4u; ++k) {
        float a = (k & 1u) != 0u ? a1 : a0, r = (k & 2u) != 0u ? outer : inner;
        float2 p = pivot + float2(cos(a), sin(a)) * r;
        bmin = min(bmin, p);
        bmax = max(bmax, p);
    }
    for (int q = -8; q <= 8; ++q) {
        float a = 1.5707963f * (float)q;
        if (a < a0 || a > a1) continue;
        float2 p = pivot + float2(cos(a), sin(a)) * outer;
        bmin = min(bmin, p);
        bmax = max(bmax, p);
    }
    return hi.x >= bmin.x - cellM && hi.y >= bmin.y - cellM && lo.x <= bmax.x + cellM && lo.y <= bmax.y + cellM;
}

// The glass edge a point past the pane lies beyond - the one it lies furthest past: 0 left (glass x < 0), 1 right, 2 top, 3 bottom, in
// the order of the ledger's edge words (common/sim_shared.hlsli kLedgerOutLeft + it). at: glass space (m, x from the centre line, y up
// from the bottom edge); size: the pane (m).
RR_FN uint WipeEdgePast(float2 at, float2 size) {
    float left = -0.5f * size.x - at.x, right = at.x - 0.5f * size.x, top = at.y - size.y, bottom = -at.y;
    uint edge = 0u;
    float most = left;
    if (right > most) { edge = 1u; most = right; }
    if (top > most) { edge = 2u; most = top; }
    if (bottom > most) edge = 3u;
    return edge;
}

RR_NAMESPACE_END

#endif
