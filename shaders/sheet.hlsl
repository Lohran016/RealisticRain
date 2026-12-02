// entries: cs:CSSheetPin=sheet_pin cs:CSSheetAbsorb=sheet_absorb cs:CSSheetEvents=sheet_events cs:CSSheetWipeEmit=sheet_wipe_emit cs:CSSheetTiles=sheet_tiles cs:CSSheetStep=sheet_step cs:CSSheetWaves=sheet_waves
// The water sheet (solver v2): a lubrication film of water flowing on the glass - the spray a vehicle passing the other way
// throws at the cab (src/simulation/spray_model.h; the design notes). Its numerical core is shared with the CPU
// reference and the unit tests (common/sheet_flux.hlsli): Engquist-Osher face fluxes of the kinematic flux q(h) on minmod MUSCL
// states, the capillary-hydrostatic flux with the entropy mobility, a sub-grid contact line (a hysteresis gate on fronts entering
// dry glass, retraction of thin edges and of holes at dirty glass, pinning) and a donor-based positivity limiter: the water is
// kept exactly and no depth goes under 0, so no clamp makes water.
// A sheet cell (texel) holds x the depth (mm), y, z the film's mean velocity (m/s, glass space: x right, y up; for the rendering),
// w the fresh water's turbidity (0..1). A cell covers r x r texels of the pane's field exactly (an integer grid ratio, S.step.w).
// Per pane and frame (the C++ side: RainSystem::Impl::RunSimulation, after the drops' substeps and before the field update, so
// that the sheet's drops come first in the spawn queue after the drops' own and the field takes this frame's hand-over):
//   CSSheetAbsorb   drops that touch the sheet where it is drawn join it (their volume into the source texture, in nL, and into the
//                   impacts' texture the turbidity reads)
//   CSSheetEvents   the frame's deposit (the spray's hit: its flux with the pass's pattern and its slaps, common/sheet_deposit.hlsli)
//                   and the drops' water; the turbidity; the shear and the glass the substeps read; compact bodies gathered into
//                   their deepest cell and cells touching water only at a corner into it; isolated wet cells (and so the gathered
//                   bodies) into beads, over-deep ridges into drops and each block's loose water (film-level water, thin lines held
//                   across the slope) into one drop (a per-frame budget, into the GPU spawn queue the next frame's CSSpawn consumes); film-level
//                   water to the film (sheetHand, which this frame's CSFieldUpdate adds); what the blades sweep into their load
//                   (common/sheet_wipe.hlsli); the dewetting holes (common/sheet_flux.hlsli SheetHole: opened where a raindrop
//                   strikes a thin film and at the glass's defects, their fronts advanced at the dewetting speed; a cell a hole
//                   covers pushes its water out into the rim in the substeps); the rain's film that falls on the drawn sheet
//                   (common/rain_film.hlsli: into it while water is laid, run off after; the film gets none there). When the solver
//                   stops (S.control.x), what is left as sheet water beads by blocks and the rest goes to the film
//   CSSheetWipeEmit the blades' load into their bow wave: a drop per bin of each blade that holds enough, born on its leading edge
//                   and carried by it (the drops' blade contact pushes it on and leaves it at the stroke's end, shaders/sim.hlsl);
//                   of the rest, with what the carried drops spilled, a line rides on ahead of the blade in the source (laid next
//                   frame, swept up again as the blade comes on, left past the stroke's end where it turns back), and what the line
//                   cannot take stays with the blade up to what its bow wave holds (11 mL a metre of rubber), which it throws off as
//                   drops where it turns back; what the bow wave cannot hold runs off the blade's ends as runners every frame
//   CSSheetTiles    the 16 x 16-cell tiles the substeps run on: those water can reach this frame (common/sheet_tiles.hlsli)
//   CSSheetStep     one substep, N times (the host's step rule, from the rate the ledger reports; slow motion past 24), over the
//                   active tiles (DispatchIndirect), the first and an even count's last over the whole sheet
// CSSheetPin builds the glass's maps once (the hysteresis factor m(x) and the dirt d(x), from glass-space hashes). CSSheetWaves keeps
// the clock of the waves its surface is drawn with (common/sheet_surface.hlsli; shaders/splat.hlsl PSResolveHeight), before the resolve.
// The ledger (common/sim_shared.hlsli kLedger*) counts the water in nanolitres: what each pass lays, takes in, hands over or lets
// out, and the state after the last substep, so that deposited = in the sheet + out + film + beads + shed + wiped - absorbed -
// what rode on (less this frame's, still in the source), and wiped + the drops' spill taken in = the bow wave's drops + what rode on
// + what waits in the blades' load.
#include "common/sim_shared.hlsli"
#include "common/drop_physics.hlsli"
#include "common/random.hlsli"
#include "common/sheet_flux.hlsli"
#include "common/sheet_deposit.hlsli"
#include "common/sheet_surface.hlsli"
#include "common/sheet_tiles.hlsli"
#include "common/sheet_wipe.hlsli"
#include "common/rain_film.hlsli"

cbuffer SimCB : register(b0) { SimConstants C; };
cbuffer SheetCB : register(b1) { SheetConstants S; };
cbuffer SubstepCB : register(b2) { SheetSubstep U; };

SamplerState g_linearClamp : register(s0);

// The resources of the four passes. Each entry point uses its own set; a register serves another resource in another pass.
// The glass maps are packed in one R32_UINT texel (PackPin): feature level 11.0 guarantees typed UAV stores of R32_UINT, and the
// two-channel 8-bit format they were in is not on the list the hardware must write.
RWTexture2D<uint> g_pinOut : register(u0);                // CSSheetPin
RWStructuredBuffer<Drop> g_drops : register(u0);          // CSSheetAbsorb
AppendStructuredBuffer<uint> g_freeAppend : register(u1); // CSSheetAbsorb: the free slots of the drops
RWTexture2D<uint> g_sourceOut : register(u2);             // CSSheetAbsorb: nL that drops gave each cell this frame; CSSheetWipeEmit:
                                                          // nL of the blades' load riding on ahead of them (laid next frame)
RWByteAddressBuffer g_ledgerAbsorb : register(u3);        // CSSheetAbsorb: the pane's ledger
RWTexture2D<float4> g_sheetOut : register(u0);            // CSSheetEvents, CSSheetStep
RWByteAddressBuffer g_ledger : register(u1);              // CSSheetEvents, CSSheetStep
RWTexture2D<float> g_handOut : register(u2);              // CSSheetEvents: mm handed to the film this frame
RWTexture2D<float4> g_cellOut : register(u3);             // CSSheetEvents: what the substeps read per cell (see g_cell)
AppendStructuredBuffer<SpawnRecord> g_spawnOut : register(u4); // CSSheetEvents, CSSheetWipeEmit: beads, shed and bow-wave drops,
                                                               // for the next CSSpawn
// CSSheetEvents, CSSheetWipeEmit: the blades' load (common/sheet_wipe.hlsli kWipeLoadWords: per arm and bin the nL its blade swept
// off the sheet that wait to become its bow wave, then per arm the way it last turned); kept from frame to frame.
RWByteAddressBuffer g_wipeLoad : register(u5);
// CSSheetEvents: each 16 x 16-cell tile's greatest depth after the pass (mm, float bits: InterlockedMax keeps a non-negative float's
// order), which CSSheetTiles turns into the tiles the substeps run on; cleared by the host before the pass.
RWTexture2D<uint> g_tileMaxEvents : register(u6);
Texture2D<float4> g_sheetIn : register(t0);               // CSSheetAbsorb, CSSheetEvents, CSSheetStep: the sheet so far; CSSheetWipeEmit:
                                                          // the sheet after this frame's events pass (what the ride's cells hold)
StructuredBuffer<float4> g_wiperState : register(t1);     // CSSheetEvents, CSSheetWipeEmit: the game's blades tracked this frame
                                                          // (shaders/wiper.hlsl)
Texture2D<uint> g_pin : register(t2);                     // CSSheetEvents: the glass's maps (CSSheetPin, packed)
Texture2D<float4> g_field : register(t3);                 // CSSheetEvents: the pane's film (x, um) after this frame's update
Texture2D<uint> g_source : register(t4);                  // CSSheetEvents: nL from the drops CSSheetAbsorb took in, and what the blades'
                                                          // load put ahead of them last frame (CSSheetWipeEmit)
Texture2D<uint> g_impact : register(t5);                  // CSSheetEvents: of those, nL from the drops that joined (their impacts), with
                                                          // kSheetStrikeBit where a raindrop that had just landed struck a thin film
// CSSheetEvents: each cell's dewetting hole (common/sheet_flux.hlsli SheetHole, a float4: the nucleus xy in glass m, the radius its front
// reached on the cell's ray (m, 0: none), how long the cell stays out of holes (s)), last frame's in, this frame's out (a texture pair).
Texture2D<float4> g_holeIn : register(t6);
RWTexture2D<float4> g_holeOut : register(u7);
// CSSheetStep: per cell, for this frame: x, y the air's shear on the water (Pa, glass x, y; before the waves' gain), z what holds a
// front out of the cell when it is the dry receiver, before its own sheet water damps it (N/m: sigma dcos0 m(x) less the film's
// prewet), w the dirt d(x).
Texture2D<float4> g_cell : register(t1);

DropForceParams LoadForces() {
    DropForceParams f = (DropForceParams)0;
    f.gravity = C.force0.xy;
    f.inertial = C.force0.zw;
    f.glassSize = C.force1.xy;
    f.stagnation = C.force1.zw;
    f.faceExtent = C.force2.xy;
    f.airTangential = C.force2.zw;
    f.airSpeed = C.force3.x;
    f.edgeSpeedMax = C.force3.y;
    f.blFactor = C.force3.z;
    f.attachedBlend = C.force3.w;
    return f;
}

bool OnGlass(int2 t) { return all(t >= int2(0, 0)) && t.x < (int)S.size.x && t.y < (int)S.size.y; }

// Glass space of a cell's centre (m): x from the pane's centre line, y up from its bottom edge. Texture rows run down the glass.
float2 CellToGlass(int2 t) {
    return float2(((t.x + 0.5f) / S.size.x - 0.5f) * C.glass.x, (1.0f - (t.y + 0.5f) / S.size.y) * C.glass.y);
}

// In-plane gravity plus the truck's inertia (m/s^2), and gravity across the glass from |g| (the gravity scale may differ from 1).
float2 GravityAlong() { return C.force0.xy + C.force0.zw; }
float GravityAcross() { return sqrt(max(S.flow.x * S.flow.x - dot(C.force0.xy, C.force0.xy), 0.0f)); }

// nL in a cell 1 mm deep, and mm of depth one nL makes in a cell.
float NlPerMm() { return S.size.z * S.size.w * 1e9f; }

// The group's sum of a ledger quantity (nL) as whole nanolitres: rounded at random with the fraction as its odds, so the expected
// total is exact however small a group's share is.
uint LedgerNl(float v, uint group, uint word, uint seed) {
    return (uint)floor(max(v, 0.0f) + rr_unorm(rr_hash3(group, word, seed)));
}

// ------------------------------------------------------------------ CSSheetPin: the glass's maps, once per pane
// x: the hysteresis factor m(x) = 1 +- 0.3 on the glass's dcos, stored as (m - 0.7) / 0.6; y: the dirt d(x) / 1.5, where holes open
// and receding lines are held (common/sheet_flux.hlsli SheetPinMap). Positions from the glass's bottom-left corner, as the CPU
// reference takes them (src/simulation/sheet_reference.cpp), so the same seed gives the same maps on both sides. 16 bits each.
uint PackPin(float2 v) { return (uint)(saturate(v.x) * 65535.0f + 0.5f) | ((uint)(saturate(v.y) * 65535.0f + 0.5f) << 16); }
float2 UnpackPin(uint p) { return float2((float)(p & 0xFFFFu), (float)(p >> 16)) * (1.0f / 65535.0f); }

[numthreads(8, 8, 1)]
void CSSheetPin(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)S.size.x || id.y >= (uint)S.size.y) return;
    float2 p = float2((id.x + 0.5f) * S.size.z, (S.size.y - id.y - 0.5f) * S.size.w);
    float2 m = SheetPinMap(p, asuint(S.events.z));
    g_pinOut[id.xy] = PackPin(float2((m.x - 0.7f) / 0.6f, m.y / 1.5f));
}

// ------------------------------------------------------------------ CSSheetAbsorb: drops lying in the sheet join it
// One thread per drop slot, after the drops' substeps and before the events pass. A drop that touches the sheet where it is drawn -
// kSheetJoinDepth or more at its centre and at its contact radius on four sides (common/sheet_flux.hlsli SheetDropJoins), whatever the
// drop's own height: a drop coalesces with a water film within milliseconds - gives its volume to the source of the cells under its
// footprint (nL; common/sheet_flux.hlsli SheetDropFootprintMm) while water is laid on the sheet, and afterwards lets it run off with the
// sheet at once (SheetJoinFeeds; ledger word 32), the same into the impacts' texture either way (the turbidity its impact churns,
// CSSheetEvents), and dies. Not a drop a blade carries, nor one the sheet made less than kSheetAbsorbAge ago (SheetDropMayJoin; its
// kSheetMadeTheta), nor a blade's thrown drop or runner before its own age, 0.3-0.8 s (kSheetBladeTheta, SheetJoinAge: a stroke end's throw
// joins over half a second, not in one frame): a bead is born where no wet neighbour exists, so the two forms do not flicker into each other.
// A frame's joins see each other - a drop laid as a bump reserves its peak in its centre cell's impacts, and waits a frame where other drops
// raised that cell this frame past its bound (SheetJoinGainMm) -; a drop that needs a bump wider than the reach joins what fits and stays a drop with
// the rest (SheetJoinFitNl); a bump is laid where the drop joins, cut by the glass's edge, its part past the edge out over it. A raindrop that has just
// landed (not a drop the GPU made, in its first frame on the glass) striking the sheet where it is thinner than kSheetStrikeDepth marks
// the cell under it (kSheetStrikeBit in its impacts): its crater may open a dewetting hole there (CSSheetEvents decides, on the cell's
// depth: common/sheet_flux.hlsli SheetStrikeOdds). CSUpdate already binds eight UAVs, the most feature level 11.0 allows: so a pass of its
// own.
RWTexture2D<uint> g_impactOut : register(u4); // CSSheetAbsorb: nL of the drops that joined each cell this frame (their impacts)

[numthreads(64, 1, 1)]
void CSSheetAbsorb(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= C.counts.x) return;
    Drop d = g_drops[i];
    if ((d.flags & kDropAlive) == 0u || !(d.volume > 0.0f)) return;
    // (a blade's drop - a stroke end's throw, an overflow's runner - from its own age: common/sheet_flux.hlsli SheetJoinAge)
    float joinAge = SheetJoinAge(SheetBladeDrop(d.theta), d.flags >> 8);
    if (!SheetDropMayJoinAt((d.flags & kDropCarried) != 0u, SheetMadeDrop(d.theta), d.age, joinAge)) return;
    float2 uv = float2(d.pos.x / C.glass.x + 0.5f, 1.0f - d.pos.y / C.glass.y);
    if (any(uv < 0.0f) || any(uv > 1.0f)) return;
    // The sheet's depth at the drop's centre first (most drops of a pass lie off the sheet), then at its contact radius on four sides
    // (uv rows run down the glass); mm in the texture, m for the rule.
    float hC = g_sheetIn.SampleLevel(g_linearClamp, uv, 0).x;
    if (!(hC * 1e-3f >= kSheetJoinDepth)) return;
    float theta = DropTheta(d, C.force6.x);
    float2 r = ContactRadiusMm(d.volume, theta) * 1e-3f / C.glass.xy; // uv
    float hE = g_sheetIn.SampleLevel(g_linearClamp, uv + float2(r.x, 0.0f), 0).x;
    float hW = g_sheetIn.SampleLevel(g_linearClamp, uv - float2(r.x, 0.0f), 0).x;
    float hN = g_sheetIn.SampleLevel(g_linearClamp, uv - float2(0.0f, r.y), 0).x;
    float hS = g_sheetIn.SampleLevel(g_linearClamp, uv + float2(0.0f, r.y), 0).x;
    if (!SheetDropJoins(hC * 1e-3f, hE * 1e-3f, hW * 1e-3f, hN * 1e-3f, hS * 1e-3f)) return;
    if ((d.flags & kDropSecondary) == 0u && d.age <= 1.5f * S.step.y && hC * 1e-3f < kSheetStrikeDepth)
        InterlockedOr(g_impactOut[clamp(int2(floor(uv * S.size.xy)), int2(0, 0), int2(S.size.xy) - 1)], kSheetStrikeBit);
    uint nl = (uint)(d.volume * 1000.0f + 0.5f); // uL -> nL; the source and the ledger book the same whole number
    // Over the drop's footprint: the cells under a square of its contact area around it (moved onto the glass at an edge), each by how
    // much of it the square covers - a small drop's square is one cell, its centre's bilinear weights -, in whole nL that add up to nl
    // (the last cell takes the rest); a footprint wider than a cell as a smooth bump of the same peak instead. So no cell gains more than
    // the drop's mean depth over its footprint (at most a puddle's height, 2.3 mm). Into the 2 x 2 cells around its centre, the multi-millilitre runners of the wipers' stroke ends - absorbed where the bow
    // wave's band lies at the shed depth, 1.2 mm, over the 1.13 mm a puddle-sized drop stands on - made cells 18-350 mm deep (rain_lab
    // spray_truck_80_wipers_slow; the review's A); into its nearest cell alone a shed drop of 30-120 uL made it 2-7 mm deeper (the fix
    // step).
    float2 cellMm = S.size.zw * 1000.0f;
    // (as wide as it must not to raise the water by more than it holds there, nor past the depth heads shed at, S.breakup.y; on a sheet
    // under the mobility cap, nor past the depth the frame was stepped for, S.limits.y: common/sheet_flux.hlsli SheetJoinFootprintMm)
    float shedMm = (S.breakup.y > 0.0f ? S.breakup.y : kSheetShedDepth) * 1000.0f;
    float foot = SheetJoinFootprintMm(d.volume, theta, hC, S.limits.y, shedMm);
    float2 span = float2(SheetAbsorbHalfCells(foot, cellMm.x), SheetAbsorbHalfCells(foot, cellMm.y)); // half-widths (cells)
    // While water is laid on the sheet the joined water is the sheet's; afterwards it runs off with the sheet at once (common/sheet_flux.hlsli
    // SheetJoinFeeds: the rain could otherwise keep a sheet for as long as it falls). Its impact churns the water either way.
    bool feeds = SheetJoinFeeds(S.deposit.x, S.breakup.w >= 1.0f || S.inject2.z > 0.5f);
    // The most this frame's joins may raise a cell (nL over it): the drop's own bound where it joins (common/sheet_flux.hlsli SheetJoinGainMm).
    float boundNl = SheetJoinGainMm(hC, S.limits.y, shedMm) * NlPerMm();
    bool square = max(span.x, span.y) <= 1.0f;
    float2 pc = uv * S.size.xy; // cells: cell i spans [i, i + 1]
    float radius = 0.0f, sum = 1.0f;
    int2 lo, hi;
    uint join = nl; // what joins this frame (a drop too large for a bump within the reach joins what fits; the rest stays a drop)
    if (square) {
        // A footprint no wider than a cell either way: the cells under a square of its contact area (moved onto the glass at an edge,
        // a cell at most), each by how much of it the square covers - a small drop's square is one cell, its centre's bilinear weights.
        pc = float2(SheetAbsorbCentre(pc.x, span.x, S.size.x), SheetAbsorbCentre(pc.y, span.y, S.size.y));
        lo = max(int2(floor(pc - span)), int2(0, 0));
        hi = min(int2(ceil(pc + span)) - 1, int2(S.size.xy) - 1);
        sum = 1.0f / (4.0f * span.x * span.y); // (the square's weights' norm)
    } else {
        // Wider: a smooth bump of the same peak (common/sheet_flux.hlsli SheetJoinWeight) over the cells within its radius, laid where the
        // drop joins - cut by the glass's edge, its part past the edge leaving the glass over it -, at most kSheetAbsorbReach cells wide
        // (SheetJoinBumpMm): a drop that needs a wider one joins what the bump holds at its peak (SheetJoinFitNl) and keeps the rest.
        radius = SheetJoinBumpMm(foot, min(cellMm.x, cellMm.y));
        float2 reach = float2(radius, radius) / cellMm; // cells
        lo = int2(floor(pc - reach));
        hi = int2(ceil(pc + reach)) - 1;
        sum = 0.0f;
        [loop] for (int y = lo.y; y <= hi.y; ++y)
            [loop] for (int x = lo.x; x <= hi.x; ++x)
                sum += SheetJoinWeight(length((float2(x, y) + 0.5f - pc) * cellMm), radius);
        if (radius < kSheetJoinSmooth * foot) { // the reach cut it: at most the uncut bump's peak, the footprint's mean depth
            uint smallest = max((uint)ceil(C.drop1.x * 1000.0f), 1u);
            join = SheetJoinFitNl(nl, sum, d.volume / (3.14159265f * foot * foot) * NlPerMm());
            if (nl - join < smallest) join = nl; // (no drop under the smallest is left)
        }
    }
    int2 mid = clamp(int2(floor(pc)), int2(0, 0), int2(S.size.xy) - 1); // the cell under its centre, which takes the bump's rounding
    // The frame's joins see each other where they would stack: a drop laid as a bump (wider than a cell: a stroke end's throw, a runner, a
    // merged drop), while water is laid on the sheet, first reserves its peak in its centre cell's impacts (which hold what joined each cell
    // this frame); if other drops already raised that cell this frame past the bound, the reservation is taken back and the drop waits for the
    // next frame, whole; else its parts are laid and the reservation goes. (Each drop read the sheet as the frame found it and the peaks of a
    // stroke end's throw stacked: the review's RV4-4.) A drop no wider than a cell raises its few cells by its own small depth: it does not
    // reserve. (Reserving every part of every joining drop, and taking all back on a clash, tripled this pass's registers - 24 temps against 8 -
    // and cost the heavy passes 0.04-0.07 ms a frame at High 60 Hz, the pass running over every drop slot; the fix4c step.)
    // Over the footprint, in whole nL that add up to what joins: the square's last cell, the bump's centre cell takes the rounding's rest.
    // Each part goes into the cell's source while water is laid on the sheet (else it runs off with the sheet) and into its impacts (the
    // turbidity its impact churns); a part of a bump past the glass's edge leaves it over that edge (out, with its height on the left and right
    // edges, so that the door windows take it as the sheet's own outflow; with nothing laid it runs off with the rest).
    uint given = 0u;
    if (square) { // (its cells lie on the glass)
        [loop] for (int y1 = lo.y; y1 <= hi.y; ++y1)
            [loop] for (int x1 = lo.x; x1 <= hi.x; ++x1) {
                float w = SheetAbsorbCover(pc.x, span.x, x1) * SheetAbsorbCover(pc.y, span.y, y1) * sum;
                uint part = (x1 == hi.x && y1 == hi.y) ? join - given : min((uint)(join * w + 0.5f), join - given);
                given += part;
                if (part > 0u) {
                    InterlockedAdd(g_impactOut[int2(x1, y1)], part);
                    if (feeds) InterlockedAdd(g_sourceOut[int2(x1, y1)], part);
                }
            }
    } else {
        uint reserved = 0u;
        if (feeds) {
            reserved = (uint)((float)join * SheetJoinWeight(length((float2(mid) + 0.5f - pc) * cellMm), radius) / max(sum, 1e-20f));
            uint was;
            InterlockedAdd(g_impactOut[mid], reserved, was);
            uint others = was & ~kSheetStrikeBit;
            if (others > 0u && (float)(others + reserved) > max(boundNl, (float)reserved)) {
                InterlockedAdd(g_impactOut[mid], 0u - reserved);
                return; // it waits for the next frame, whole
            }
        }
        [loop] for (int y2 = lo.y; y2 <= hi.y; ++y2)
            [loop] for (int x2 = lo.x; x2 <= hi.x; ++x2) {
                float w = SheetJoinWeight(length((float2(x2, y2) + 0.5f - pc) * cellMm), radius) / max(sum, 1e-20f);
                uint part = min((uint)(join * w), join - given);
                given += part;
                if (part == 0u) continue;
                int2 c2 = int2(x2, y2);
                if (OnGlass(c2)) {
                    InterlockedAdd(g_impactOut[c2], part);
                    if (feeds) InterlockedAdd(g_sourceOut[c2], part);
                } else if (feeds) {
                    uint edge = SheetCellEdgePast(x2, y2, (int)S.size.x, (int)S.size.y); // (the ledger's edge words' order)
                    g_ledgerAbsorb.InterlockedAdd(4u * kLedgerOut, part);
                    g_ledgerAbsorb.InterlockedAdd(4u * (kLedgerOutLeft + edge), part);
                    if (edge < 2u) { // the left and right edges' height (nL cm, from the edge cell's centre)
                        float heightCm = (1.0f - (clamp((float)y2, 0.0f, S.size.y - 1.0f) + 0.5f) / S.size.y) * C.glass.y * 100.0f;
                        g_ledgerAbsorb.InterlockedAdd(4u * (kLedgerOutLeftMoment + edge), (uint)((float)part * heightCm + 0.5f));
                    }
                }
            }
        if (join > given) { // the rounding's rest into its centre cell
            InterlockedAdd(g_impactOut[mid], join - given);
            if (feeds) InterlockedAdd(g_sourceOut[mid], join - given);
        }
        if (reserved > 0u) InterlockedAdd(g_impactOut[mid], 0u - reserved);
    }
    g_ledgerAbsorb.InterlockedAdd(4u * kLedgerAbsorbed, join);
    if (!feeds) g_ledgerAbsorb.InterlockedAdd(4u * kLedgerJoinRunOff, join);
    if (join < nl) { // the rest stays a drop and joins on the next frames as it runs on
        d.volume = (float)(nl - join) / 1000.0f;
        g_drops[i] = d;
        return;
    }
    d.volume = 0.0f;
    d.flags = 0u;
    g_drops[i] = d;
    g_freeAppend.Append(i);
}

// ------------------------------------------------------------------ CSSheetEvents: once a frame, before the substeps
// The sweep of arm w's blade this frame: x where it starts, y where it ends (blade angles, rad), z 1 while the arm works. The
// game's blades take the sweep the tracker laid out (shaders/wiper.hlsl), the model's their angles (the field's and the drops' rule).
float3 BladeSweep(uint w) {
    float4 wb = C.wiperB[w];
    if (wb.w > 0.5f) {
        float4 sweep = g_wiperState[4 + w];
        wb.xyz = float3(sweep.x, sweep.y, g_wiperState[w].z * sweep.w);
    }
    return wb.xyz;
}

// Is glass point g under a blade's sweep this frame (common/sheet_wipe.hlsli WipeSweepHolds: the field's test, reaching kWipeBackCells
// back behind where the blade started the frame)? Then the arm (the first working one that sweeps it) and its distance from that arm's
// pivot (m).
bool WipedBy(float2 g, out uint arm, out float rad) {
    arm = 0u;
    rad = 0.0f;
    uint wipers = (uint)C.wiperC.x;
    float cellM = max(S.size.z, S.size.w);
    [loop] for (uint w = 0; w < wipers; ++w) {
        float4 wa = C.wiperA[w];
        float3 wb = BladeSweep(w);
        if (wb.z < 0.5f) continue;
        float r;
        if (WipeSweepHolds(g, wa.xy, wa.w, wa.z, C.wiperD[w].x, C.wiperP[w], wb.x, wb.y, cellM, C.view.y, r)) {
            arm = w;
            rad = r;
            return true;
        }
    }
    return false;
}

// Whether the glass box [lo, hi] (m) may hold a point some blade sweeps this frame (WipedBy): each working arm's sweep against the box
// (common/sheet_wipe.hlsli WipeSweepNear). The events pass skips the blades for a tile and its reach far from every sweep.
bool SweepNear(float2 lo, float2 hi) {
    uint wipers = (uint)C.wiperC.x;
    float cellM = max(S.size.z, S.size.w);
    [loop] for (uint w = 0; w < wipers; ++w) {
        float4 wa = C.wiperA[w];
        float3 wb = BladeSweep(w);
        if (wb.z < 0.5f) continue;
        if (WipeSweepNear(lo, hi, wa.xy, wa.w, wa.z, C.wiperD[w].x, C.wiperP[w], wb.x, wb.y, cellM, C.view.y)) return true;
    }
    return false;
}

// Where glass point g lies across the pane, from its near edge (0 .. 1; S.deposit.z the near side, 0: none).
float FromNear(float2 g) {
    float across = saturate(g.x / C.glass.x + 0.5f); // 0 left edge .. 1 right edge
    return S.deposit.z < 0.0f ? across : 1.0f - across;
}

// What the frame lays at glass point g (mm; common/sheet_deposit.hlsli): x the spray's flux with the pass's pattern - its mean over
// the glass is S.deposit.x dt once the sweep has crossed it -, y the slaps, z how much of the cell a slap covers (0..1: its
// turbidity), w a test deposit. Nothing above the glass's top edge (S.control.y): a lowered window's open part takes no water,
// as the host takes the rain's impacts there away.
float4 DepositAt(float2 g) {
    float4 laid = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (g.y > S.control.y) return laid;
    if (S.deposit.x > 0.0f) {
        // More on the near side, swept in from its edge, in the pass's streaks along the spray's way on the glass.
        float side = 1.0f, sweep = 1.0f;
        if (S.deposit.z != 0.0f) {
            float fromNear = FromNear(g);
            side = SpraySide(fromNear);
            sweep = SpraySweep(fromNear * C.glass.x, S.pattern.z, S.pattern.w);
        }
        laid.x = S.deposit.x * S.step.y * side * sweep * SprayUneven(g, S.pattern.xy, asuint(S.deposit.w));
    }
    // The slaps: boluses laid in one frame, flat with a rim and a torn edge.
    uint slaps = (uint)S.breakup.w;
    float cell = 0.5f * (S.size.z + S.size.w);
    [loop] for (uint k = 0; k < slaps && k < kSheetSlaps; ++k) {
        float4 a = S.slap[2u * k], b = S.slap[2u * k + 1u];
        float shape = SpraySlapShape(g, a.xy, b.xy, a.z, a.w, asuint(b.w), cell);
        laid.y += b.z * shape;
        laid.z = max(laid.z, min(shape, 1.0f));
    }
    // A test deposit (SimOverrides::sheetInject): a rectangle or an ellipse of the given depth, through the same path.
    if (S.inject2.z > 0.5f) {
        float2 lo = S.inject.xy, hi = S.inject.zw;
        float2 q = (g - 0.5f * (lo + hi)) / max(0.5f * (hi - lo), 1e-4f);
        bool inRect = all(g >= lo) && all(g <= hi);
        laid.w = (S.inject2.y > 0.5f ? dot(q, q) <= 1.0f : inRect) ? S.inject2.x : 0.0f;
    }
    return laid;
}

static const int kEventTile = 8;
static const int kEventSide = kEventTile + 2;     // the tile and the ring the isolation and the downslope tests read
static const float kShedSpeed = 0.3f;             // m/s: a shed head runs on as a drop at about a rivulet's speed
static const uint kEventSums = 11u;               // the ledger's sums per thread (gsEvSum)
static const int kEventBlocks = kEventTile / kSheetBlockCells; // blocks of loose water along a tile's side (2)
// The gathering (common/sheet_flux.hlsli, compact bodies and corner contacts) of a cell of the tile's ring reads the windows that
// hold a body one cell away from it, and such a window its cells two away: depths four cells around the tile, window flags two.
static const int kEventReach = 4;
static const int kEventRaw = kEventTile + 2 * kEventReach;   // 16
static const int kEventAnchors = kEventTile + 4;             // 12
groupshared float gsEvRaw[kEventRaw * kEventRaw];     // mm of the sheet and the drops' water, before the frame's deposit and the gathering
groupshared uint gsEvHolds[kEventAnchors * kEventAnchors]; // 1 where a cell's 3 x 3 window holds a whole compact body
groupshared float gsEvDepth[kEventSide * kEventSide]; // mm after the gathering: what the beads, the falls and the hand-over see
groupshared uint gsEvAnchor[kEventSide * kEventSide]; // 1 where the cell anchors a compact body (it beads it; it does not fall)
groupshared float4 gsEvLaid[kEventSide * kEventSide]; // what the frame's deposit laid (DepositAt: flux, slaps, slap cover, test; mm)
groupshared float4 gsHole[kEventSide * kEventSide];   // each cell's dewetting hole last frame (g_holeIn; 0 off the glass: none)
// The ledger, per thread: laid, to the film, beads, shed (mm), drops made, the spray's water laid on the near half (mm), the cell's
// depth after the pass (mm) and whether it is wet (the frame's state when no substep runs), the rain's film the drawn sheet took (mm),
// whether a hole covers the cell and whether one opened in it; then (not summed: the greatest) that depth again, for its tile
// (g_tileMaxEvents). What the blades took (nL) is summed whole, as their load gains it.
groupshared float gsEvSum[kEventSums + 1u][64];
groupshared uint gsWipedNl;
// Loose water (common/sheet_flux.hlsli SheetLooseWater), per thread: x its depth (mm), y, z times the cell's glass position (mm m),
// w 1 while the frame lays more than the fed flux on the cell. Per block: its sums (x depth, yz times position, w fed cells); then
// x the share of each cell's loose water its bead took (0: none), y 1 while its film-level water waits for a bead instead of going
// to the film, z 1 when the block beads on its own (else its water is the tile's pool's). The tile's pool (gsBlock[4]): the blocks
// that hold too little to bead alone, gathered.
groupshared float4 gsLoose[64];
groupshared float4 gsBlockSum[kEventBlocks * kEventBlocks];
groupshared float4 gsBlock[kEventBlocks * kEventBlocks + 1]; // (w: the share of each rim cell's water over the keep depth its rim bead took)
// A rim cell's water over kSheetRimKeep (x, mm; y, z times the cell's glass position, mm m), per thread; per block its sums.
groupshared float4 gsRim[64];
groupshared float4 gsRimSum[kEventBlocks * kEventBlocks];
// 1 when a dewetting hole covers a cell of the tile: the tile's blocks then count as fed only from kSheetDewetFedFlux on (5c), as the
// holes do - the rims' ridges bead while the mist of a pass's trail still lays, as the holes that made them grow.
groupshared uint gsDewetZone;
groupshared float gsRainPatch; // the rain film's patchiness at the tile's centre (7a)

// Depth before the gathering (mm) of a cell of the events tile, from its offset to the tile's first cell; whether its window holds a
// whole compact body.
float EvRaw(int lx, int ly) { return gsEvRaw[(lx + kEventReach) + (ly + kEventReach) * kEventRaw]; }
bool EvHolds(int lx, int ly) { return gsEvHolds[(lx + 2) + (ly + 2) * kEventAnchors] != 0u; }

// Does the 3 x 3 window of the cell (lx, ly) hold a whole compact body: the cell wet, every cell two away dry (off the glass counts
// as dry: a body by the frame is still one)? Then the body is exactly that window's wet cells, all within one of the cell.
bool HoldsBody(int2 origin, int lx, int ly) {
    float wetMm = kSheetWetDepth * 1000.0f;
    bool holds = EvRaw(lx, ly) >= wetMm && OnGlass(origin + int2(lx, ly));
    // (most cells of a sheet have wet cells two away: stop at the first)
    [loop] for (int k = 0; k < 16 && holds; ++k) {
        int2 o = k < 5 ? int2(k - 2, -2) : (k < 10 ? int2(k - 7, 2) : (k < 13 ? int2(-2, k - 11) : int2(2, k - 14)));
        holds = !(EvRaw(lx + o.x, ly + o.y) >= wetMm); // 0 off the glass
    }
    return holds;
}

// The anchor of the compact body a wet cell belongs to, as its offset from the cell, or (2, 2) for none: of the cells within one of
// it (itself too) whose window holds a whole body, the one that ranks highest. Every such window holds the same body and lies
// within one of each of its cells, so every cell of the body finds the same anchor.
int2 BodyAnchor(int2 origin, int lx, int ly) {
    float wetMm = kSheetWetDepth * 1000.0f;
    int2 best = int2(2, 2);
    float bestH = 0.0f;
    uint bestKey = 0u;
    if (EvRaw(lx, ly) >= wetMm) {
        [unroll] for (int b = -1; b <= 1; ++b)
            [unroll] for (int a = -1; a <= 1; ++a) {
                if (!EvHolds(lx + a, ly + b)) continue; // (bodies are rare: the key only for the windows that hold one)
                float hn = EvRaw(lx + a, ly + b);
                uint kn = SheetCellKey(origin.x + lx + a, origin.y + ly + b);
                if (best.x == 2 || SheetRanksAbove(hn, kn, bestH, bestKey)) {
                    best = int2(a, b);
                    bestH = hn;
                    bestKey = kn;
                }
            }
    }
    return best;
}

// The diagonal neighbour (its offset) a wet cell with no wet 4-neighbour gives its water to - the one that ranks highest of its wet
// diagonal neighbours, if that one ranks above the cell - or (0, 0).
int2 CornerTarget(int2 origin, int lx, int ly) {
    float wetMm = kSheetWetDepth * 1000.0f;
    int2 t = origin + int2(lx, ly);
    float h = EvRaw(lx, ly);
    int2 best = int2(0, 0);
    if (!(h >= wetMm) || !OnGlass(t)) return best;
    if (EvRaw(lx + 1, ly) >= wetMm || EvRaw(lx - 1, ly) >= wetMm || EvRaw(lx, ly + 1) >= wetMm || EvRaw(lx, ly - 1) >= wetMm) return best;
    float bestH = h;
    uint bestKey = SheetCellKey(t.x, t.y);
    [unroll] for (int i = 0; i < 4; ++i) {
        int2 o = int2((i & 1) != 0 ? 1 : -1, (i & 2) != 0 ? 1 : -1);
        float hn = EvRaw(lx + o.x, ly + o.y);
        uint kn = SheetCellKey(t.x + o.x, t.y + o.y);
        if (hn >= wetMm && SheetRanksAbove(hn, kn, bestH, bestKey)) {
            bestH = hn;
            bestKey = kn;
            best = o;
        }
    }
    return best;
}

// A cell's depth after the gathering (mm): an anchor takes its body's water; a wet cell of a body gives it all; otherwise the cell
// keeps its water unless it gives it at a corner, and takes what its diagonal neighbours give it there. A cell of a body never
// touches another body or a corner gift (two wet cells a corner apart belong to the same window), so the two rules do not meet.
// Every group computes this from the same depths for the cells it shares, so what one cell gives the other gets. isAnchor: the cell
// anchors a body.
float Gathered(int2 origin, int lx, int ly, bool bodies, out bool isAnchor) {
    float wetMm = kSheetWetDepth * 1000.0f;
    float h = EvRaw(lx, ly);
    int2 anchor = bodies ? BodyAnchor(origin, lx, ly) : int2(2, 2);
    isAnchor = anchor.x == 0 && anchor.y == 0;
    float kept = 0.0f;
    if (isAnchor) {
        [unroll] for (int b = -1; b <= 1; ++b)
            [unroll] for (int a = -1; a <= 1; ++a) {
                float hn = EvRaw(lx + a, ly + b);
                if (hn >= wetMm) kept += hn;
            }
    } else if (anchor.x == 2) {
        int2 mine = CornerTarget(origin, lx, ly);
        kept = (mine.x != 0 || mine.y != 0) ? 0.0f : h;
        [unroll] for (int i = 0; i < 4; ++i) {
            int2 o = int2((i & 1) != 0 ? 1 : -1, (i & 2) != 0 ? 1 : -1);
            int2 theirs = CornerTarget(origin, lx + o.x, ly + o.y);
            if (theirs.x == -o.x && theirs.y == -o.y) kept += EvRaw(lx + o.x, ly + o.y);
        }
    }
    return kept;
}

// Spawns the bead a tile cell (lt; t on the glass, g its glass point) makes of beadMm of its depth: anywhere in the cell (common/
// sheet_flux.hlsli SheetBeadSpot: no rows and columns where a region beads at once), or for the anchor of a compact body anywhere in a
// cell around where the body's water was, moving as it moved (the sheet's velocity, depth-weighted).
void AppendBead(int2 t, int2 lt, float2 g, bool anchorOfBody, float beadMm, float cellMm2, uint frameSeed) {
    float wetMm = kSheetWetDepth * 1000.0f;
    uint seed = rr_hash3((uint)t.x, (uint)t.y, frameSeed);
    float2 at = g, vel = float2(0.0f, 0.0f);
    if (anchorOfBody) {
        float sum = 0.0f;
        float2 p = float2(0.0f, 0.0f), v = float2(0.0f, 0.0f);
        [unroll] for (int b = -1; b <= 1; ++b)
            [unroll] for (int a = -1; a <= 1; ++a) {
                float hn = EvRaw(lt.x + a, lt.y + b);
                if (!(hn >= wetMm)) continue;
                int2 tn = t + int2(a, b);
                p += hn * CellToGlass(tn);
                v += hn * g_sheetIn.Load(int3(tn, 0)).yz;
                sum += hn;
            }
        at = p / sum;
        vel = v / sum;
    }
    SpawnRecord r = (SpawnRecord)0;
    r.pos = SheetBeadSpot(at, S.size.zw, rr_unorm(seed), rr_unorm(rr_hash(seed + 1u)));
    r.vel = vel;
    r.volume = beadMm * cellMm2; // mm x mm^2 = uL
    r.seed = rr_hash(seed + 2u);
    r.theta = kSheetMadeTheta; // the sheet's own (common/sheet_flux.hlsli SheetDropMayJoin)
    g_spawnOut.Append(r);
}

[numthreads(8, 8, 1)]
void CSSheetEvents(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    int2 origin = int2(gid.xy) * kEventTile;
    float dt = S.step.y;
    float mmPerNl = 1.0f / NlPerMm();
    bool flush = S.control.x > 0.5f;
    float cellArea = S.size.z * S.size.w; // m^2
    float cellMm2 = cellArea * 1e6f;
    float dropMaxMm = C.drop1.y / cellMm2; // mm: the largest drop CSSpawn makes (uL) over the cell; more stays in the sheet
    uint frameSeed = asuint(S.events.y);
    uint budget = (uint)S.events.x;
    uint spare = (uint)S.events.w;
    // Each block's loose water beads into one drop while the budget lasts (5c); with no budget no block beads and none holds its
    // water. When the solver stops, each block's sheet water beads at once (5e) while the budget - with none, the spare - lasts.
    const uint blockBudget = flush && budget == 0u ? spare : budget;
    const bool blockBeads = blockBudget > 0u;
    // The gathering of compact bodies and corner contacts (common/sheet_flux.hlsli), on the sheet and the drops' water before this
    // frame's deposit, which every group reads alike (the deposit is computed for the tile and its ring only): not when the solver
    // stops; compact bodies only while a drop may be made (they gather to bead) and not while a pass lays more than the fed flux on
    // average (the body is still growing; the mist a pass trails, under 2 um/s, does not hold them). Uniform branches.
    const bool laying = S.deposit.x > kSheetFedFlux * 1000.0f || S.breakup.w >= 1.0f || S.inject2.z > 0.5f;
    // The rain's film that falls on the drawn sheet stays in it while water is laid on it, else runs off with it (7a; as a joined drop's).
    const bool feeds = SheetJoinFeeds(S.deposit.x, S.breakup.w >= 1.0f || S.inject2.z > 0.5f);
    const bool gather = !flush && S.control.z > 0.5f; // about kSheetGatherHz times a second (RunSheet)
    const bool bodies = gather && !laying && (budget > 0u || spare > 0u);
    // 1. The deposit and 2. the water of the drops that joined: the sheet and the drops' water four cells around the tile, the deposit
    // over the tile and its ring (a cell is not isolated if a neighbour just got wet). The ring's cells belong to other groups, which
    // compute the same values for them.
    // (a frame that does not gather reads the tile and its ring only)
    // 8, first of all. Under a blade's sweep the water goes into the blade's load (common/sheet_wipe.hlsli) before any rule of this
    // pass moves it: the bin of its arm at its radius gains in whole nanolitres what the cell loses, down to the trail film. Swept after
    // the beads, sheds and falls, the bow wave's riding water - laid from the source this frame ahead of last frame's blade, inside this
    // frame's sweep - was shed and beaded into drops of up to 120 uL that the blade had already passed: big drops left in the glass it
    // had just wiped (rain_lab spray_truck_80_wipers fast, High 60 Hz: 363 such drops, 11.4 mL, in 20 shots; the review's F1). Every
    // group sweeps the cells it loads alike (the same depth, the same hash of cell and frame), so the gathering reads the same depths
    // everywhere; only the tile's own cells add theirs to the load. The film the rubber itself leaves is the film field's (shaders/
    // fields.hlsl): kept in the sheet over the trail film as well, it was loose water that beaded by blocks into a lattice of drops on
    // the wiped glass (the review's F2). The frame's deposit lands after the sweep: what falls behind the blade this frame stays.
    if (gi == 0u) {
        gsWipedNl = 0u;
        gsDewetZone = 0u; // (set in 4b, read in 5c: barriers lie between)
        // The rain film's patchiness over the tile (7a; common/rain_film.hlsli: its patches are some 14 cm across, the tile 4 cm)
        gsRainPatch = RainFilmPatch(CellToGlass(origin + int2(kEventTile / 2, kEventTile / 2)), C.glass.w);
    }
    // (the same for every thread of the group: the cells it loads, a half cell beyond their centres)
    const int reachCells = gather ? kEventReach : 1;
    float2 loadA = CellToGlass(origin - int2(reachCells, reachCells)), loadB = CellToGlass(origin + int2(kEventTile - 1 + reachCells, kEventTile - 1 + reachCells));
    float2 halfCell = 0.5f * S.size.zw;
    const bool sweeping = !flush && C.wiperC.x > 0.5f && SweepNear(min(loadA, loadB) - halfCell, max(loadA, loadB) + halfCell);
    const float keepMm = kSheetTrailDepth * 1000.0f;
    uint wipedHere = 0u; // nL this thread's tile cells gave the blades' load
    const uint loads = gather ? (uint)(kEventRaw * kEventRaw) : (uint)(kEventSide * kEventSide);
    [loop] for (uint k = gi; k < loads; k += 64u) {
        int lx = gather ? (int)(k % (uint)kEventRaw) - kEventReach : (int)(k % (uint)kEventSide) - 1;
        int ly = gather ? (int)(k / (uint)kEventRaw) - kEventReach : (int)(k / (uint)kEventSide) - 1;
        int2 tk = origin + int2(lx, ly);
        bool inner = lx >= -1 && ly >= -1 && lx <= kEventTile && ly <= kEventTile;
        float h = 0.0f;
        float4 laid = float4(0.0f, 0.0f, 0.0f, 0.0f);
        if (OnGlass(tk)) {
            float2 gk = CellToGlass(tk);
            if (inner) laid = DepositAt(gk);
            h = max(g_sheetIn.Load(int3(tk, 0)).x, 0.0f) + (float)g_source.Load(int3(tk, 0)) * mmPerNl;
            uint wipeArm;
            float wipeRad;
            if (sweeping && h > keepMm && WipedBy(gk, wipeArm, wipeRad)) {
                uint nl = WipeTakeNl((h - keepMm) * NlPerMm(), rr_unorm(rr_hash3((uint)tk.x, (uint)tk.y, frameSeed ^ 0x3C6EF372u)));
                if (nl > 0u) {
                    h -= (float)nl * mmPerNl; // (at most a nanolitre past the excess: stays near the trail film, never under 0)
                    if (lx >= 0 && ly >= 0 && lx < kEventTile && ly < kEventTile) {
                        float4 wa = C.wiperA[wipeArm];
                        g_wipeLoad.InterlockedAdd(4u * (wipeArm * kWipeLoadBins + WipeLoadBin(wipeRad, wa.w, wa.z)), nl);
                        wipedHere += nl;
                    }
                }
            }
        }
        gsEvRaw[(lx + kEventReach) + (ly + kEventReach) * kEventRaw] = h;
        if (inner) {
            gsEvLaid[(lx + 1) + (ly + 1) * kEventSide] = laid;
            gsHole[(lx + 1) + (ly + 1) * kEventSide] = OnGlass(tk) && !flush ? g_holeIn.Load(int3(tk, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (wipedHere > 0u) InterlockedAdd(gsWipedNl, wipedHere); // (read after the barriers below)
    // 2b. The gathering, over the tile and its ring; then the deposit on top.
    if (bodies) {
        [loop] for (uint ka = gi; ka < (uint)(kEventAnchors * kEventAnchors); ka += 64u)
            gsEvHolds[ka] = HoldsBody(origin, (int)(ka % (uint)kEventAnchors) - 2, (int)(ka / (uint)kEventAnchors) - 2) ? 1u : 0u;
        GroupMemoryBarrierWithGroupSync();
    }
    [loop] for (uint kd = gi; kd < (uint)(kEventSide * kEventSide); kd += 64u) {
        int dx = (int)(kd % (uint)kEventSide) - 1, dy = (int)(kd / (uint)kEventSide) - 1;
        float4 laid = gsEvLaid[kd];
        bool anchorHere = false;
        gsEvDepth[kd] = (gather ? Gathered(origin, dx, dy, bodies, anchorHere) : EvRaw(dx, dy)) + laid.x + laid.y + laid.w;
        gsEvAnchor[kd] = anchorHere ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    int2 t = origin + int2(gtid.xy);
    bool on = OnGlass(t);
    int c = (int)gtid.x + 1 + ((int)gtid.y + 1) * kEventSide;
    float hMm = 0.0f, loose = 0.0f;
    bool waitsForBlock = false, beadAnchor = false; // a lone cell too small to bead alone while the blocks bead; it anchors a body
    float4 laid = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 g = float2(0.0f, 0.0f), airShear = float2(0.0f, 0.0f);
    float laidMm = 0.0f, filmMm = 0.0f, beadMm = 0.0f, shedMm = 0.0f, made = 0.0f, nearMm = 0.0f;
    float outMm = 0.0f; // the depth the pass leaves (mm), for the tile's greatest
    if (on) {
        hMm = gsEvDepth[c];
        laid = gsEvLaid[c];
        laidMm = laid.x + laid.y + laid.w;
        g = CellToGlass(t);
        if (S.deposit.z != 0.0f && FromNear(g) < 0.5f) nearMm = laid.x + laid.y;
        // The air's shear on the water here (Pa; before the waves' gain), from its speed outside the boundary layer (C_f is a wall
        // friction on the outer flow): what the substeps read (4.) and a head's supply (6c).
        DropForceParams fp = LoadForces();
        airShear = SheetAirShear(AirVelocityAt(g, fp) / max(fp.blFactor, 0.05f));
    }
    // 4b. The cell's dewetting hole (common/sheet_flux.hlsli SheetHole), on its depth after the gathering and the deposit: of the holes its
    // neighbours and it held last frame, the one whose front lies farthest past its centre, or one a raindrop's strike or a defect opens in
    // it, the front advanced at the dewetting speed. A covered cell pushes its water out in the substeps (g_cell.w) and takes no rain (7a:
    // the film under it does).
    SheetHole hole = (SheetHole)0;
    bool covered = false, holeRidge = false, rimCell = false, dewetFed = false;
    float nucleated = 0.0f, rainMm = 0.0f, rimMm = 0.0f;
    float2 pin = float2(0.0f, 0.0f);
    uint impactRaw = 0u;
    if (on) {
        pin = UnpackPin(g_pin.Load(int3(t, 0)));
        impactRaw = g_impact.Load(int3(t, 0));
    }
    if (on && !flush) {
        float wetMm = kSheetWetDepth * 1000.0f;
        float h = gsEvDepth[c] * 1e-3f;
        bool fed = laidMm * 1e-3f > kSheetDewetFedFlux * dt;
        // A line between dry or covered glass along an axis (where two rims met, a rivulet one cell wide): no front enters it. Where a
        // hole lies on one side of it, it is the rims' ridge: loose water, which its block beads (5b).
        bool dryE = false, dryW = false, dryN = false, dryS = false, holeE = false, holeW = false, holeN = false, holeS = false;
        [unroll] for (int k = 0; k < 4; ++k) {
            int2 o = k == 0 ? int2(1, 0) : (k == 1 ? int2(-1, 0) : (k == 2 ? int2(0, -1) : int2(0, 1)));
            int cn = c + o.x + o.y * kEventSide;
            bool inHole = SheetHoleCovers(SheetHoleOf(gsHole[cn]), CellToGlass(t + o));
            bool d = gsEvDepth[cn] < wetMm || inHole;
            if (k == 0) { dryE = d; holeE = inHole; }
            else if (k == 1) { dryW = d; holeW = inHole; }
            else if (k == 2) { dryN = d; holeN = inHole; }
            else { dryS = d; holeS = inHole; }
        }
        bool ridge = (dryE && dryW) || (dryN && dryS);
        holeRidge = h >= kSheetWetDepth && ((dryE && dryW && (holeE || holeW)) || (dryN && dryS && (holeN || holeS)));
        bool eligible;
        float score;
        float cellM = max(S.size.z, S.size.w);
        SheetHole kept = SheetHoleBegin(SheetHoleOf(gsHole[c]), g, h, fed, ridge, cellM, dt, eligible, score);
        SheetHole best = kept;
        bool nucleate = false;
        float2 nucleus = g;
        [branch] if (eligible) {
            // (most cells have no hole near: their offers are skipped whole)
            float nearHoles = 0.0f;
            [unroll] for (int b = -1; b <= 1; ++b)
                [unroll] for (int a = -1; a <= 1; ++a) nearHoles = max(nearHoles, gsHole[c + a + b * kEventSide].z);
            [branch] if (nearHoles > 0.0f) {
                [unroll] for (int b2 = -1; b2 <= 1; ++b2)
                    [unroll] for (int a2 = -1; a2 <= 1; ++a2)
                        if (a2 != 0 || b2 != 0)
                            SheetHoleOffer(best, score, kept, SheetHoleOf(gsHole[c + a2 + b2 * kEventSide]), CellToGlass(t + int2(a2, b2)), g, 0.5f * cellM);
            }
            // A raindrop's strike (kSheetStrikeBit, CSSheetAbsorb) or a defect of the glass opens a hole where none covers the cell yet,
            // with the odds on the film it struck: the sheet before this frame's water (a joined drop's own water is no film it struck).
            [branch] if (!SheetHoleCovers(best, g)) {
                uint hs = rr_hash3((uint)t.x, (uint)t.y, frameSeed ^ 0x1B873593u);
                float struck = max(g_sheetIn.Load(int3(t, 0)).x, 0.0f) * 1e-3f;
                float odds = SheetStrikeOdds(struck);
                [branch] if (odds > 0.0f) {
                    nucleate = ((impactRaw & kSheetStrikeBit) != 0u && rr_unorm(hs) < odds) ||
                               rr_unorm(rr_hash(hs + 1u)) < SheetDefectOdds(1.5f * pin.y, struck, cellArea, dt);
                    nucleus = g + (float2(rr_unorm(rr_hash(hs + 2u)), rr_unorm(rr_hash(hs + 3u))) - 0.5f) * 0.8f * S.size.zw;
                }
            }
        }
        hole = SheetHoleEnd(best, score, g, eligible, nucleate, nucleus, SheetDewetSpeed(C.force4.x) * dt);
        covered = SheetHoleCovers(hole, g);
        nucleated = nucleate && hole.c.x == nucleus.x && hole.c.y == nucleus.y ? 1.0f : 0.0f;
        if (covered) gsDewetZone = 1u; // (every writer writes 1)
        // A rim cell: beside a covered one, not covered itself, not fed (5f gathers its water over kSheetRimKeep into its block's rim bead).
        rimCell = !covered && !fed && (holeE || holeW || holeN || holeS);
        dewetFed = fed;
    }
    GroupMemoryBarrierWithGroupSync(); // (gsDewetZone, for 5f)
    if (on && !flush) {
        float wetMm = kSheetWetDepth * 1000.0f;
        bool isolated = true; // no wet cell among the 8 neighbours (one off the glass is dry)
        [unroll] for (int b = -1; b <= 1; ++b)
            [unroll] for (int a = -1; a <= 1; ++a)
                if ((a != 0 || b != 0) && gsEvDepth[c + a + b * kEventSide] >= wetMm) isolated = false;
        // The 4 neighbours as the retraction takes them: one off the glass is wet (the frame holds the line).
        bool wetE = gsEvDepth[c + 1] >= wetMm || !OnGlass(t + int2(1, 0));
        bool wetW = gsEvDepth[c - 1] >= wetMm || !OnGlass(t - int2(1, 0));
        bool wetN = gsEvDepth[c - kEventSide] >= wetMm || !OnGlass(t - int2(0, 1));
        bool wetS = gsEvDepth[c + kEventSide] >= wetMm || !OnGlass(t + int2(0, 1));
        float2 gt = GravityAlong();
        bool alongY = abs(gt.y) >= abs(gt.x);
        int2 down = alongY ? int2(0, gt.y < 0.0f ? 1 : -1) : int2(gt.x > 0.0f ? 1 : -1, 0); // downslope texture step
        bool slope = dot(gt, gt) > 1e-6f;
        float deep = S.breakup.y * 1000.0f, keepHead = S.breakup.z * 1000.0f;
        bool canShed = S.breakup.y > 0.0f && slope;
        // (the anchor of a compact body waits for the spare instead: it gathered to bead, and falling would split it again)
        bool isAnchor = gsEvAnchor[c] != 0u;
        bool falls = budget == 0u && canShed && OnGlass(t + down) && hMm > deep && !isAnchor;
        if (budget == 0u && canShed) {
            // 6b. No drop may be made this frame (the pane's drops fill most of its capacity): water deeper than a head holds falls
            // downslope instead, SheetFallShare of its excess over what a head keeps - the same speed at any frame rate. The upslope
            // neighbour's share comes in by the same rule, computed here from the same values its own group uses, so the water is
            // kept.
            float share = SheetFallShare(dt, alongY ? S.size.w : S.size.z);
            float give = falls ? (hMm - keepHead) * share : 0.0f;
            float hUp = gsEvDepth[c - down.x - down.y * kEventSide];
            bool upWaits = gsEvAnchor[c - down.x - down.y * kEventSide] != 0u;
            float take = hUp > deep && !upWaits ? (hUp - keepHead) * share : 0.0f; // its downslope cell is this one, on the glass
            hMm = hMm - give + take;
        }
        float beadVol = SheetBeadVolume(hMm * 1e-3f, isolated, cellArea);
        // (while the blocks bead, a lone cell too small for a block's bead joins its block's loose water instead: corner gathering
        // makes many such cells of a light pass's dithered film, one drop each was 3 times the control's drops at pass + 3 s)
        waitsForBlock = blockBeads && !falls && beadVol > 0.0f && beadVol < kSheetBlockBead;
        beadAnchor = isAnchor;
        if (!falls && beadVol > 0.0f && !waitsForBlock) {
            // 5. An isolated wet cell becomes a drop (a bead) and keeps the trail film, while this frame's budget lasts - or, with no
            // budget, a few of the spare (an isolated cell is a drop already, and nothing else would move it). An isolated cell takes
            // nothing by the fall rule (it has no wet upslope neighbour), and one that gives by it does not bead. The anchor of a
            // compact body beads where the body's water was, moving as the body's water moved (AppendBead).
            uint idx;
            g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
            if (idx < (budget > 0u ? budget : spare)) {
                beadMm = min(hMm - kSheetTrailDepth * 1000.0f, dropMaxMm);
                AppendBead(t, int2(gtid.xy), g, isAnchor, beadMm, cellMm2, frameSeed);
                hMm -= beadMm;
                made = 1.0f;
            }
        } else if (budget > 0u && canShed && hMm > deep && OnGlass(t + down)) {
            // 6. Water deeper than a head holds (kSheetShedDepth, from the host) sheds the excess as a drop at its downslope edge
            // (along g_t): a thick head runs better as a particle than as sheet. Not only over dry glass: where the air drives thin
            // water up the glass and deep water drains down slowly (its mobility cap), the two pile up where they meet. Not at the
            // glass's edge, where the water leaves anyway.
            uint idx;
            g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
            if (idx < budget) {
                shedMm = min(hMm - keepHead, dropMaxMm);
                uint seed = rr_hash3((uint)t.x, (uint)t.y, frameSeed ^ 0x5bd1e995u);
                SpawnRecord r = (SpawnRecord)0;
                // (anywhere across the cell and in its downslope half: common/sheet_flux.hlsli SheetShedSpot)
                r.pos = SheetShedSpot(g, S.size.zw, float2((float)down.x, (float)-down.y), rr_unorm(seed), rr_unorm(rr_hash(seed + 1u)));
                r.vel = normalize(gt) * kShedSpeed;
                r.volume = shedMm * cellMm2;
                r.seed = rr_hash(seed + 2u);
                r.theta = kSheetMadeTheta;
                g_spawnOut.Append(r);
                hMm -= shedMm;
                made = 1.0f;
            }
        } else if (gather && slope && !falls && hMm >= kSheetPuddleDepth * 1000.0f && OnGlass(t + down) &&
                   gsEvDepth[c + down.x + down.y * kEventSide] < wetMm && (alongY ? !wetE && !wetW : !wetN && !wetS)) {
            // 6c. A head one cell wide that its trail no longer feeds runs off as a drop, at its downslope edge (common/sheet_flux.hlsli
            // SheetHeadStarves): the supply is the kinematic flux of the upslope cell's depth toward it, with the air's shear on that
            // water (its waves' gain) and the spray's. With no budget, a few of the spare, as a bead: nothing else moves it. On the
            // frames that gather (a head starves over seconds).
            float hUp = gsEvDepth[c - down.x - down.y * kEventSide] * 1e-3f;
            float2 axis = alongY ? float2(0.0f, gt.y < 0.0f ? -1.0f : 1.0f) : float2(gt.x > 0.0f ? 1.0f : -1.0f, 0.0f);
            float2 tauUp = airShear * (1.0f + S.flow.y * smoothstep(0.05e-3f, 0.3e-3f, hUp)) + S.flow.zw;
            SheetFace toward = SheetFaceCoeffs(dot(tauUp, axis), dot(gt, axis), kSheetMobilityCap, kSheetSpeedCap);
            float qIn = hUp >= kSheetWetDepth ? SheetQ(hUp, toward) : 0.0f;
            // (beside a dewetting hole the head is what its rim left: it runs off at once, as the rim's other beads, 5f)
            if (rimCell || SheetHeadStarves(hMm * 1e-3f, true, true, qIn, alongY ? S.size.w : S.size.z)) {
                uint idx;
                g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
                if (idx < (budget > 0u ? budget : spare)) {
                    shedMm = min(hMm - kSheetTrailDepth * 1000.0f, dropMaxMm);
                    uint seed = rr_hash3((uint)t.x, (uint)t.y, frameSeed ^ 0x68E31DA4u);
                    SpawnRecord r = (SpawnRecord)0;
                    r.pos = SheetShedSpot(g, S.size.zw, float2((float)down.x, (float)-down.y), rr_unorm(seed), rr_unorm(rr_hash(seed + 1u)));
                    r.vel = normalize(gt) * kShedSpeed;
                    r.volume = shedMm * cellMm2;
                    r.seed = rr_hash(seed + 2u);
                    r.theta = kSheetMadeTheta;
                    g_spawnOut.Append(r);
                    hMm -= shedMm;
                    made = 1.0f;
                }
            }
        }
        // 5b. Its loose water for the block's bead (film-level water; a thin line across the slope that no face moves).
        loose = waitsForBlock ? hMm : SheetLooseWater(hMm * 1e-3f, wetE, wetW, wetN, wetS, isolated, alongY) * 1000.0f;
        // 5f. For its block's rim bead (common/sheet_flux.hlsli kSheetRimBead): a rim cell's water over kSheetRimKeep, and the ridge two
        // dewetting holes' rims left where they met - all of it over the trail film, whatever its depth and way: a rim breaks into drops.
        // So does a cell over the mobility cap in a tile a hole has opened in (and no hole covers, nothing feeds): the rims of holes on
        // several sides heap into the patches between them, which stood up to 1.5 mm deep - inside the patch, away from any hole (rain_lab
        // spray_truck_80, the fix4a step). (While any such heap or the runners it sends down stand over the cap, the step rule's rate is
        // saturated for the whole glass: 7 substeps a frame at 60 Hz for some 2 s of a heavy pass's dewetting, against 5 for fix3b's sheet.)
        bool heaped = gsDewetZone != 0u && !covered && !dewetFed && hMm > kSheetMobilityCap * 1000.0f;
        if (holeRidge && !falls) {
            rimMm = max(hMm - kSheetTrailDepth * 1000.0f, 0.0f);
            loose = 0.0f;
        } else {
            rimMm = (rimCell || heaped) && !(loose > 0.0f) ? max(hMm - kSheetRimKeep * 1000.0f, 0.0f) : 0.0f;
        }
    } else if (on) {
        // 5e. The solver stops (a still residue, or its time is up): what is left as sheet water - lines held across the slope, heads,
        // the patches the gates hold - is its block's loose water and beads at once (5c), as a thin rivulet breaks into a string of
        // drops; film-level water and the trail films go to the film (7). Handed to the film whole, a light pass's residue (2.8 mL on
        // 1,928 cells, heads up to 0.9 mm) became thick, milky film in one frame, in bars a cell wide, which beaded a burst of 670 drops
        // in 0.1 s (rain_lab spray_truck_light_30; the review's R2V4). What no bead takes (the budget, a block under kSheetBlockBead)
        // still goes to the film.
        loose = hMm >= kSheetWetDepth * 1000.0f ? hMm - kSheetTrailDepth * 1000.0f : 0.0f;
    }
    // With no budget (and when the solver stops, no spare either) no block beads and none holds its water: the block work is skipped
    // (the branch is uniform over the dispatch: the barriers inside are reached by every thread or none).
    const uint blocks = (uint)(kEventBlocks * kEventBlocks);
    if (blockBeads) {
        gsLoose[gi] = float4(loose, loose * g, laidMm);
        gsRim[gi] = float4(rimMm, rimMm * g, 0.0f);
        GroupMemoryBarrierWithGroupSync();
        if (gi < blocks) {
            // (w: whether a cell of the block is fed - laid faster than the fed flux, kSheetDewetFedFlux in a tile with a dewetting hole)
            float fedMm = (gsDewetZone != 0u ? kSheetDewetFedFlux : kSheetFedFlux) * 1000.0f * dt;
            int2 bk = int2(gi % (uint)kEventBlocks, gi / (uint)kEventBlocks);
            float4 s = float4(0.0f, 0.0f, 0.0f, 0.0f), rim = float4(0.0f, 0.0f, 0.0f, 0.0f);
            [unroll] for (int j = 0; j < kSheetBlockCells; ++j)
                [unroll] for (int i = 0; i < kSheetBlockCells; ++i) {
                    uint k = (bk.x * kSheetBlockCells + i) + (bk.y * kSheetBlockCells + j) * kEventTile;
                    float4 v = gsLoose[k];
                    s += float4(v.xyz, v.w > fedMm ? 1.0f : 0.0f);
                    rim += gsRim[k];
                }
            gsBlockSum[gi] = s;
            gsRimSum[gi] = rim;
        }
        GroupMemoryBarrierWithGroupSync();
        if (gi <= blocks) {
            // 5c. One thread a block, and one for the tile's pool of the blocks too thin to bead alone (a light pass's far side:
            // about 1 uL a block): once no block of the tile is fed any more and the block (or the pool) holds enough loose water,
            // it beads at kSheetDewetRate into one drop at the water's centre (and a cell and a half either way: the blocks' grid
            // must not show), while the budget lasts. Until then, and while any of the tile is fed, the film-level water waits for a
            // bead rather than going to the film, whose 4 x 4-texel nucleation made a drop every 9 mm of a light pass's film: tens
            // of thousands. When the solver stops, every block (and pool) that holds enough beads at once (5e).
            float sum = 0.0f, fed = 0.0f;
            float2 at = float2(0.0f, 0.0f);
            float own = 0.0f;
            int2 cellOf = origin;
            [unroll] for (uint b = 0; b < blocks; ++b) {
                float4 v = gsBlockSum[b];
                fed += v.w;
                bool alone = v.x * cellMm2 >= kSheetBlockBead * 1e9f;
                if (gi < blocks ? b == gi : !alone) {
                    sum += v.x;
                    at += v.yz;
                }
                if (b == gi) own = alone ? 1.0f : 0.0f;
            }
            if (gi < blocks) cellOf += int2(gi % (uint)kEventBlocks, gi / (uint)kEventBlocks) * kSheetBlockCells;
            float volUl = sum * cellMm2;
            float took = 0.0f, hold = 0.0f;
            if (fed > 0.5f || volUl >= kSheetBlockBead * 1e9f) {
                hold = 1.0f;
                uint seed = rr_hash3((uint)cellOf.x, (uint)cellOf.y, frameSeed ^ (gi < blocks ? 0x2C1B3C6Du : 0x7F4A7C15u));
                if (fed < 0.5f && volUl >= kSheetBlockBead * 1e9f && (gi == blocks || own > 0.5f) && (flush || rr_unorm(seed) < SheetDewetOdds(dt))) {
                    uint idx;
                    g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
                    if (idx < blockBudget) {
                        took = min(1.0f, C.drop1.y / volUl);
                        SpawnRecord r = (SpawnRecord)0;
                        r.pos = at / sum + (float2(rr_unorm(rr_hash(seed + 1u)), rr_unorm(rr_hash(seed + 2u))) - 0.5f) * 3.0f * S.size.zw;
                        r.volume = volUl * took;
                        r.seed = rr_hash(seed + 3u);
                        r.theta = kSheetMadeTheta;
                        g_spawnOut.Append(r);
                        made += 1.0f;
                    }
                }
            }
            // 5f. The block's rim bead: once its rim cells hold kSheetRimBead over the keep depth, one drop at that water's centre (half a
            // cell either way), while the budget lasts - whatever its tile is fed with (rim cells lie beside holes, which only open where it
            // is not).
            float tookRim = 0.0f;
            if (gi < blocks) {
                float4 rim = gsRimSum[gi];
                float rimUl = rim.x * cellMm2;
                if (rimUl >= kSheetRimBead * 1e9f) {
                    uint idx;
                    g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
                    if (idx < blockBudget) {
                        uint seed = rr_hash3((uint)cellOf.x, (uint)cellOf.y, frameSeed ^ 0x4F1BBCDCu);
                        tookRim = min(1.0f, C.drop1.y / rimUl);
                        SpawnRecord r = (SpawnRecord)0;
                        r.pos = rim.yz / rim.x + (float2(rr_unorm(rr_hash(seed + 1u)), rr_unorm(rr_hash(seed + 2u))) - 0.5f) * S.size.zw;
                        r.volume = rimUl * tookRim;
                        r.seed = rr_hash(seed + 3u);
                        r.theta = kSheetMadeTheta;
                        g_spawnOut.Append(r);
                        made += 1.0f;
                    }
                }
            }
            gsBlock[gi] = float4(took, hold, own, tookRim);
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (on) {
        float4 block = float4(0.0f, 0.0f, 1.0f, 0.0f); // no bead took any of it, nothing waits
        if (blockBeads) {
            block = gsBlock[gtid.x / (uint)kSheetBlockCells + (gtid.y / (uint)kSheetBlockCells) * (uint)kEventBlocks];
            if (block.z < 0.5f) block.xy = gsBlock[blocks].xy; // a block too thin alone: the tile's pool takes its water
        }
        float give = loose * block.x + rimMm * block.w; // (block.w: its rim bead's share, 5f)
        beadMm += give;
        hMm -= give;
        if (waitsForBlock && !(block.x > 0.0f) && !(block.y > 0.5f)) {
            // 5d. Its block neither beads nor waits (too little loose water, nothing fed): the lone cell beads on its own after all.
            uint idx;
            g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
            if (idx < budget) {
                float alone = min(hMm - kSheetTrailDepth * 1000.0f, dropMaxMm);
                AppendBead(t, int2(gtid.xy), g, beadAnchor, alone, cellMm2, frameSeed);
                beadMm += alone;
                hMm -= alone;
                made += 1.0f;
            }
        }
        // 7a. The rain's film that falls on the drawn sheet (kSheetJoinDepth or more here, no hole) joins it, as the rain's drops do
        // (common/rain_film.hlsli: the film adds none over this cell this frame and beads no drop in a block that touches it): into the
        // sheet while water is laid on it, else it runs off with the sheet at once (booked as absorbed, and as run-off: ledger words 5,
        // 35 and 32, as a joined drop's). Its patchiness is the film's at the tile's centre (its patches are some 14 cm across).
        bool takesRain = !flush && !covered && hMm >= kSheetJoinDepth * 1000.0f;
        if (takesRain) {
            rainMm = C.field0.w * dt * gsRainPatch * (1.0f - C.field1.z) * 1e-3f;
            if (feeds) hMm += rainMm;
        }
        // 7. Film-level water (under the wet depth, whatever its neighbours) goes to the water film: the next field update adds
        // sheetHand over the cell's r x r texels. The retraction in the substeps has already pulled into the sheet what it can. Not
        // while its block waits to bead. All that is left when the solver stops (5e beaded the sheet water it could): the film takes
        // it as it is (it flows, beads and dries there), booked - the sheet is then empty. (A cell that took the rain holds the wet
        // depth: it hands nothing over, and its texel says kSheetHandRain instead.)
        float before = hMm;
        if (flush) hMm = 0.0f;
        else if (!(block.y > 0.5f && hMm < kSheetWetDepth * 1000.0f)) hMm = before - SheetHandOver(before * 1e-3f, dt) * 1000.0f;
        filmMm = before - hMm;
        g_handOut[t] = takesRain ? kSheetHandRain : filmMm;
        // (8. the blades' sweep came first, on the loaded depths)
        // 3. Turbidity: the air impacts entrain, gone within a few tenths of a second (common/sheet_deposit.hlsli SprayTurbidity): the
        // splash's share of the flux laid, the slaps' water, the drops that joined this frame and the rain's film that fell on the drawn
        // sheet as striking drops (S.limits.w of it) churn the water; the mist, a test's deposit and the strip off the windshield's edge
        // (S.inject) lay water without an impact.
        float4 was = g_sheetIn.Load(int3(t, 0));
        float impactUm = (laid.x * S.deposit.y + laid.y + (float)(impactRaw & ~kSheetStrikeBit) * mmPerNl + rainMm * S.limits.w) * 1000.0f;
        float turb = flush ? 0.0f : SprayTurbidity(was.w, impactUm, laid.z, dt);
        g_sheetOut[t] = flush ? float4(0.0f, 0.0f, 0.0f, 0.0f) : float4(hMm, was.yz, turb);
        outMm = flush ? 0.0f : hMm;
        // 4. What the substeps read: the air's shear on the water, the front resistance of the glass here (prewet by the film) and
        // the dirt - or, where a hole covers the cell, the way out from its nucleus (common/sheet_flux.hlsli SheetHolePack). And the
        // cell's hole for the next frame (none when the solver stops).
        float filmUm = max(g_field.SampleLevel(g_linearClamp, (float2(t) + 0.5f) / S.size.xy, 0).x, 0.0f);
        float resist = SheetFrontResistance(C.force4.x, C.force4.z * (0.7f + 0.6f * pin.x), 0.0f, filmUm * 1e-6f);
        g_cellOut[t] = float4(airShear, resist, covered ? SheetHolePack(g, hole.c) : 1.5f * pin.y);
        g_holeOut[t] = SheetHoleTexel(hole);
    }

    // The ledger: the group's sums in nL (two levels of eight), one atomic per word.
    gsEvSum[0][gi] = laidMm;
    gsEvSum[1][gi] = filmMm;
    gsEvSum[2][gi] = beadMm;
    gsEvSum[3][gi] = shedMm;
    gsEvSum[4][gi] = made;
    gsEvSum[5][gi] = nearMm;
    gsEvSum[6][gi] = outMm;
    gsEvSum[7][gi] = outMm >= kSheetWetDepth * 1000.0f ? 1.0f : 0.0f;
    gsEvSum[8][gi] = rainMm;
    gsEvSum[9][gi] = covered ? 1.0f : 0.0f;
    gsEvSum[10][gi] = nucleated;
    gsEvSum[kEventSums][gi] = outMm;
    GroupMemoryBarrierWithGroupSync();
    if (gi < 8u) {
        [unroll] for (uint q = 0; q < kEventSums; ++q) {
            float s = 0.0f;
            [unroll] for (uint j = 0; j < 8u; ++j) s += gsEvSum[q][gi * 8u + j];
            gsEvSum[q][gi * 8u] = s;
        }
        float deepest = 0.0f;
        [unroll] for (uint jd = 0; jd < 8u; ++jd) deepest = max(deepest, gsEvSum[kEventSums][gi * 8u + jd]);
        gsEvSum[kEventSums][gi * 8u] = deepest;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u) {
        float sum[kEventSums];
        [unroll] for (uint q = 0; q < kEventSums; ++q) {
            sum[q] = 0.0f;
            [unroll] for (uint j = 0; j < 8u; ++j) sum[q] += gsEvSum[q][j * 8u];
        }
        // The tile's greatest depth (its four groups each give theirs): what CSSheetTiles reads, and the resolve where no substep runs.
        float deepest = 0.0f;
        [unroll] for (uint jd = 0; jd < 8u; ++jd) deepest = max(deepest, gsEvSum[kEventSums][jd * 8u]);
        if (deepest > 0.0f) InterlockedMax(g_tileMaxEvents[gid.xy * (uint)kEventTile / (uint)kSheetTile], asuint(deepest));
        uint group = gid.y * (((uint)S.size.x + 7u) / 8u) + gid.x;
        uint seed = rr_hash(asuint(S.breakup.x) ^ 0xE7E7E7E7u);
        float toNl = NlPerMm();
        g_ledger.InterlockedAdd(4u * kLedgerDeposited, LedgerNl(sum[0] * toNl, group, kLedgerDeposited, seed));
        g_ledger.InterlockedAdd(4u * kLedgerToFilm, LedgerNl(sum[1] * toNl, group, kLedgerToFilm, seed));
        g_ledger.InterlockedAdd(4u * kLedgerBeadVol, LedgerNl(sum[2] * toNl, group, kLedgerBeadVol, seed));
        g_ledger.InterlockedAdd(4u * kLedgerShed, LedgerNl(sum[3] * toNl, group, kLedgerShed, seed));
        g_ledger.InterlockedAdd(4u * kLedgerBeads, (uint)(sum[4] + 0.5f));
        g_ledger.InterlockedAdd(4u * kLedgerDepositNear, LedgerNl(sum[5] * toNl, group, kLedgerDepositNear, seed));
        if (gsWipedNl > 0u) g_ledger.InterlockedAdd(4u * kLedgerWiped, gsWipedNl); // exactly what the blades' load gained
        // The rain's film the drawn sheet took (7a): absorbed, of it word 35, and run off at once when nothing is laid (word 32).
        uint rainNl = LedgerNl(sum[8] * toNl, group, kLedgerRainFilm, seed);
        if (rainNl > 0u) {
            g_ledger.InterlockedAdd(4u * kLedgerAbsorbed, rainNl);
            g_ledger.InterlockedAdd(4u * kLedgerRainFilm, rainNl);
            if (!feeds) g_ledger.InterlockedAdd(4u * kLedgerJoinRunOff, rainNl);
        }
        // The holes: the cells they cover after this pass (a state) and those they opened.
        uint holeCells = (uint)(sum[9] + 0.5f), nuclei = (uint)(sum[10] + 0.5f);
        if (holeCells > 0u) g_ledger.InterlockedAdd(4u * kLedgerHoleCells, holeCells);
        if (nuclei > 0u) g_ledger.InterlockedAdd(4u * kLedgerHoleNuclei, nuclei);
        if (!flush && S.step.z < 0.5f) {
            // No substep runs this frame (the sheet holds film-level water only, which does not flow: RunSheet): the frame's state -
            // its water, wet cells and deepest cell - is this pass's.
            uint was;
            g_ledger.InterlockedAdd(4u * kLedgerVolume, LedgerNl(sum[6] * toNl, group, kLedgerVolume, seed));
            g_ledger.InterlockedAdd(4u * kLedgerWetCells, (uint)(sum[7] + 0.5f));
            g_ledger.InterlockedMax(4u * kLedgerMaxDepth, (uint)(deepest * 1000.0f + 0.5f), was);
        }
    }
}

// ------------------------------------------------------------------ CSSheetWipeEmit: the blades' bow wave, once a frame
// After CSSheetEvents, one group: a thread for each bin of each arm's load (u5, nL; common/sheet_wipe.hlsli) - each thread took bin i
// of every arm in turn before, and the group's serial work cost 0.011-0.014 ms of GPU a frame with the lab's two blades (rain_lab
// spray_truck_80_wipers at High 30 Hz, the step's profile; the whole sheet's frame was then 0.25 ms against the plan's 0.25). A bin that holds
// kWipeEmitMinNl or more - the water the blade swept off the sheet along that stretch of its rubber - becomes one drop, of no more than
// the blade carries whole (2 kBankBead), on the blade's leading edge: kWipeLead ahead of where this frame's sweep ends (the blade the
// water was swept against), at a radius jittered across the bin. It is born carried by that arm's blade (SpawnRecord.sheet.x,
// shaders/sim_spawn.hlsl), so the drops' blade contact pushes it on with the rest of the bow wave and leaves it at the stroke's end
// (shaders/sim.hlsl). A blade standing still (parked, at a reversal) gets it on the side its last stroke pushed toward. Each drop
// takes one of the frame's spawn budget (ledger word 12, after the events pass's beads; with no budget, the spare). Of what makes no
// drop - less than the minimum, more than a drop takes, what the budget refuses - a line rides on ahead of the blade (S.control.w 0):
// into the sheet's source (u2) just past the sweep's end, kWipeLineCells columns along the arc over the cells across the bin's band,
// each filled up to the sheet's shed depth (common/sheet_wipe.hlsli); the next frame's events pass lays it and the blade sweeps it up
// again as it comes on; where the blade turns back, the line stays past the stroke's end. What the line cannot take stays with the
// blade up to what its bow wave holds (common/sheet_wipe.hlsli kWipeBowUlPerMm, less the line), and where it turns back this frame or
// stands, the bin throws it off at the stroke's end as up to kWipeThrowDrops drops on the line it left there, as the frame's throw allowance
// (S.limits.x, counted over the group) lets it; the rest stays with the blade. What the bow wave cannot hold runs along the rubber every
// frame to the end it is driven to (WipeOverflowOut: gravity along the blade, a fast blade's turn) and leaves it there as runners - free
// drops a cell and a half past that end, out of every blade's reach, born with kSheetBladeTheta (their joins spread over 0.3-0.8 s) - as the
// allowance lets it; what the allowance refuses rides on in the sheet past that end (the source, up to the shed depth a cell), and what no
// cell takes there stays in the end's bin. A place of the line (or of a throw, or of the runners) past the glass's edge is the blade pushing
// the bin's water off the glass: it leaves at once, booked as out over that edge. When the solver is not running (S.control.w 1) nothing
// lays the source: the bins drain as drops instead, down to the
// smallest drop - a bin under it hands its water on outward along the blade, so that an arm's water ends in bins that can make a drop
// (all of it, unless the arm holds less than one) - and the rest waits in its bin, as it does in a test's A/B (S.control.w 2).
// While the water rides on (the solver runs), the load also takes back what the drops' bow-wave load cap spilled this frame (the
// pane's drop statistics, u3, from kWipeSpillOffset: the drops a blade met that its rubber could not carry - the sheet's beads and
// shed drops, the pass's splashes, the rain): it rides on with the rest, instead of vanishing at the blade (a test's A/B rides on
// without it: S.control.w 3).
// The ledger books what was emitted (16, 17; of it, what was thrown at the strokes' ends: 31), what waits after this frame (18: the
// state), the bins the budget refused (19), what rode on (20; of it, what went past the glass's edge: 30, also in word 11 and its edge's
// word, with the height moment for the left and right edges, so that the door windows take it as they take the sheet's own outflow),
// the spill taken in (21) and the bow waves' overflow (38: in 16 as runners, in 20 past the edge or riding on, or back in the end's bin).
RWByteAddressBuffer g_dropStats : register(u3); // CSSheetWipeEmit: the pane's drop statistics of this frame (shaders/sim.hlsl)
static const uint kWipeThreads = 4u * kWipeLoadBins; // a thread a bin of each of the 4 arms
static const uint kWipeSums = 8u;                    // the ledger's sums per thread (gsWipeSum)
groupshared uint gsWipeLoad[4][kWipeLoadBins];       // the load (nL), per arm and bin (the drain's walk hands it along an arm)
groupshared float gsWipeWas[4];                      // per arm: the way its blade last turned before this frame (+1, -1; 0: none yet)
groupshared uint gsWipeThrows;                       // drops thrown so far this frame (the throw allowance S.limits.x)
groupshared uint gsWipeOver[4][2];                   // per arm, what its bow wave cannot hold, run to its inner end (0) or its tip (1)
// Per thread: emitted (nL), drops, waiting after (nL), bins refused, rode on (nL), spill in (nL), thrown (nL), overflow (nL).
groupshared uint gsWipeSum[kWipeSums][kWipeThreads];
groupshared uint gsWipePart[kWipeSums][16];          // the sums' first level: 16 threads' parts each

// The sheet cell under glass point g, held on the glass: water past an edge goes in the edge's cell, whose open face lets it out.
int2 SheetCellAt(float2 g) {
    float2 uv = float2(g.x / C.glass.x + 0.5f, 1.0f - g.y / C.glass.y);
    return clamp(int2(floor(uv * S.size.xy)), int2(0, 0), int2(S.size.xy) - 1);
}

// Books part (nL) of a bin's water a blade pushed off the glass at glass point `at` (past an edge; cell: the edge's cell under it) as out
// over that edge (WipeEdgePast), with the left and right parts' height (nL cm, from the edge cell's centre).
void WipeOffGlass(float2 at, int2 cell, uint part, inout uint4 offEdge, inout float2 offMoment) {
    uint edge = WipeEdgePast(at, C.glass.xy);
    float heightCm = (1.0f - ((float)cell.y + 0.5f) / S.size.y) * C.glass.y * 100.0f;
    if (edge == 0u) {
        offEdge.x += part;
        offMoment.x += (float)part * heightCm;
    } else if (edge == 1u) {
        offEdge.y += part;
        offMoment.y += (float)part * heightCm;
    } else if (edge == 2u) {
        offEdge.z += part;
    } else {
        offEdge.w += part;
    }
}

[numthreads(256, 1, 1)] // kWipeThreads
void CSSheetWipeEmit(uint gi : SV_GroupIndex) {
    uint w = gi / kWipeLoadBins, bin = gi % kWipeLoadBins; // this thread's arm and bin
    uint wipers = min((uint)C.wiperC.x, 4u);
    uint budget = (uint)S.events.x, spare = (uint)S.events.w;
    uint allowedSpawns = budget > 0u ? budget : spare;
    uint mode = (uint)(S.control.w + 0.5f);
    bool drain = mode == 1u;
    uint smallest = max((uint)ceil(C.drop1.x * 1000.0f), 1u);  // nL: CSSpawn makes nothing smaller (it would round the volume up)
    uint minNl = drain ? smallest : max(kWipeEmitMinNl, smallest);
    // nL: nor larger than its largest (it would cut the volume down), and no larger than a blade carries whole
    uint maxNl = min((uint)floor(C.drop1.y * 1000.0f), (uint)(2.0f * kBankBead * 1000.0f));
    uint frameSeed = asuint(S.events.y);
    float cellM = max(S.size.z, S.size.w);
    gsWipeLoad[w][bin] = g_wipeLoad.Load(4u * (w * kWipeLoadBins + bin));
    if (gi < 4u) gsWipeWas[gi] = asfloat(g_wipeLoad.Load(4u * (kWipeDirWord + gi)));
    if (gi < 8u) gsWipeOver[gi / 2u][gi % 2u] = 0u;
    if (gi == 0u) gsWipeThrows = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (drain && bin == 0u) { // (the first bin's thread walks its arm)
        uint carry = 0u;
        [loop] for (uint b = 0; b < kWipeLoadBins; ++b) {
            uint v = gsWipeLoad[w][b] + carry;
            gsWipeLoad[w][b] = WipeDrainKeep(v, smallest, b + 1u == kWipeLoadBins, carry);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint emitted = 0u, drops = 0u, refused = 0u, rode = 0u, spillIn = 0u, thrown = 0u, overflow = 0u;
    const bool ride = mode == 0u || mode == 3u;
    // 1. The bin's drop (riding on, after the drops' spill at the bin is taken in). The way this arm's blade pushes water now: the way it
    // turns this frame, or while it stands, the way it last turned (kept after the bins: every thread read it before the barrier, and the
    // arm's first thread writes it on the frames it turns).
    float3 sweep = w < wipers ? BladeSweep(w) : float3(0.0f, 0.0f, 0.0f);
    float span = sweep.y - sweep.x;
    bool turning = sweep.z > 0.5f && abs(span) > 1e-5f;
    float lastWay = gsWipeWas[w];
    float way = turning ? sign(span) : lastWay;
    if (turning && bin == 0u) g_wipeLoad.Store(4u * (kWipeDirWord + w), asuint(way));
    float3 wayEnd = float3(w < wipers ? way : 0.0f, sweep.y, turning ? abs(span) : 0.0f); // way, where the sweep ends, how far it turned
    // The stroke's end: the working blade turned back this frame (from where its sweep began, which its last way had reached) or stands.
    bool strokeEnd = w < wipers && sweep.z > 0.5f && lastWay != 0.0f && (!turning || way != lastWay);
    uint load = gsWipeLoad[w][bin];
    if (mode == 0u && w < wipers) {
        uint spill = g_dropStats.Load(kWipeSpillOffset + 4u * (w * kWipeLoadBins + bin)); // nL
        load += spill;
        spillIn += spill;
    }
    if (load > 0u) {
        float4 wa = C.wiperA[w];
        float offset = C.wiperD[w].x;
        uint seed = rr_hash3(w * kWipeLoadBins + bin, frameSeed, 0x2545F491u);
        float rad = WipeBinRadius(bin, wa.w, wa.z, rr_unorm(seed));
        uint want = WipeEmitNl(load, minNl, maxNl, true);
        // (an arm the pane no longer has, or no way known yet: its water waits)
        if (want > 0u && w < wipers && way != 0.0f && rad > abs(offset) + 1e-3f) {
            uint idx;
            g_ledger.InterlockedAdd(4u * kLedgerBudget, 1u, idx);
            if (idx < allowedSpawns) {
                SpawnRecord r = (SpawnRecord)0;
                // (on the game's lane where it is known: its lead in metres at this radius - WipeLeadAngle)
                r.pos = WipeBladePoint(wa.xy, offset, C.wiperP[w], sweep.y + way * WipeLeadAngle(ArmSpeedRadius(C.wiperP[w], rad), C.view.y), rad);
                r.volume = (float)want / 1000.0f; // nL -> uL
                r.seed = rr_hash(seed + 1u);
                r.sheet = float2(SpawnCarriedBy(w), 0.0f);
                g_spawnOut.Append(r);
                load -= want;
                emitted += want;
                drops += 1u;
            } else {
                refused += 1u;
            }
        }
    }
    // 2. The bin's line into the source (common/sheet_wipe.hlsli): over its rows (radii jittered within the bin's band each frame, so
    // that it never lies at the same radii frame after frame), kWipeLineCells columns along the arc from the ride's lead past the sweep's
    // end, each cell on the glass filled up to the depth the sheet sheds at (S.breakup.y) over what it holds - the sheet after this
    // frame's events pass, and what the blades put there this frame so far (another bin's line, rarely) -: a cell at that depth takes
    // nothing, so a blade standing or crawling lays nothing more where it laid last frame. A place of the line past the glass's edge is
    // the blade pushing its water off the glass: all of the bin's water left leaves at once, booked as out over that edge (with the height
    // it left at, so that the left and right edges' water reaches the door windows as the sheet's own outflow does) and as having ridden
    // on. (Put into the edge's cell instead, a row's places past the edge along an arc running almost straight off the glass - the lab's
    // blades near their park - landed 28-31 to a cell: 21-55 mm deep at the park end; the review's B.) What cannot ride (no way known yet,
    // an arm the pane no longer has, a bin within the offset) waits in the load.
    float mmPerNl = 1.0f / NlPerMm();
    float rideMm = S.breakup.y > 0.0f ? S.breakup.y * 1000.0f : kSheetShedDepth * 1000.0f; // mm
    uint4 offEdge = uint4(0u, 0u, 0u, 0u); // nL this thread pushed off the glass, over the left, right, top and bottom edge
    float2 offMoment = float2(0.0f, 0.0f); // nL cm: the left and right parts times the height of their edge cell's centre
    float4 wa = C.wiperA[w];
    float offset = C.wiperD[w].x;
    bool rides = ride && w < wipers && WipeBinRadius(bin, wa.w, wa.z, 0.0f) > abs(offset) + 1e-3f;
    if (rides && load > 0u && wayEnd.x != 0.0f) {
        uint rows = WipeRideRows((wa.z - wa.w) / (float)kWipeLoadBins, cellM);
        float within = rr_unorm(rr_hash3(w * kWipeLoadBins + bin, frameSeed, 0x6C8E9CF5u));
        uint left = load;
        [unroll] for (uint k = 0; k < kWipeLineCells; ++k) {
            [loop] for (uint j = 0; j < rows && left > 0u; ++j) {
                float rj = max(WipeBinRadius(bin, wa.w, wa.z, ((float)j + within) / (float)rows), abs(offset) + 2e-3f);
                float rs = ArmSpeedRadius(C.wiperP[w], rj); // m the blade moves there per radian (a pantograph's: its middle's)
                float lead = WipeRideLead(rs, cellM, C.view.y), along = cellM / rs;
                float2 at = WipeBladePoint(wa.xy, offset, C.wiperP[w], wayEnd.y + wayEnd.x * (lead + (float)k * along), rj);
                int2 cell = SheetCellAt(at); // (past the glass's edge: the edge's cell, for the height it left at)
                uint part = left; // past the glass's edge: all of it
                if (abs(at.x) <= 0.5f * C.glass.x && at.y >= 0.0f && at.y <= C.glass.y) {
                    float holds = max(g_sheetIn.Load(int3(cell, 0)).x, 0.0f) + (float)g_sourceOut[cell] * mmPerNl;
                    part = min(left, WipeRideRoom(holds, rideMm, NlPerMm()));
                    if (part > 0u) InterlockedAdd(g_sourceOut[cell], part);
                } else {
                    WipeOffGlass(at, cell, part, offEdge, offMoment);
                }
                left -= part;
            }
        }
        rode += load - left;
        load = left;
    }
    // 2b. What the bow wave cannot hold (common/sheet_wipe.hlsli kWipeBowUlPerMm): the bin keeps its capacity less what its line took, and
    // the rest runs along the rubber to the end the water is driven to - by gravity and the truck's inertia along the blade's line, or by a
    // fast blade's turn (WipeOverflowOut) -, gathered per arm and end and sent off it after the barrier below. So a blade carries a few
    // millilitres at most (11 mL a metre of rubber) - its bow wave, the line in the sheet ahead of it and what its bins keep - and nothing
    // rides on unseen to come off at the stroke's end (up to 140 mL did after a heavy pass; the review's R4S-3).
    if (rides && load > 0u && wayEnd.x != 0.0f) {
        uint cap = WipeHeldCapNl(WipeBowCapNl((wa.z - wa.w) / (float)kWipeLoadBins), rode);
        if (load > cap) {
            uint over = load - cap;
            float r = WipeBinRadius(bin, wa.w, wa.z, 0.5f);
            float omega = turning ? span / max(S.step.y, 1e-4f) : 0.0f; // rad/s
            // (a pantograph's blade lies along its own direction, and swings with its middle: omega^2 R outward from the pivot)
            float4 wp = C.wiperP[w];
            bool outward = wp.x > 0.0f ? WipeOverflowOut(GravityAlong(), wp.y, omega, wp.x * cos(sweep.y - wp.y))
                                       : WipeOverflowOut(GravityAlong(), sweep.y, omega, sqrt(max(r * r - offset * offset, 0.0f)));
            InterlockedAdd(gsWipeOver[w][outward ? 1u : 0u], over);
            overflow += over;
            load = cap;
        }
    }
    // 3. Where the working blade turns back this frame, or stands, the bin throws what its line could not take off at the stroke's end:
    // up to kWipeThrowDrops drops of WipeThrowNl each, on the line the blade left there - its last way, from where this frame's sweep
    // began -, jittered across the bin and along the line, as the frame's throw allowance (S.limits.x, counted over the group) lets it.
    // A thrown drop is free (the blade's, kSheetBladeTheta: it may join the sheet from its own age, 0.3-0.8 s; common/sheet_flux.hlsli
    // SheetJoinAge). The throw holds no more than the bow wave keeps besides its line (2b), a few millilitres a blade. Before that cap, right
    // after a pass the throw was large
    // - the fast blades' first stroke end after spray_truck_80's pass threw 33 mL in 432 drops -: the drops touch at birth and merge into
    // some 35 of up to 3 mL, which run down the line and join the unwiped sheet below it 0.3 s later. Over their own footprints, a
    // puddle's height, they made pools of 2.3-2.7 mm (0.4-12 mL each, High 15 and 30 Hz; the fix3a step); a joining drop now raises no
    // cell by more than the sheet holds there (common/sheet_flux.hlsli SheetJoinGainMm), so they spread into it (under 1.8 mm at every
    // frame rate, the fix3c step). Kept from joining as the blade's water while fresh instead (0.7 s, or spread over 0.3-0.6 s; bank water,
    // which does not merge into bodies), the throw ran down the glass and joined in a few frames, its footprints stacked: 9.4 mm against
    // the lower edge (0.7 s) and 5.6 mm (0.3-0.6 s) at High 15 Hz (rain_lab, the fix3a step). Thrown over a fan 0.3 rad wide beyond the
    // line instead, so that the drops did not touch, those landing within a few centimetres of it joined the line's water and the slow
    // blades' stroke end held a strip 14-23 mm wide at 0.3 mm or more, with cells over 1.2 mm beside it (High and Experimental 60 Hz,
    // 13.2-13.5 s; the fix3c step).
    // A throw past the glass's edge leaves over it, as the line's water does. What is left stays with the blade.
    if (rides && strokeEnd && load >= minNl) {
        uint each = WipeThrowNl(load, minNl, (uint)floor(C.drop1.y * 1000.0f));
        [loop] for (uint q = 0; q < kWipeThrowDrops && each > 0u && load >= each; ++q) {
            uint idx;
            InterlockedAdd(gsWipeThrows, 1u, idx);
            if (idx >= (uint)S.limits.x) break;
            uint seed = rr_hash3(w * kWipeLoadBins + bin, frameSeed, 0x7A3D1F09u + q);
            float rad = max(WipeBinRadius(bin, wa.w, wa.z, rr_unorm(seed)), abs(offset) + 2e-3f);
            float rs = ArmSpeedRadius(C.wiperP[w], rad);
            float along = (rr_unorm(rr_hash(seed + 1u)) - 0.5f) * cellM / rs;
            float2 at = WipeBladePoint(wa.xy, offset, C.wiperP[w], sweep.x + lastWay * (WipeRideLead(rs, cellM, C.view.y) + along), rad);
            if (abs(at.x) <= 0.5f * C.glass.x && at.y >= 0.0f && at.y <= C.glass.y) {
                SpawnRecord r = (SpawnRecord)0;
                r.pos = at;
                r.volume = (float)each / 1000.0f; // nL -> uL
                r.seed = rr_hash(seed + 2u);
                r.theta = kSheetBladeTheta; // the blade's: it joins the sheet from its own age (common/sheet_flux.hlsli SheetJoinAge)
                g_spawnOut.Append(r);
                emitted += each;
                thrown += each;
                drops += 1u;
            } else {
                WipeOffGlass(at, SheetCellAt(at), each, offEdge, offMoment);
                rode += each;
            }
            load -= each;
        }
    }
    gsWipeLoad[w][bin] = load;
    GroupMemoryBarrierWithGroupSync(); // (gsWipeOver complete; every bin's load written)
    // 4. Each end of each working arm sends off what its bow wave ran to it (one thread an arm's end): as runners a cell and a half past the
    // end on the blade's line where it lies now, spread kWipeRunnerSpread cells on along it and a cell either way across, each of WipeRunnerNl
    // (the largest drop at most),
    // with the blade's speed there, as the throw allowance lets it (after the strokes' ends' throws); a place past the glass's edge is the
    // blade pushing it off the glass. What the allowance refuses rides on in the sheet past that end - the source, cell after cell along the
    // blade's line outward from the runners' place, each filled to the shed depth over what it holds -, and what no cell takes waits in the
    // end's bin. The runners join the sheet from their own ages (kSheetBladeTheta) where they reach it: a stroke's overflow joins over the
    // stroke, a frame's worth at a time.
    if (gi < 8u) {
        uint arm = gi / 2u;
        bool tip = (gi & 1u) != 0u;
        uint over = gsWipeOver[arm][tip ? 1u : 0u];
        if (over > 0u) {
            float4 aa = C.wiperA[arm];
            float aOff = C.wiperD[arm].x;
            float3 aSweep = BladeSweep(arm);
            float aOmega = abs(aSweep.y - aSweep.x) > 1e-5f ? (aSweep.y - aSweep.x) / max(S.step.y, 1e-4f) : 0.0f; // rad/s
            float rEnd = WipeRunnerRadius(tip, aa.w, aa.z, aOff, cellM);
            uint each = WipeRunnerNl(over, smallest, (uint)floor(C.drop1.y * 1000.0f));
            [loop] for (uint q = 0; q < kWipeRunnerDrops && each > 0u && over >= each; ++q) {
                uint seed = rr_hash3(arm * 2u + (tip ? 1u : 0u), frameSeed, 0x1D872B41u + q);
                float on = rr_unorm(seed) * kWipeRunnerSpread * cellM; // on from the end along the blade's line, and a cell either way across
                float rq = max(tip ? rEnd + on : rEnd - on, abs(aOff) + 2e-3f);
                float aq = aSweep.y + (rr_unorm(rr_hash(seed + 1u)) - 0.5f) * 2.0f * cellM / ArmSpeedRadius(C.wiperP[arm], rq);
                float2 at = WipeBladePoint(aa.xy, aOff, C.wiperP[arm], aq, rq);
                if (abs(at.x) <= 0.5f * C.glass.x && at.y >= 0.0f && at.y <= C.glass.y) {
                    uint idx;
                    InterlockedAdd(gsWipeThrows, 1u, idx);
                    if (idx >= (uint)S.limits.x) break;
                    SpawnRecord r = (SpawnRecord)0;
                    r.pos = at;
                    r.vel = ArmBladeVelocity(aa.xy, aOff, C.wiperP[arm], aq, rq, aOmega); // the blade's own speed there
                    r.volume = (float)each / 1000.0f;                    // nL -> uL
                    r.seed = rr_hash(seed + 2u);
                    r.theta = kSheetBladeTheta;
                    g_spawnOut.Append(r);
                    emitted += each;
                    drops += 1u;
                } else {
                    WipeOffGlass(at, SheetCellAt(at), each, offEdge, offMoment);
                    rode += each;
                }
                over -= each;
            }
            float mmPerNlEnd = 1.0f / NlPerMm();
            [loop] for (uint k = 0; k < kWipeRunnerLineCells && over > 0u; ++k) {
                float rk = tip ? rEnd + (float)k * cellM : rEnd - (float)k * cellM;
                if (rk <= abs(aOff) + 1e-3f) break;
                float2 at = WipeBladePoint(aa.xy, aOff, C.wiperP[arm], aSweep.y, rk);
                int2 cell = SheetCellAt(at);
                uint part = over; // past the glass's edge: all of it
                if (abs(at.x) <= 0.5f * C.glass.x && at.y >= 0.0f && at.y <= C.glass.y) {
                    float holds = max(g_sheetIn.Load(int3(cell, 0)).x, 0.0f) + (float)g_sourceOut[cell] * mmPerNlEnd;
                    part = min(over, WipeRideRoom(holds, rideMm, NlPerMm()));
                    if (part > 0u) InterlockedAdd(g_sourceOut[cell], part);
                } else {
                    WipeOffGlass(at, cell, part, offEdge, offMoment);
                }
                rode += part;
                over -= part;
            }
            if (over > 0u) InterlockedAdd(gsWipeLoad[arm][tip ? kWipeLoadBins - 1u : 0u], over);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint held = gsWipeLoad[w][bin];
    g_wipeLoad.Store(4u * (w * kWipeLoadBins + bin), held);
    // What this thread's ride pushed off the glass: out over its edges now (word 11 stays the four edges' sum), and of what rode on.
    uint offNl = offEdge.x + offEdge.y + offEdge.z + offEdge.w;
    if (offNl > 0u) {
        g_ledger.InterlockedAdd(4u * kLedgerWipeRodeOff, offNl);
        g_ledger.InterlockedAdd(4u * kLedgerOut, offNl);
        if (offEdge.x > 0u) {
            g_ledger.InterlockedAdd(4u * kLedgerOutLeft, offEdge.x);
            g_ledger.InterlockedAdd(4u * kLedgerOutLeftMoment, (uint)(offMoment.x + 0.5f));
        }
        if (offEdge.y > 0u) {
            g_ledger.InterlockedAdd(4u * kLedgerOutRight, offEdge.y);
            g_ledger.InterlockedAdd(4u * kLedgerOutRightMoment, (uint)(offMoment.y + 0.5f));
        }
        if (offEdge.z > 0u) g_ledger.InterlockedAdd(4u * kLedgerOutTop, offEdge.z);
        if (offEdge.w > 0u) g_ledger.InterlockedAdd(4u * kLedgerOutBottom, offEdge.w);
    }
    gsWipeSum[0][gi] = emitted;
    gsWipeSum[1][gi] = drops;
    gsWipeSum[2][gi] = held;
    gsWipeSum[3][gi] = refused;
    gsWipeSum[4][gi] = rode;
    gsWipeSum[5][gi] = spillIn;
    gsWipeSum[6][gi] = thrown;
    gsWipeSum[7][gi] = overflow;
    GroupMemoryBarrierWithGroupSync();
    // The ledger's sums over the 256 threads: 16 parts of 16 each, then one thread a word (whole nL: the order does not matter).
    if (gi < kWipeSums * 16u) {
        uint q = gi / 16u, p = gi % 16u, s = 0u;
        [unroll] for (uint j = 0; j < 16u; ++j) s += gsWipeSum[q][p * 16u + j];
        gsWipePart[q][p] = s;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi < kWipeSums) {
        uint s = 0u;
        [unroll] for (uint j = 0; j < 16u; ++j) s += gsWipePart[gi][j];
        const uint words[kWipeSums] = {kLedgerWipeEmitted,  kLedgerWipeDrops,   kLedgerWipeHeld,   kLedgerWipeRefused,
                                       kLedgerWipeReturned, kLedgerWipeSpillIn, kLedgerWipeThrown, kLedgerWipeOverflow};
        g_ledger.InterlockedAdd(4u * words[gi], s);
    }
}

// ------------------------------------------------------------------ CSSheetTiles: the tiles the substeps run on, once a frame
// After the events pass, which left each 16 x 16-cell tile's greatest depth in g_tileMaxIn, and before the substeps. One thread a
// tile: it is active when a tile within SheetTileRings(steps) of it holds a wet cell (common/sheet_tiles.hlsli: no water reaches past
// those rings this frame, and nothing the substeps read there matters), and active tiles go into the list the substeps are dispatched
// over (the host copies its count into DispatchIndirect's arguments). Not on a frame without substeps.
Texture2D<uint> g_tileMaxIn : register(t0);                // CSSheetTiles: each tile's greatest depth after the events pass (mm, bits)
RWTexture2D<uint> g_tileActiveOut : register(u0);          // CSSheetTiles: 1 where the substeps run the tile, else 0
AppendStructuredBuffer<uint> g_tileListOut : register(u1); // CSSheetTiles: the tiles they run (SheetTilePack)
RWByteAddressBuffer g_ledgerTiles : register(u2);          // CSSheetTiles: the pane's ledger (word kLedgerActiveTiles counts them)

// The pane's tiles across and down.
uint2 SheetTileCount() { return (uint2(S.size.xy) + (uint)kSheetTile - 1u) / (uint)kSheetTile; }

[numthreads(64, 1, 1)]
void CSSheetTiles(uint3 id : SV_DispatchThreadID) {
    uint2 tiles = SheetTileCount();
    if (id.x >= tiles.x * tiles.y) return;
    int2 tile = int2(id.x % tiles.x, id.x / tiles.x);
    int rings = SheetTileRings((int)S.step.z);
    int2 lo = max(tile - rings, int2(0, 0)), hi = min(tile + rings, int2(tiles) - 1);
    bool active = false;
    [loop] for (int y = lo.y; y <= hi.y && !active; ++y)
        [loop] for (int x = lo.x; x <= hi.x && !active; ++x)
            active = SheetTileWet(asfloat(g_tileMaxIn.Load(int3(x, y, 0))));
    g_tileActiveOut[tile] = active ? 1u : 0u;
    if (active) {
        g_tileListOut.Append(SheetTilePack((uint)tile.x, (uint)tile.y));
        g_ledgerTiles.InterlockedAdd(4u * kLedgerActiveTiles, 1u);
    }
}

// ------------------------------------------------------------------ CSSheetStep: one substep
// 16 x 16 cells per group, from a tile of depths with a 4-cell halo. Every face touching the tile and its first ring is computed in
// the group (the limiter of a ring cell needs all four of its faces), from values every group loads alike, in the same operand
// order: the two groups that share a face compute the same flux and the same donor factor, so what one cell gives the other
// gets, across tiles too. Cells 2 away carry the pressure, retraction, shear and resistance those faces read; the MUSCL states and
// the pressure reach 3 away, the gate's donor average 3 along a face: hence the 4-cell halo.
// Only the active tiles run (CSSheetTiles): the host dispatches their list indirectly, except on the first substep and on an even
// count's last, which run over the whole sheet. There a tile no water reaches writes its cells' last value of the frame at once (the
// copy below), so that both textures hold it whichever a later substep reads and the frame's result is in either. A skipped tile's
// faces are 0 in every substep, so no water crosses its edges.
static const int kTile = kSheetTile;
static const int kHalo = 4;
static const int kSide = kTile + 2 * kHalo;  // 24: the loaded depths
static const int kRing2 = kTile + 4;         // 20: cells with pressure, retraction, shear and resistance
static const int kRing1 = kTile + 2;         // 18: cells with a limiter factor
static const int kFaces = kRing1 + 1;        // 19: faces across a row (or column) of the 18 cells
static const uint kFaceCount = (uint)(kFaces * kRing1);              // 342 of each axis
static const uint kRing2Count = (uint)(kRing2 * kRing2);             // 400
static const uint kHaloCells = (uint)(kSide * kSide - kTile * kTile); // 320: the halo around the group's own cells
// One pool of shared memory, its parts laid over each other where their lives do not overlap. The fewer bytes a group takes, the more
// groups a multiprocessor keeps running: the separate arrays took 25 KB (three groups on an RTX 5070's 100 KB; the fix step measured
// 3-7 % more per substep for one more KB at 19 KB), the pool 15 KB. In floats:
//   steps 1-5     the depths (m), 24 x 24; the shear on each ring-2 cell's water (Pa, x then y)
//   steps 2-3     each ring-2 cell's pressure (Pa), what holds a front out of it when it is a dry receiver (N/m; 0 off the glass:
//                 none) and its retraction out through E, W, N, S (m^2/s); a cell deeper than the safe depth keeps its Courant
//                 factor, negated, over the resistance at or over the wet depth and over the pressure under it (CellCourant)
//   steps 3-5     the face fluxes (m^2/s; x faces: + toward +x, face fx between cells fx - 1 and fx of row ly; y faces: + up the
//                 glass, face fy between row fy below and fy - 1 above), over the retraction: step 3 computes them into registers
//                 and writes them after a barrier
//   steps 4-5     the limiter's factor on what a cell gives, over the pressure
//   the ledger    after step 5 and a barrier: kLedgerSlots sums a thread, over everything
static const uint kPoolH = 0u;
static const uint kPoolTau = kPoolH + (uint)(kSide * kSide);   // 576
static const uint kPoolP = kPoolTau + 2u * kRing2Count;         // 1376
static const uint kPoolRes = kPoolP + kRing2Count;              // 1776
static const uint kPoolRet = kPoolRes + kRing2Count;            // 2176
static const uint kPoolSize = kPoolRet + 4u * kRing2Count;      // 3776 floats, 15104 bytes
static const uint kPoolFx = kPoolRet;
static const uint kPoolFy = kPoolFx + kFaceCount;
static const uint kPoolLam = kPoolP;
// water, wet cells, deepest cell, rate, clamped, edge outflow (4), its moments (2), the rate the Courant cap leaves (at 2816: under the pool)
static const uint kLedgerSlots = 12u;
groupshared float gsPool[kPoolSize];
groupshared uint gsClamped; // 1 once a cell of the group clamped this substep (ledger word 13)
groupshared uint gsCapped;  // the group's cells the Courant cap holds after this substep (ledger word 34)

float HS(int lx, int ly) { return gsPool[kPoolH + (uint)((lx + kHalo) + (ly + kHalo) * kSide)]; }
int R2(int lx, int ly) { return (lx + 2) + (ly + 2) * kRing2; }
int R1(int lx, int ly) { return (lx + 1) + (ly + 1) * kRing1; }
int FX(int fx, int ly) { return (fx + 1) + (ly + 1) * kFaces; }
int FY(int lx, int fy) { return (lx + 1) + (fy + 1) * kRing1; }
float TauX(int c) { return gsPool[kPoolTau + 2u * (uint)c]; }
float TauY(int c) { return gsPool[kPoolTau + 2u * (uint)c + 1u]; }
float PressureAt(int c) { return gsPool[kPoolP + (uint)c]; }
float ResistAt(int c) { return gsPool[kPoolRes + (uint)c]; }
float RetAt(int c, uint k) { return gsPool[kPoolRet + 4u * (uint)c + k]; } // k: 0 east, 1 west, 2 north, 3 south
float FaceX(int i) { return gsPool[kPoolFx + (uint)i]; }
float FaceY(int i) { return gsPool[kPoolFy + (uint)i]; }
float LamAt(int i) { return gsPool[kPoolLam + (uint)i]; }
// The cell (offset from the tile's first) of halo cell m (0 .. kHaloCells - 1): the kHalo rows above the tile, the kHalo rows below,
// then the kHalo columns either side of its rows.
int2 HaloCell(uint m) {
    const uint band = (uint)(kHalo * kSide);
    if (m < band) return int2((int)(m % (uint)kSide) - kHalo, (int)(m / (uint)kSide) - kHalo);
    if (m < 2u * band) return int2((int)((m - band) % (uint)kSide) - kHalo, kTile + (int)((m - band) / (uint)kSide));
    uint c = (m - 2u * band) % (uint)(2 * kHalo);
    return int2(c < (uint)kHalo ? (int)c - kHalo : kTile + (int)c - kHalo, (int)((m - 2u * band) / (uint)(2 * kHalo)));
}

// Whether a tile's halo reaches past the glass (uniform over the group): only then do its faces and cells need the glass-edge tests.
bool HaloOffGlass(int2 origin) {
    return origin.x < kHalo || origin.y < kHalo || origin.x + kTile + kHalo > (int)S.size.x || origin.y + kTile + kHalo > (int)S.size.y;
}
// OnGlass for a cell of a tile whose halo may reach past the glass (edge: HaloOffGlass of the tile).
bool OnGlassIn(bool edge, int2 t) { return !edge || OnGlass(t); }
// The Courant cap's factor (common/sheet_flux.hlsli SheetCourantFactor) of a cell holding h (m) under its shear tau (Pa): under 1 where
// its characteristic rate over the substep passes kSheetCourantCap. Step 2 works it out once for each ring-2 cell deeper than the host's
// safe depth (S.limits.z: no cell shallower can reach the cap this substep) and keeps it, negated, where the cell's faces do not read:
// over its resistance at or over the wet depth (only a receiver under the wet depth has its resistance read: the gate), over its
// pressure under it (the capillary flux reads wet cells' pressure only). Worked out at each face instead, as first written, it cost
// 0.007-0.016 ms a frame more at High 30 Hz (rain_lab truck_80, its wipers, the close pass; the fix3c step).
float CellCourant(float h, float2 tau, float2 gt) {
    SheetFace cx = SheetFaceCoeffs(tau.x, gt.x, kSheetMobilityCap, kSheetSpeedCap);
    SheetFace cy = SheetFaceCoeffs(tau.y, gt.y, kSheetMobilityCap, kSheetSpeedCap);
    return SheetCourantFactor(SheetCellRate(h, cx, cy, 1.0f / S.size.z, 1.0f / S.size.w), S.step.x);
}
// The factor of ring-2 cell c holding h (m) as its faces take it: 1 unless it is deeper than the safe depth. (Off the glass: no water.)
float CourantAt(float h, int c) {
    if (!(h > S.limits.z)) return 1.0f;
    float kept = h >= kSheetWetDepth ? ResistAt(c) : PressureAt(c);
    return kept < 0.0f ? -kept : 1.0f;
}
// A wet cell of a line one cell wide marks gsRet.x (dry east and west) or gsRet.z (dry north and south) with this, in place of the
// zero retraction it has across the line (a retraction is never under 0; -1e-30 m^2/s added to a face flux changes nothing that
// counts); IsLineMark reads it back.
static const float kLineMark = -1e-30f;
bool IsLineMark(float v) { return v < 0.0f; }

// The face between cells (fx - 1, ly) and (fx, ly) (m^2/s, + toward +x), before the limiter. origin: the tile's first cell; edge:
// HaloOffGlass(origin). A glass-edge face takes its inner cell's shear, as the CPU reference does: a cell off the glass has none of
// its own, and with half the shear the EO flux carried out less than the row behind delivered, so the water piled up in the edge
// row (1.35-1.7 times as deep in rain_lab at 130 km/h). The gate's donor depth along the face averages the cells on the glass only.
float FaceFluxX(int2 origin, bool edge, int fx, int ly, float2 gt, float invDx) {
    float hL = HS(fx - 1, ly), hR = HS(fx, ly);
    // film-level water flows as a film from kSheetPrewetSheetDepth on (common/sheet_flux.hlsli); thinner on both sides, nothing moves
    if (hL < kSheetPrewetSheetDepth && hR < kSheetPrewetSheetDepth) return 0.0f;
    int cl = R2(fx - 1, ly), cr = R2(fx, ly);
    bool onL = OnGlassIn(edge, origin + int2(fx - 1, ly)), onR = OnGlassIn(edge, origin + int2(fx, ly));
    float tauN = !onL ? TauX(cr) : (!onR ? TauX(cl) : 0.5f * (TauX(cl) + TauX(cr)));
    SheetFace face = SheetFaceCoeffs(tauN, gt.x, kSheetMobilityCap, kSheetSpeedCap);
    float2 st = SheetFaceStates(HS(fx - 2, ly), hL, hR, HS(fx + 1, ly));
    float F = SheetFluxEO(st.x, st.y, face);
    if (F != 0.0f) {
        // The gate: from a donor that flows (wet, or a film from kSheetPrewetSheetDepth on) into a receiver under the wet depth the
        // front waits until the donor's weight (averaged along the face) and the shear push it past what the receiver's glass holds.
        bool right = F > 0.0f;
        float hD = right ? hL : hR, hV = right ? hR : hL;
        float resist = ResistAt(right ? cr : cl);
        if (hV < kSheetWetDepth && hD >= kSheetPrewetSheetDepth && resist > 0.0f) {
            int dc = right ? fx - 1 : fx;
            float mean = 0.0f, weights = 0.0f;
            [unroll] for (int k = -kSheetGateReach; k <= kSheetGateReach; ++k) {
                float w = OnGlassIn(edge, origin + int2(dc, ly + k)) ? SheetGateWeight(k) : 0.0f;
                mean += w * HS(dc, ly + k);
                weights += w;
            }
            float s = right ? 1.0f : -1.0f;
            // (the donor itself, wet, is on the glass: the weights hold its own at least)
            F *= SheetGate(hD, hV, SheetFrontDrive(mean / max(weights, SheetGateWeight(0)), s * gt.x, s * tauN), resist);
        }
    }
    // The capillary flux between two wet cells, not along a line one cell wide (common/sheet_flux.hlsli SheetCapillaryFlux): both
    // cells dry north and south.
    if (!(IsLineMark(RetAt(cl, 2u)) && IsLineMark(RetAt(cr, 2u)))) F += SheetCapillaryFlux(hL, hR, PressureAt(cl), PressureAt(cr), invDx, kSheetMobilityCap);
    F += RetAt(cl, 0u); // east of the left cell
    F -= RetAt(cr, 1u); // west of the right cell
    // The Courant cap: the smaller factor of the face's two cells (only a cell deeper than the host's safe depth has one under 1).
    if (max(hL, hR) > S.limits.z) F *= min(CourantAt(hL, cl), CourantAt(hR, cr));
    return F;
}

// The face between rows fy (below, L) and fy - 1 (above, R) of column lx (m^2/s, + up the glass), before the limiter.
float FaceFluxY(int2 origin, bool edge, int lx, int fy, float2 gt, float invDy) {
    float hL = HS(lx, fy), hR = HS(lx, fy - 1);
    if (hL < kSheetPrewetSheetDepth && hR < kSheetPrewetSheetDepth) return 0.0f;
    int cl = R2(lx, fy), cr = R2(lx, fy - 1);
    bool onL = OnGlassIn(edge, origin + int2(lx, fy)), onR = OnGlassIn(edge, origin + int2(lx, fy - 1));
    float tauN = !onL ? TauY(cr) : (!onR ? TauY(cl) : 0.5f * (TauY(cl) + TauY(cr)));
    SheetFace face = SheetFaceCoeffs(tauN, gt.y, kSheetMobilityCap, kSheetSpeedCap);
    float2 st = SheetFaceStates(HS(lx, fy + 1), hL, hR, HS(lx, fy - 2));
    float F = SheetFluxEO(st.x, st.y, face);
    if (F != 0.0f) {
        bool up = F > 0.0f;
        float hD = up ? hL : hR, hV = up ? hR : hL;
        float resist = ResistAt(up ? cr : cl);
        if (hV < kSheetWetDepth && hD >= kSheetPrewetSheetDepth && resist > 0.0f) {
            int dr = up ? fy : fy - 1;
            float mean = 0.0f, weights = 0.0f;
            [unroll] for (int k = -kSheetGateReach; k <= kSheetGateReach; ++k) {
                float w = OnGlassIn(edge, origin + int2(lx + k, dr)) ? SheetGateWeight(k) : 0.0f;
                mean += w * HS(lx + k, dr);
                weights += w;
            }
            float s = up ? 1.0f : -1.0f;
            F *= SheetGate(hD, hV, SheetFrontDrive(mean / max(weights, SheetGateWeight(0)), s * gt.y, s * tauN), resist);
        }
    }
    if (!(IsLineMark(RetAt(cl, 0u)) && IsLineMark(RetAt(cr, 0u)))) F += SheetCapillaryFlux(hL, hR, PressureAt(cl), PressureAt(cr), invDy, kSheetMobilityCap);
    F += RetAt(cl, 2u); // north (up) of the cell below
    F -= RetAt(cr, 3u); // south of the cell above
    if (max(hL, hR) > S.limits.z) F *= min(CourantAt(hL, cl), CourantAt(hR, cr));
    return F;
}

Texture2D<uint> g_tileActive : register(t2);      // CSSheetStep: 1 where the substeps run the tile (CSSheetTiles)
StructuredBuffer<uint> g_tileList : register(t3); // CSSheetStep: the tiles an indirect substep runs (SheetTilePack)
RWTexture2D<uint> g_tileMaxStep : register(u2);   // CSSheetStep: the last substep writes the greatest depth of each tile it runs (mm,
                                                  // float bits), over the events pass's: the resolve's test for dry glass

[numthreads(16, 16, 1)]
void CSSheetStep(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    uint steps = (uint)S.step.z;
    // The tile: on the first substep and on an even count's last every tile (the host dispatches the whole sheet), else the next of
    // the active list. A tile no water reaches only copies (step 5). The same for the whole group: every barrier below is reached by
    // all its threads.
    bool wholeSheet = U.index.x == 0u || (U.index.x + 1u == steps && (steps & 1u) == 0u);
    uint2 tile = wholeSheet ? gid.xy : SheetTileUnpack(g_tileList[gid.x]);
    bool active = !wholeSheet || g_tileActive.Load(int3(tile, 0)) != 0u;
    int2 origin = int2(tile) * kTile;
    bool edge = HaloOffGlass(origin);
    float dx = S.size.z, dy = S.size.w;
    float invDx = 1.0f / dx, invDy = 1.0f / dy;
    float invDx2 = invDx * invDx, invDy2 = invDy * invDy;
    float dt = S.step.x;
    float2 gt = GravityAlong();
    float gn = GravityAcross();
    float sigma = C.force4.x;
    if (gi == 0u) {
        gsClamped = 0u;
        gsCapped = 0u;
    }

    // 1. The depths of the tile and its halo (m; off the glass 0: it runs off, nothing comes in): each thread's own cell, then the
    // halo's cells shared out.
    if (active) {
        int2 to = origin + int2(gtid.xy);
        gsPool[kPoolH + (gtid.x + (uint)kHalo) + (gtid.y + (uint)kHalo) * (uint)kSide] = OnGlass(to) ? max(g_sheetIn.Load(int3(to, 0)).x, 0.0f) * 1e-3f : 0.0f;
        [loop] for (uint m = gi; m < kHaloCells; m += 256u) {
            int2 l = HaloCell(m);
            int2 tk = origin + l;
            gsPool[kPoolH + (uint)((l.x + kHalo) + (l.y + kHalo) * kSide)] = OnGlass(tk) ? max(g_sheetIn.Load(int3(tk, 0)).x, 0.0f) * 1e-3f : 0.0f;
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // 2. Per cell up to 2 away: the shear (the waves roughen deeper water: the skin friction grows with it), the receiver's
    // resistance (less where sheet water under the wet depth already lies), the pressure (Neumann at dry neighbours) and the
    // retraction of a thin edge or a hole site (not where the dirt pins the edge; the frame holds it: a neighbour off the glass
    // counts as wet, and the hole test averages the cells on the glass), and of a line one cell wide along itself. Only near water that
    // flows (a film of kSheetPrewetSheetDepth or more): elsewhere every face is 0.
    if (active) {
        [loop] for (uint k2 = gi; k2 < kRing2Count; k2 += 256u) {
            int cx2 = (int)(k2 % (uint)kRing2) - 2, cy2 = (int)(k2 / (uint)kRing2) - 2;
            int2 tk = origin + int2(cx2, cy2);
            float h = HS(cx2, cy2);
            float hE = HS(cx2 + 1, cy2), hW = HS(cx2 - 1, cy2), hN = HS(cx2, cy2 - 1), hS = HS(cx2, cy2 + 1);
            float2 tau = float2(0.0f, 0.0f);
            float res = 0.0f, p = 0.0f;
            float4 ret = float4(0.0f, 0.0f, 0.0f, 0.0f);
            if (max(max(h, hE), max(hW, max(hN, hS))) >= kSheetPrewetSheetDepth && OnGlass(tk)) {
                float4 cc = g_cell.Load(int3(tk, 0));
                tau = cc.xy * (1.0f + S.flow.y * smoothstep(0.05e-3f, 0.3e-3f, h)) + S.flow.zw;
                // (a cell a dewetting hole covers is the dry glass its receding line left: the trail film there does not prewet it - read as
                // damp, the film above a hole ran down into it at a tenth of the glass's resistance and flooded it ring after ring)
                res = SheetHolePacked(cc.w) ? cc.z : cc.z * SheetPrewetFactor(h);
                // The Courant cap's factor of a cell deeper than the safe depth, once for its four faces, kept where they do not read
                // (CellCourant, CourantAt): over the resistance at or over the wet depth, over the pressure under it.
                if (h > S.limits.z) {
                    float kept = -CellCourant(h, tau, gt);
                    if (h >= kSheetWetDepth) res = kept;
                    else p = kept;
                }
                if (h >= kSheetWetDepth) p = SheetPressure(h, hE, hW, hN, hS, invDx2, invDy2, sigma, gn, kSheetMobilityCap);
                // The 4 neighbours as the contact-line rules take them: one off the glass is wet (the frame holds the line).
                bool wE = hE >= kSheetWetDepth || !OnGlassIn(edge, tk + int2(1, 0)), wW = hW >= kSheetWetDepth || !OnGlassIn(edge, tk - int2(1, 0));
                bool wN = hN >= kSheetWetDepth || !OnGlassIn(edge, tk - int2(0, 1)), wS = hS >= kSheetWetDepth || !OnGlassIn(edge, tk + int2(0, 1));
                if (h < kSheetWetDepth) {
                    // Film-level water recedes only into the sheet proper (common/sheet_flux.hlsli SheetFilmPulls; the cells two away
                    // are in the halo).
                    wE = !OnGlassIn(edge, tk + int2(1, 0)) || SheetFilmPulls(hE, HS(cx2 + 2, cy2));
                    wW = !OnGlassIn(edge, tk - int2(1, 0)) || SheetFilmPulls(hW, HS(cx2 - 2, cy2));
                    wN = !OnGlassIn(edge, tk - int2(0, 1)) || SheetFilmPulls(hN, HS(cx2, cy2 - 2));
                    wS = !OnGlassIn(edge, tk + int2(0, 1)) || SheetFilmPulls(hS, HS(cx2, cy2 + 2));
                }
                if (SheetHolePacked(cc.w)) {
                    // A cell a dewetting hole covers (the events pass) pushes its water out, away from the hole's nucleus, into the rim
                    // (common/sheet_flux.hlsli SheetDewetPush): no retraction, no line of its own.
                    ret = SheetDewetPush(h, SheetHoleOutward(cc.w), SheetDewetSpeed(sigma));
                } else {
                    if (h > kSheetTrailDepth && h < kSheetPuddleDepth) {
                        // The hole test counts only for an interior cell the dirt does not pin (an edge recedes anyway).
                        bool pinned = SheetPinned(cc.w), hole = false;
                        if (wE && wW && wN && wS && !pinned) {
                            float mean = 0.0f, cells = 0.0f;
                            [unroll] for (int b = 1; b >= -1; --b) // rows from the bottom up, as the reference sums them
                                [unroll] for (int a = -1; a <= 1; ++a)
                                    if (OnGlassIn(edge, tk + int2(a, b))) {
                                        mean += HS(cx2 + a, cy2 + b);
                                        cells += 1.0f;
                                    }
                            mean /= max(cells, 1.0f); // the cell itself is on the glass
                            hole = SheetHoleSite(mean, length(tau), cc.w);
                        }
                        // (a neighbour off the glass is loaded as 0: wet for the frame rule, with no water along a line)
                        ret = SheetRetraction(h, hE, hW, hN, hS, wE, wW, wN, wS, pinned, hole, gt);
                    }
                    // A wet cell of a line one cell wide marks it in its zero retraction across the line (kLineMark): the capillary flux
                    // skips a face along such a line (SheetCapillaryFlux), with no more loads in the face pass.
                    if (h >= kSheetWetDepth) {
                        if (!wE && !wW) ret.x = kLineMark; // dry east and west: a line along y (its retraction has no x part)
                        if (!wN && !wS) ret.z = kLineMark; // dry north and south: a line along x
                    }
                }
            }
            gsPool[kPoolTau + 2u * k2] = tau.x;
            gsPool[kPoolTau + 2u * k2 + 1u] = tau.y;
            gsPool[kPoolRes + k2] = res;
            gsPool[kPoolP + k2] = p;
            gsPool[kPoolRet + 4u * k2] = ret.x;
            gsPool[kPoolRet + 4u * k2 + 1u] = ret.y;
            gsPool[kPoolRet + 4u * k2 + 2u] = ret.z;
            gsPool[kPoolRet + 4u * k2 + 3u] = ret.w;
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // 3. Every face touching the tile and its first ring, into registers (each thread takes at most three), then over the retraction
    // the faces have read.
    float face0 = 0.0f, face1 = 0.0f, face2 = 0.0f;
    if (active) {
        [loop] for (uint j3 = 0u; j3 < 3u; ++j3) {
            uint k3 = gi + 256u * j3;
            float f = 0.0f;
            if (k3 < kFaceCount) {
                f = FaceFluxX(origin, edge, (int)(k3 % (uint)kFaces) - 1, (int)(k3 / (uint)kFaces) - 1, gt, invDx);
            } else if (k3 < 2u * kFaceCount) {
                uint j = k3 - kFaceCount;
                f = FaceFluxY(origin, edge, (int)(j % (uint)kRing1) - 1, (int)(j / (uint)kRing1) - 1, gt, invDy);
            }
            if (j3 == 0u) face0 = f;
            else if (j3 == 1u) face1 = f;
            else face2 = f;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (active) {
        gsPool[kPoolFx + gi] = face0; // the x faces, then the y faces (kPoolFy = kPoolFx + kFaceCount)
        gsPool[kPoolFx + gi + 256u] = face1;
        if (gi + 512u < 2u * kFaceCount) gsPool[kPoolFx + gi + 512u] = face2;
    }
    GroupMemoryBarrierWithGroupSync();

    // 4. The limiter: what a cell would give over the substep, at most (1 - 2^-18) of what it holds (over the pressure, read by now).
    if (active) {
        [loop] for (uint k4 = gi; k4 < (uint)(kRing1 * kRing1); k4 += 256u) {
            int cx4 = (int)(k4 % (uint)kRing1) - 1, cy4 = (int)(k4 / (uint)kRing1) - 1;
            float fe = FaceX(FX(cx4 + 1, cy4)), fw = FaceX(FX(cx4, cy4)), fn = FaceY(FY(cx4, cy4)), fs = FaceY(FY(cx4, cy4 + 1));
            float outRate = (max(fe, 0.0f) + max(-fw, 0.0f)) * invDx + (max(fn, 0.0f) + max(-fs, 0.0f)) * invDy;
            gsPool[kPoolLam + k4] = SheetLimiter(HS(cx4, cy4), outRate, dt);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // 5. The update of the tile's cells: every face times its donor's factor.
    int lx = (int)gtid.x, ly = (int)gtid.y;
    int2 t = origin + int2(lx, ly);
    bool on = OnGlass(t);
    bool last = U.index.x + 1u >= steps;
    float cellArea = dx * dy;
    float4 own = on ? g_sheetIn.Load(int3(t, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f); // its turbidity goes back out with the update
    float4 sums = float4(0.0f, 0.0f, 0.0f, 0.0f); // nL in the sheet (last substep), wet cells (last), 0, nL clamped
    float4 edgeOut = float4(0.0f, 0.0f, 0.0f, 0.0f); // nL over the left, right, top and bottom edge (the boundary faces only give: >= 0)
    float2 edgeMoment = float2(0.0f, 0.0f);           // nL cm: the left and right outflow times the height of the cell's centre
    float2 peaks = float2(0.0f, 0.0f);            // um of the deepest cell (last), the greatest characteristic rate (1/s)
    // The rate the next substep moves the cell at (1/s): its characteristic rate, held to kSheetCourantCap / dt by the Courant cap where it
    // works (deeper than the host's safe depth); and whether the cap holds it.
    float realized = 0.0f;
    bool capped = false;
    if (active && on) {
        float h = HS(lx, ly);
        float fe = FaceX(FX(lx + 1, ly));
        fe *= LamAt(fe > 0.0f ? R1(lx, ly) : R1(lx + 1, ly));
        float fw = FaceX(FX(lx, ly));
        fw *= LamAt(fw > 0.0f ? R1(lx - 1, ly) : R1(lx, ly));
        float fn = FaceY(FY(lx, ly));
        fn *= LamAt(fn > 0.0f ? R1(lx, ly) : R1(lx, ly - 1));
        float fs = FaceY(FY(lx, ly + 1));
        fs *= LamAt(fs > 0.0f ? R1(lx, ly + 1) : R1(lx, ly));
        float hNew = h - dt * ((fe - fw) * invDx + (fn - fs) * invDy);
        if (hNew < 0.0f) { // never with the limiter: booked as made water (ledger word 13) if float rounding ever got through
            sums.w = -hNew * cellArea * 1e12f;
            hNew = 0.0f;
            gsClamped = 1u;
        }
        // What leaves over the glass's edges (the EO flux against an empty cell carries it out at its own speed), by edge: left is the
        // glass's x < 0 (texture column 0), top the texture's row 0. A boundary face has an empty cell outside, so it only gives.
        if (t.x == 0) edgeOut.x = max(-fw * dy * dt, 0.0f) * 1e12f;
        if (t.x == (int)S.size.x - 1) edgeOut.y = max(fe * dy * dt, 0.0f) * 1e12f;
        if (t.y == 0) edgeOut.z = max(fn * dx * dt, 0.0f) * 1e12f;
        if (t.y == (int)S.size.y - 1) edgeOut.w = max(-fs * dx * dt, 0.0f) * 1e12f;
        edgeMoment = edgeOut.xy * ((1.0f - ((float)t.y + 0.5f) / S.size.y) * C.glass.y * 100.0f);
        // The film's characteristic rate (every substep: the step rule takes the greatest) and its mean velocity, from its own shear.
        // Only the last substep's velocity is ever read (the rendering, the waves' clock, the next frame's beads), so the others write
        // none. A cell with no water has neither (SheetCellRate is 0 at h = 0).
        float2 u = float2(0.0f, 0.0f);
        bool first = U.index.x == 0u;
        [branch] if (hNew > 0.0f || (first && h > 0.0f)) {
            int c2 = R2(lx, ly);
            SheetFace cx = SheetFaceCoeffs(TauX(c2), gt.x, kSheetMobilityCap, kSheetSpeedCap);
            SheetFace cy = SheetFaceCoeffs(TauY(c2), gt.y, kSheetMobilityCap, kSheetSpeedCap);
            if (last && hNew >= kSheetWetDepth) u = float2(SheetVelocity(hNew, cx), SheetVelocity(hNew, cy));
            peaks.y = SheetCellRate(hNew, cx, cy, invDx, invDy);
            capped = hNew > S.limits.z && peaks.y * dt > kSheetCourantCap;
            realized = capped ? kSheetCourantCap / dt : peaks.y;
            if (first) {
                // The frame's first substep moved the water from the events pass's state - its deposit, the drops that joined: that rate
                // too (the review's R4S-7), held as the Courant cap held the cell (step 2 worked its factor out from this depth).
                float rate0 = SheetCellRate(h, cx, cy, invDx, invDy);
                peaks.y = max(peaks.y, rate0);
                realized = max(realized, h > S.limits.z && rate0 * dt > kSheetCourantCap ? kSheetCourantCap / dt : rate0);
            }
        }
        if (last) {
            sums.x = hNew * cellArea * 1e12f;
            sums.y = hNew >= kSheetWetDepth ? 1.0f : 0.0f;
            peaks.x = hNew * 1e6f;
        }
        g_sheetOut[t] = float4(hNew * 1000.0f, u, own.w);
    } else if (!active && on) {
        // A tile no water reaches this frame (CSSheetTiles): every face of it is 0 in every substep, so each substep would only write
        // its cells' depth back through the substep's m -> mm round trip with no velocity (none of them is wet), and the last would add
        // their water and deepest cell to the ledger, each its rate. The first substep runs those round trips at once, writes the
        // frame's last value and books the tile; an even count's last substep, which writes the other texture, copies the value over.
        uint trips = U.index.x == 0u ? steps : 0u;
        float mm = own.x, hm = 0.0f, rate = 0.0f;
        // (no wet cell next to any of them: the air's and the spray's shear are 0 there, as step 2 leaves it)
        SheetFace stillX = SheetFaceCoeffs(0.0f, gt.x, kSheetMobilityCap, kSheetSpeedCap);
        SheetFace stillY = SheetFaceCoeffs(0.0f, gt.y, kSheetMobilityCap, kSheetSpeedCap);
        // The two multiplies are the substep's load and store of the depth and must round as they do there. Each result passes an
        // integer OR with U.index.y, always 0, which the compiler cannot see through: it folded them into x 1 otherwise, and the
        // depths drifted from the substeps' by a float ulp a substep (marking them precise made fxc treat most of the kernel as
        // precise, which changed the wet tiles' rounding instead).
        [loop] for (uint k5 = 0u; k5 < trips; ++k5) {
            hm = asfloat(asuint(max(mm, 0.0f) * 1e-3f) | U.index.y);
            if (hm > 0.0f) rate = max(rate, SheetCellRate(hm, stillX, stillY, invDx, invDy));
            mm = asfloat(asuint(hm * 1000.0f) | U.index.y);
        }
        if (U.index.x == 0u) {
            peaks.y = rate;
            realized = rate; // (no wet cell near: far from the cap)
            sums.x = hm * cellArea * 1e12f;
            sums.y = hm >= kSheetWetDepth ? 1.0f : 0.0f;
            peaks.x = hm * 1e6f;
        }
        g_sheetOut[t] = float4(mm, 0.0f, 0.0f, own.w);
    }
    GroupMemoryBarrierWithGroupSync(); // every thread has read its faces, factors, shear and depth: the pool takes the ledger's sums

    // The ledger: the group's sums and peaks, two levels of sixteen in the order the words have always been summed in, one atomic per
    // word. A group reduces only what it books (the same for all its threads): the rate on every substep it runs; its state - water,
    // wet cells, deepest cell - on the last substep, a skipped tile on the first; the edges' outflow on a tile at the glass's edge; the
    // clamped water when a cell clamped.
    bool bookState = active ? last : U.index.x == 0u;
    bool bookRate = active || U.index.x == 0u;
    bool bookClamp = gsClamped != 0u;
    if (capped) InterlockedAdd(gsCapped, 1u); // (read after the barriers below)
    gsPool[768u + gi] = peaks.y;
    gsPool[2816u + gi] = realized;
    if (bookState) {
        gsPool[gi] = sums.x;
        gsPool[256u + gi] = sums.y;
        gsPool[512u + gi] = peaks.x;
    }
    if (bookClamp) gsPool[1024u + gi] = sums.w;
    if (edge) {
        gsPool[1280u + gi] = edgeOut.x;
        gsPool[1536u + gi] = edgeOut.y;
        gsPool[1792u + gi] = edgeOut.z;
        gsPool[2048u + gi] = edgeOut.w;
        gsPool[2304u + gi] = edgeMoment.x;
        gsPool[2560u + gi] = edgeMoment.y;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi < 16u) {
        uint c0 = gi * 16u;
        float rate = 0.0f, moved = 0.0f;
        [unroll] for (uint j = 0; j < 16u; ++j) {
            rate = max(rate, gsPool[768u + c0 + j]);
            moved = max(moved, gsPool[2816u + c0 + j]);
        }
        gsPool[768u + c0] = rate;
        gsPool[2816u + c0] = moved;
        if (bookState) {
            float water = 0.0f, wet = 0.0f, depth = 0.0f;
            [unroll] for (uint j = 0; j < 16u; ++j) {
                water += gsPool[c0 + j];
                wet += gsPool[256u + c0 + j];
                depth = max(depth, gsPool[512u + c0 + j]);
            }
            gsPool[c0] = water;
            gsPool[256u + c0] = wet;
            gsPool[512u + c0] = depth;
        }
        if (bookClamp) {
            float clamped = 0.0f;
            [unroll] for (uint j = 0; j < 16u; ++j) clamped += gsPool[1024u + c0 + j];
            gsPool[1024u + c0] = clamped;
        }
        if (edge) {
            float4 e = float4(0.0f, 0.0f, 0.0f, 0.0f);
            float2 em = float2(0.0f, 0.0f);
            [unroll] for (uint j = 0; j < 16u; ++j) {
                uint c = c0 + j;
                e += float4(gsPool[1280u + c], gsPool[1536u + c], gsPool[1792u + c], gsPool[2048u + c]);
                em += float2(gsPool[2304u + c], gsPool[2560u + c]);
            }
            gsPool[1280u + c0] = e.x;
            gsPool[1536u + c0] = e.y;
            gsPool[1792u + c0] = e.z;
            gsPool[2048u + c0] = e.w;
            gsPool[2304u + c0] = em.x;
            gsPool[2560u + c0] = em.y;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u) {
        uint group = tile.y * (((uint)S.size.x + 15u) / 16u) + tile.x;
        uint seed = rr_hash(asuint(S.breakup.x) + U.index.x * 0x9E3779B9u);
        uint was;
        if (bookRate) {
            float rate = 0.0f, moved = 0.0f;
            [unroll] for (uint j = 0; j < 16u; ++j) {
                rate = max(rate, gsPool[768u + j * 16u]);
                moved = max(moved, gsPool[2816u + j * 16u]);
            }
            g_ledger.InterlockedMax(4u * kLedgerMaxRate, asuint(rate), was); // a non-negative float keeps its order as uint
            g_ledger.InterlockedMax(4u * kLedgerRealizedRate, asuint(moved), was);
        }
        if (gsCapped > 0u) g_ledger.InterlockedAdd(4u * kLedgerCourantCapped, gsCapped);
        if (bookState) {
            // (a tile the substeps skip books on the first substep what the last would have: its water with the last's rounding)
            float water = 0.0f, wet = 0.0f, depth = 0.0f;
            [unroll] for (uint j = 0; j < 16u; ++j) {
                water += gsPool[j * 16u];
                wet += gsPool[256u + j * 16u];
                depth = max(depth, gsPool[512u + j * 16u]);
            }
            uint stateSeed = active ? seed : rr_hash(asuint(S.breakup.x) + (steps - 1u) * 0x9E3779B9u);
            g_ledger.InterlockedAdd(4u * kLedgerVolume, LedgerNl(water, group, kLedgerVolume, stateSeed));
            g_ledger.InterlockedAdd(4u * kLedgerWetCells, (uint)(wet + 0.5f));
            g_ledger.InterlockedMax(4u * kLedgerMaxDepth, (uint)(depth + 0.5f), was);
            // The resolve's test for dry glass (shaders/splat.hlsl): the tile's greatest depth after the frame (mm), over the events
            // pass's (a skipped tile keeps that one: nothing changed it).
            if (active) g_tileMaxStep[tile] = asuint(depth * 1e-3f);
        }
        if (bookClamp) {
            float clamped = 0.0f;
            [unroll] for (uint j = 0; j < 16u; ++j) clamped += gsPool[1024u + j * 16u];
            g_ledger.InterlockedAdd(4u * kLedgerClamped, LedgerNl(clamped, group, kLedgerClamped, seed));
        }
        // Over the edges: one word per edge, and word 11 their sum, so that it holds exactly what the four hold. Only the groups on an
        // edge have anything to add (a skipped tile has none).
        float4 e = float4(0.0f, 0.0f, 0.0f, 0.0f);
        float2 em = float2(0.0f, 0.0f);
        if (edge) {
            [unroll] for (uint j = 0; j < 16u; ++j) {
                uint c = j * 16u;
                e += float4(gsPool[1280u + c], gsPool[1536u + c], gsPool[1792u + c], gsPool[2048u + c]);
                em += float2(gsPool[2304u + c], gsPool[2560u + c]);
            }
        }
        if (any(e > 0.0f)) {
            uint left = LedgerNl(e.x, group, kLedgerOutLeft, seed), right = LedgerNl(e.y, group, kLedgerOutRight, seed);
            uint top = LedgerNl(e.z, group, kLedgerOutTop, seed), bottom = LedgerNl(e.w, group, kLedgerOutBottom, seed);
            if (left > 0u) {
                g_ledger.InterlockedAdd(4u * kLedgerOutLeft, left);
                g_ledger.InterlockedAdd(4u * kLedgerOutLeftMoment, LedgerNl(em.x, group, kLedgerOutLeftMoment, seed));
            }
            if (right > 0u) {
                g_ledger.InterlockedAdd(4u * kLedgerOutRight, right);
                g_ledger.InterlockedAdd(4u * kLedgerOutRightMoment, LedgerNl(em.y, group, kLedgerOutRightMoment, seed));
            }
            if (top > 0u) g_ledger.InterlockedAdd(4u * kLedgerOutTop, top);
            if (bottom > 0u) g_ledger.InterlockedAdd(4u * kLedgerOutBottom, bottom);
            g_ledger.InterlockedAdd(4u * kLedgerOut, left + right + top + bottom);
        }
    }
}

// ------------------------------------------------------------------ CSSheetWaves: the waves' clock, once per pane and frame
// The waves the sheet's surface is drawn with (common/sheet_surface.hlsli) run at one speed over the pane: the roll waves at
// kSheetRollSpeedGain times the speed of its water over kSheetRollFromMm, the capillary ripples, which run on all of it, at
// kSheetRippleSpeedGain times that of its wet water - the RMS speed weighted by depth, which leans to the fast water where the waves
// show (rain_lab spray_truck_80 at pass + 0.4 s: RMS 0.125 m/s, mean 0.090, 90th percentile 0.210; with the mean the water ran faster
// than the crests in 28 % of the measured windows). The weights stop at the roll waves' cap (kSheetRollCapMm): a blade's band at the
// shed depth or a runner's footprint, a few cells of millimetres, set the whole pane's crests running (the review's D). One group reads
// every other cell of every other row; thread 0 lets the speeds follow the sheet's over kSheetWaveSpeedMemory and carries the travels
// over this frame's sheet time (its substeps: slow motion included) - the ripples their true travel (SheetRippleFrameStep: the resolve
// draws them at what a frame's exposure keeps of it and spreads the rest as the sheet's sub-texel roughness; capped at 1.8 mm a frame they
// crawled slower than the water they ride at 15-60 Hz, the review's R4S-1), the roll waves their true travel up to kSheetRollExposureMax
// exposure samples (SheetRollFrameStep: the resolve draws them at as many times within the frame and averages them, so that at 15 Hz
// they still outrun the water; the review's RV3-5) - and the craters' clock of a fresh hit (SheetImpacts) over the same time. After the
// frame's substeps, before the resolve (the host's RunSimulation; never on a frame the solver stops: nothing runs then).
RWStructuredBuffer<float4> g_wavesOut : register(u0); // CSSheetWaves: [0] x, y the roll waves' and the ripples' travel (mm), z, w their
                                                      // speeds (m/s); [1] x, y how far each ran this frame (mm, their true travel up to
                                                      // the roll waves' samples: the resolve draws a kind at what a frame's exposure keeps
                                                      // of it, common/sheet_surface.hlsli SheetWaveSteady and SheetRollExposureSamples),
                                                      // z the craters' clock (s, under kSheetImpactLoop), w the frame's sheet time (s: the
                                                      // craters' exposure, SheetImpacts)
static const uint kWaveThreads = 1024u;
groupshared float4 gsWave[kWaveThreads];

[numthreads(1024, 1, 1)]
void CSSheetWaves(uint gi : SV_GroupIndex) {
    uint w = ((uint)S.size.x + 1u) / 2u, n = w * (((uint)S.size.y + 1u) / 2u);
    float wetMm = kSheetWetDepth * 1000.0f;
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f); // depth x speed^2 and depth (mm m^2/s^2, mm): of the roll waves' water, of the ripples'
    for (uint k = gi; k < n; k += kWaveThreads) {
        float4 c = g_sheetIn.Load(int3(2u * (k % w), 2u * (k / w), 0));
        float sp2 = dot(c.yz, c.yz);
        float weight = min(c.x, kSheetRollCapMm);
        if (c.x >= kSheetRollFromMm) sum.xy += float2(weight * sp2, weight);
        if (c.x >= wetMm) sum.zw += float2(weight * sp2, weight);
    }
    gsWave[gi] = sum;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint s = kWaveThreads / 2u; s > 0u; s >>= 1u) {
        if (gi < s) gsWave[gi] += gsWave[gi + s];
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0u) {
        float4 was = g_wavesOut[0];
        float4 total = gsWave[0];
        float keep = exp(-S.step.y / kSheetWaveSpeedMemory);
        float roll = total.y > 0.0f ? kSheetRollSpeedGain * sqrt(total.x / total.y) : was.z; // no such water: the waves keep their speed
        float ripple = total.w > 0.0f ? kSheetRippleSpeedGain * sqrt(total.z / total.w) : was.w;
        float4 now;
        now.z = lerp(roll, was.z, keep);
        now.w = lerp(ripple, was.w, keep);
        float seconds = S.step.x * S.step.z; // the sheet's time this frame
        float rollStep = SheetRollFrameStep(now.z, seconds);
        float rippleStep = SheetRippleFrameStep(now.w, seconds);
        now.x = SheetWaveCarry(was.x, rollStep);
        now.y = SheetWaveCarry(was.y, rippleStep);
        float impacts = g_wavesOut[1].z + seconds;
        g_wavesOut[0] = now;
        g_wavesOut[1] = float4(rollStep, rippleStep, impacts - kSheetImpactLoop * floor(impacts / kSheetImpactLoop), max(seconds, 0.0f));
    }
}
