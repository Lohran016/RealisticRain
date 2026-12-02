// entries: cs:CSInit=sim_init cs:CSHashClear=sim_hash_clear cs:CSHashInsert=sim_hash_insert cs:CSMergeFind=sim_merge_find cs:CSMergeApply=sim_merge_apply cs:CSUpdate=sim_update
// Particle simulation of the drops on the windshield (glass space, metres). One thread per drop.
#include "common/sim_shared.hlsli"
#include "common/drop_physics.hlsli"
#include "common/random.hlsli"
#include "common/blade.hlsli"
#include "common/streaks.hlsli"

cbuffer SimCB : register(b0) { SimConstants C; };

RWStructuredBuffer<Drop> g_drops : register(u0);
AppendStructuredBuffer<uint> g_freeAppend : register(u1);
RWBuffer<uint> g_cellHead : register(u2);
RWBuffer<uint> g_cellNext : register(u3);
RWBuffer<uint> g_mergeTarget : register(u4);
RWStructuredBuffer<MergeAccum> g_accum : register(u5);
AppendStructuredBuffer<SpawnRecord> g_gpuSpawnOut : register(u6);
RWByteAddressBuffer g_stats : register(u7);

StructuredBuffer<SpawnRecord> g_cpuSpawns : register(t0);
StructuredBuffer<SpawnRecord> g_gpuSpawnsIn : register(t1);
Texture2D<float2> g_field : register(t2); // x film thickness (um), y micro-droplet density
StructuredBuffer<float4> g_wiperState : register(t3); // the game's blades tracked this frame (shaders/wiper.hlsl)
Texture2D<uint> g_moving : register(t4); // windshield: where the game's blades were last frame (bit0 moving contact, wiper.hlsl)
// Windshield: per arm its strokes, then its bow wave's load (CSWipeStrokes, last frame's) - a worn blade's hops (ChatterSkip).
StructuredBuffer<float4> g_wipeArms : register(t5);
SamplerState g_linearClamp : register(s0);

static const uint kInvalid = 0xFFFFFFFFu;
// The water a wiper blade pushes lies along its wet rubber edge: drops it carries join through the meniscus on that edge
// a few millimetres before their caps touch (with drops of a few millimetres, under the 12 mm hash cell the merge search
// covers), and the bow wave they make is a ridge along the blade (drawn stretched along it, not along the sweep).
static const float kBladeBridge = 0.006f; // m
static const float kRidgeElongation = 1.0f;
// A carried drop still within this of its blade's rubber, in front of it, rides on with the blade (the wiper wall below).
static const float kRideReach = 0.05f; // m
// The bow wave is one meniscus along the rubber, and what a reversal lays down is a ridge along the stroke's end: water
// spread along a line, not gathered in lumps. Its parts join along the line only up to a bead of kBankBead (common/
// sim_shared.hlsli: 4 uL; the sheet's bow-wave drops are born no larger than twice it), and a carried bead that grows twice as
// large spreads half of itself along the blade.
// Laid down (the blade reversed or stopped), the line is water the blade was sliding along a wet band: its contact line is
// already moving and the glass under it is wet, so it runs down at once instead of waiting, pinned, until rain has fed
// its beads past what slides on the pane (about 9 uL on a dry 7 deg windshield: a 4 uL bead stayed put for seconds -
// "a palheta sai, a água fica parada e depois de um tempinho cai", seen with slow wipers). Its beads join along the line
// up to kLaidBead, enough to run, still a row of beads rather than lumps. d.lobe.w counts the bead's freshness down from
// kFreshBank (common/sim_shared.hlsli: 0.7 s) while no blade carries it; it is laid once kLaidAfter has passed (longer than a
// slow blade's flicker of the carried state between frames), and wet-tracked until its freshness runs out.
static const float kLaidBead = 12.0f; // uL
static const float kLaidAfter = 0.1f; // s
// What a blade has carried (kDropBank) joins other such water only up to the size of a runner: the line a blade leaves,
// carried up the glass by the air, used to join drop by drop into one body of hundreds of microlitres (millilitres in heavy
// rain) that gravity then pulled down at once, sweeping the rest of the column into a blob ("em um certo momento elas se
// juntam viram um blob e caem de uma vez", 2026-10-29). The reference look's drops never coalesce at all; rain drops here still join
// freely, and blade water joins rain drops. Capping every drop instead left millilitres the blade had heaped at a stroke
// end standing as a pile of beads (rain_lab wipers: 116 mL in 21,000 drops).
static const float kBankRun = 20.0f; // uL
// A blade's bow wave holds so much water per millimetre of rubber; the rest spills over the blade or is flung off it and
// is not carried on (the reference look keeps almost none of the water its blades sweep). Light rain never fills it (the line laid at
// the top of a stroke, ~0.1 mL per arm); heavy rain used to heap tens of millilitres at the stroke ends.
static const float kRidgeLoad = 1.0f; // uL per mm of blade
// Carried, laid down as a ridge, or just spread off a carried bead (a fresh GPU spawn).
bool InBank(Drop d) {
    return (d.flags & kDropCarried) != 0u || dot(d.morph, d.morph) > 0.09f || ((d.flags & kDropSecondary) != 0u && d.age < 0.1f);
}
// Laid down by a blade a moment ago (see kLaidBead): its beads are still one liquid line, joined across the gaps the
// blade's bridge spanned, and they run.
bool Laid(Drop d) { return (d.flags & kDropCarried) == 0u && d.lobe.w > 0.0f && d.lobe.w <= kFreshBank - kLaidAfter; }

DropForceParams LoadForces() {
    DropForceParams f;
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
    f.surfaceTension = C.force4.x;
    f.retentionK = C.force4.y;
    f.hysteresis = C.force4.z;
    f.windDragK = C.force4.w;
    f.frictionBeta = C.force5.x;
    f.stopRatio = C.force5.y;
    f.rewetGain = C.force5.z;
    f.vibration = C.force5.w;
    f.contactAngle = C.force6.x;
    f.relaxTime = C.force6.y;
    f.maxSpeed = C.force6.z;
    return f;
}

bool Alive(Drop d) { return (d.flags & kDropAlive) != 0 && d.volume > 0.0f; }

// "One water" (the design notes, stage I; C.view.z, off until the user has judged it). The sheet a hard impact leaves
// is water like the rest: it holds what landed, takes in the drops it lands on and the ones that land on it, is taken by a drop that
// runs through it and by a newer sheet that lands over it, and what is left of it at the end of its life draws together into a bead
// where it lay. Until 2026-11-15 it was a picture only - its water went to the whole pane's film, and nothing on the glass met it:
// "as gotas que caem e se espalham no vidro não são reais, elas não interagem com as gotas e vice versa" (the user).
bool OneWater() { return C.view.z > 0.5f; }
// C.view.w, bits: 1 a held drop the air loads is drawn leaning downstream (CSUpdate, AirLoadStretch), 2 a stretched drop is drawn
// with a tail (shaders/splat.hlsl). Both off until 2026-11-16 (SimOverrides::airStretch, dropTail).
bool AirStretch() { return ((uint)(C.view.w + 0.5f) & 1u) != 0u; }
// How far a sheet reaches from its middle (m) once it has opened, as it is drawn (shaders/splat.hlsl SheetVertex; its mark's
// stretch and the fingers of its rim left out).
float SheetReach(Drop d) { return d.sheet.x * (0.8f + 0.35f * sqrt(saturate(d.age / kSheetLife))); }

// The shape a drop landed with lasts while its contact line stays put; where the line moves the drop keeps `keep` of it
// and takes the glass's equilibrium shape for the rest.
void RelaxLanding(inout Drop d, float keep, float theta) {
    d.mark *= keep;
    d.star *= keep;
    if (d.theta > 0.0f) d.theta = lerp(theta, d.theta, keep);
}

uint2 CellOf(float2 pos) {
    float2 g = float2((pos.x + 0.5f * C.glass.x) * C.grid.y, pos.y * C.grid.y);
    return uint2(clamp(g, float2(0.0f, 0.0f), C.grid.zw - 1.0f));
}
uint CellIndex(uint2 c) { return c.y * (uint)C.grid.z + c.x; }

float2 GlassToFieldUv(float2 pos) { return float2(pos.x / C.glass.x + 0.5f, 1.0f - pos.y / C.glass.y); }

// Microscopic heterogeneity of real glass: smooth value noise around 1 (physics: pinning sites, dirt, scratches).
float PinNoise(float2 pos) {
    float2 p = pos * C.drop2.x;
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    uint2 ii = uint2(int2(i) + int2(4096, 4096));
    float a = rr_unorm(rr_hash2(ii.x, ii.y));
    float b = rr_unorm(rr_hash2(ii.x + 1u, ii.y));
    float c = rr_unorm(rr_hash2(ii.x, ii.y + 1u));
    float d = rr_unorm(rr_hash2(ii.x + 1u, ii.y + 1u));
    float n = lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
    return 1.0f + C.drop1.w * (n * 2.0f - 1.0f);
}

// Wettability of real glass over centimetres (traffic film, wax, old wiper arcs): the equilibrium contact angle varies,
// and the unbalanced Young force over a drop's contact disc, F = gamma pi a^2 grad(cos theta), pulls it toward the more
// wettable side. Runners meander and find each other's paths instead of running straight between pinning sites.
// A 2 mm drop on a +-0.12 variation over ~17 mm cells feels ~1e-5 N against ~1e-4 N of weight: a few degrees, much
// more near the threshold of sliding.
static const float kWettabilityScale = 60.0f;     // 1/m
static const float kWettabilityAmplitude = 0.12f; // +- cos theta
float WettabilityNoise(float2 pos) {
    float2 p = pos * kWettabilityScale;
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    uint2 ii = uint2(int2(i) + int2(8192, 12288)); // a field independent of the pinning noise
    float a = rr_unorm(rr_hash2(ii.x, ii.y));
    float b = rr_unorm(rr_hash2(ii.x + 1u, ii.y));
    float c = rr_unorm(rr_hash2(ii.x, ii.y + 1u));
    float d = rr_unorm(rr_hash2(ii.x + 1u, ii.y + 1u));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y) * 2.0f - 1.0f;
}
float2 WettabilityForce(float2 pos, float aMm, float surfaceTension) {
    const float e = 0.002f; // m
    float2 grad = float2(WettabilityNoise(pos + float2(e, 0.0f)) - WettabilityNoise(pos - float2(e, 0.0f)),
                         WettabilityNoise(pos + float2(0.0f, e)) - WettabilityNoise(pos - float2(0.0f, e))) / (2.0f * e);
    float a = aMm * 1e-3f;
    return surfaceTension * 3.14159265f * a * a * kWettabilityAmplitude * grad;
}

void Kill(uint i) {
    Drop d = g_drops[i];
    d.volume = 0.0f;
    d.flags = 0u;
    g_drops[i] = d;
    g_freeAppend.Append(i);
}

// ------------------------------------------------------------------ CSInit: every slot dead and free
[numthreads(64, 1, 1)]
void CSInit(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= C.counts.x) return;
    Drop d = (Drop)0;
    g_drops[i] = d;
    g_freeAppend.Append(i);
    MergeAccum z = (MergeAccum)0;
    g_accum[i] = z;
    g_mergeTarget[i] = kInvalid;
}

// ------------------------------------------------------------------ spatial hash
[numthreads(256, 1, 1)]
void CSHashClear(uint3 id : SV_DispatchThreadID) {
    uint cells = (uint)(C.grid.z * C.grid.w);
    if (id.x < cells) g_cellHead[id.x] = kInvalid;
}

[numthreads(64, 1, 1)]
void CSHashInsert(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= C.counts.x) return;
    Drop d = g_drops[i];
    g_mergeTarget[i] = kInvalid;
    // (a sheet is in the grid only as water like the rest: OneWater)
    if (!Alive(d) || ((d.flags & kDropSheet) != 0u && !OneWater())) return;
    uint prev;
    InterlockedExchange(g_cellHead[CellIndex(CellOf(d.pos))], i, prev);
    g_cellNext[i] = prev;
}

// Half-extent of a drop's footprint in direction u (unit): the ellipse it is drawn as (shaders/splat.hlsl) - longer along
// its motion while it slides, or along the blade while a wiper carries it - so drops merge when the shapes seen meet.
float FootprintExtent(Drop d, float a, float2 u) {
    float s = max(d.stretch, 1.0f);
    float speed = length(d.vel);
    float2 dir = speed > 1e-4f ? d.vel / speed : float2(0.0f, -1.0f);
    // (a held drop the air stretches lies along the air: as it is drawn, splat.hlsl VSHeight)
    if (speed <= 1e-4f && s > 1.02f && AirStretch()) {
        float2 air = AirVelocityAt(d.pos, LoadForces());
        float airLen = length(air);
        if (airLen > 0.1f) dir = air / airLen;
    }
    float along = a * pow(s, 0.65f), across = a / pow(s, 0.35f);
    float2 shape = d.morph + d.mark;
    float m = length(shape);
    if (m > max(s - 1.0f, 0.02f)) {
        dir = shape / m;
        along = a * sqrt(1.0f + m);
        across = a / sqrt(1.0f + m);
    }
    float x = dot(u, dir) / along, y = (u.x * dir.y - u.y * dir.x) / across;
    return rsqrt(max(x * x + y * y, 1e-12f));
}

// Distance from point p to the segment travelled by a drop during this substep (catches fast drops sweeping others).
float SegmentDistance(float2 p, float2 a, float2 b) {
    float2 ab = b - a;
    float t = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-12f));
    return length(p - (a + ab * t));
}

[numthreads(64, 1, 1)]
void CSMergeFind(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= C.counts.x) return;
    Drop d = g_drops[i];
    bool sheetD = (d.flags & kDropSheet) != 0u;
    if (!Alive(d) || (sheetD && !OneWater())) return;
    float theta = C.force6.x;
    float ai = ContactRadiusMm(d.volume, DropTheta(d, theta)) * 1e-3f;
    float2 segStart = d.pos - d.vel * C.glass.z;
    // Drops shed behind a moving drop (pearls, the rear of a breakup) are placed beyond the way it swept in a substep, so
    // a fast drop collects the drops it runs over without at once taking back what it has just left.
    int2 c = int2(CellOf(d.pos));
    uint best = kInvalid;
    float bestVol = 0.0f;
    // (what a sheet and a drop, or two sheets, do to each other - OneWater: the best of these goes before a drop's own merge)
    uint bestSheet = kInvalid;
    float bestSheetKey = -1.0f;
    [loop] for (int dy = -1; dy <= 1; ++dy) {
        [loop] for (int dx = -1; dx <= 1; ++dx) {
            int2 cc = c + int2(dx, dy);
            if (cc.x < 0 || cc.y < 0 || cc.x >= (int)C.grid.z || cc.y >= (int)C.grid.w) continue;
            uint j = g_cellHead[CellIndex(uint2(cc))];
            uint guard = 0;
            [loop] while (j != kInvalid && guard < 64) {
                ++guard;
                if (j != i) {
                    Drop o = g_drops[j];
                    bool sheetO = (o.flags & kDropSheet) != 0u;
                    [branch] if (sheetD || sheetO) {
                        float sepS = length(o.pos - d.pos);
                        float key = -1.0f;
                        if (sheetD && sheetO) {
                            // An older sheet under a newer one is one body with it: the newer's.
                            if (o.age + 0.03f < d.age && sepS < 0.6f * (SheetReach(d) + SheetReach(o))) key = 1000.0f - o.age;
                        } else if (sheetD) {
                            // A drop running through it takes its water.
                            float ao = ContactRadiusMm(o.volume, DropTheta(o, theta)) * 1e-3f;
                            if ((o.flags & kDropSliding) != 0u && (o.flags & kDropCarried) == 0u && dot(o.vel, o.vel) > 4e-4f &&
                                sepS < 0.8f * SheetReach(d) + ao)
                                key = o.volume;
                        } else {
                            // A drop the sheet landed on, or one that has just landed on the sheet, is part of it - but for the bead
                            // the same impact left at its middle (the same seed): the sheet's water joins that one when it draws
                            // together.
                            bool resting = (d.flags & (kDropSliding | kDropCarried)) == 0u;
                            bool sameImpact = (d.flags >> 8u) == (o.flags >> 8u);
                            if (resting && !sameImpact && (o.age < 0.1f || d.age < 0.05f) && sepS < 0.9f * SheetReach(o)) key = 1000.0f - o.age;
                        }
                        if (key > bestSheetKey) {
                            bestSheetKey = key;
                            bestSheet = j;
                        }
                    }
                    bool dominates = !sheetD && !sheetO && (o.volume > d.volume || (o.volume == d.volume && j < i));
                    if (dominates && o.volume > bestVol) {
                        float aj = ContactRadiusMm(o.volume, DropTheta(o, theta)) * 1e-3f;
                        float2 sep = o.pos - d.pos;
                        float sepLen = length(sep);
                        float2 u = sepLen > 1e-7f ? sep / sepLen : float2(0.0f, 1.0f);
                        float reach = FootprintExtent(d, ai, u) + FootprintExtent(o, aj, u);
                        // A drop just shed (pearl, wiper deposit: secondary and a few frames old) is not taken back by
                        // the way its parent swept before it was shed: only the shapes as they lie now count.
                        bool fresh = ((d.flags | o.flags) & kDropSecondary) != 0u && min(d.age, o.age) < 0.05f;
                        float dist = fresh ? sepLen
                                           : min(min(sepLen, SegmentDistance(o.pos, segStart, d.pos)),
                                                 SegmentDistance(d.pos, o.pos - o.vel * C.glass.z, o.pos));
                        bool laidPair = Laid(d) && Laid(o);
                        float bridge = (d.flags & o.flags & kDropCarried) != 0u || laidPair ? kBladeBridge : 0.0f;
                        float bankCap = laidPair ? kLaidBead : kBankBead;
                        bool bankFull = ((InBank(d) && InBank(o)) || laidPair) && d.volume + o.volume > bankCap;
                        bool runFull = (d.flags & o.flags & kDropBank) != 0u && d.volume + o.volume > kBankRun;
                        if (dist < C.drop1.z * reach + bridge && !bankFull && !runFull) {
                            best = j;
                            bestVol = o.volume;
                        }
                    }
                }
                j = g_cellNext[j];
            }
        }
    }
    g_mergeTarget[i] = bestSheet != kInvalid ? bestSheet : best;
}

[numthreads(64, 1, 1)]
void CSMergeApply(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= C.counts.x) return;
    uint t = g_mergeTarget[i];
    if (t == kInvalid) return;
    // A cluster of touching drops joins as one: each drop's target leads through larger and larger drops (a strict order,
    // volume then index, so no cycles) to the one that merges into nothing, and every drop of the chain goes into it.
    [loop] for (uint hop = 0u; hop < 32u; ++hop) {
        uint next = g_mergeTarget[t];
        if (next == kInvalid) break;
        t = next;
    }
    if (g_mergeTarget[t] != kInvalid) return; // a longer chain finishes in the next substep
    Drop d = g_drops[i];
    Drop target = g_drops[t];
    if (!Alive(d) || !Alive(target)) return;
    // Blade water: kBankRun holds for the whole cluster joining this substep, not only for each pair - a line of touching
    // beads would otherwise join into one body through the chain. What would take the root past it stays out (and is
    // tried again next substep, against the grown root).
    uint add = (uint)(d.volume * kVolumeFixed);
    uint before;
    InterlockedAdd(g_accum[t].volume, add, before);
    if ((d.flags & target.flags & kDropBank) != 0u && target.volume + (float)(before + add) / kVolumeFixed > kBankRun) {
        InterlockedAdd(g_accum[t].volume, 0u - add);
        return;
    }
    InterlockedAdd(g_accum[t].momX, (int)(d.vel.x * d.volume * kMomFixed));
    InterlockedAdd(g_accum[t].momY, (int)(d.vel.y * d.volume * kMomFixed));
    InterlockedAdd(g_accum[t].offX, (int)((d.pos.x - target.pos.x) * d.volume * kOffFixed));
    InterlockedAdd(g_accum[t].offY, (int)((d.pos.y - target.pos.y) * d.volume * kOffFixed));
    Kill(i);
    g_stats.InterlockedAdd(8, 1u); // merges
}

// A blade during this substep: its angles at the start and the end and its turn over the frame, from the sweep the drops' wall
// runs (CSUpdate). False while the arm is not working.
bool BladeSubstep(uint w, out float a0, out float a1, out float turn) {
    float4 wb = C.wiperB[w];
    turn = wb.y - wb.x;
    if (wb.w > 0.5f) {
        float4 sweep = g_wiperState[4 + w];
        turn = sweep.z;
        wb.xyz = float3(sweep.x, sweep.y, g_wiperState[w].z * sweep.w);
    }
    float substeps = C.wiperC.w + 1.0f;
    a0 = lerp(wb.x, wb.y, (float)C.counts.w / substeps);
    a1 = lerp(wb.x, wb.y, ((float)C.counts.w + 1.0f) / substeps);
    return wb.z > 0.5f;
}

// A blade clears a sheet as it does the glass: from the moment it reaches the sheet's edge, whatever lies behind it is gone
// (splat.hlsl cuts it along the blade) and its water runs ahead into the bow wave, to be pushed aside with the rest. A blade
// moves centimetres per substep at speed: the whole way it travels in the substep is what counts, never the point it ends at.
// False when nothing is left of the sheet.
bool SheetSurvivesBlades(inout Drop d, uint index) {
    float reach = 1.8f * d.sheet.x * sqrt(1.0f + length(d.mark)); // beyond its furthest edge
    float a0, a1, turn;
    bool survives = true;
    uint wipers = (uint)C.wiperC.x;
    if (d.star != 0.0f) {
        uint arm = (uint)abs(d.star) - 1u;
        wipers = 0u; // already under a blade: only that one counts
        if (BladeSubstep(arm, a0, a1, turn)) {
            d.prevPos.x = a1;
            float2 pivot = C.wiperA[arm].xy;
            bool turnedBack = turn != 0.0f && (turn > 0.0f) != (d.star > 0.0f);
            survives = !turnedBack && ArmPastBlade(d.pos, pivot, C.wiperD[arm].x, C.wiperP[arm], a1) * sign(d.star) *
                                          max(ArmSpeedRadius(C.wiperP[arm], length(d.pos - pivot)), 0.05f) > -reach;
        }
    }
    [loop] for (uint w = 0; w < wipers; ++w) {
        if (!BladeSubstep(w, a0, a1, turn) || turn == 0.0f) continue;
        float4 wa = C.wiperA[w];
        float offset = C.wiperD[w].x;
        float4 panto = C.wiperP[w]; // (a pantograph's: common/arm_space.hlsli)
        float rad, angHere;
        if (!ArmPolar(d.pos, wa.xy, offset, panto, rad, angHere) || rad < wa.w - reach || rad > wa.z + reach) continue;
        float sRad = ArmSpeedRadius(panto, rad); // m the blade moves here per radian of its arm
        float stroke = turn > 0.0f ? 1.0f : -1.0f;
        float ahead0 = ArmPastBlade(d.pos, wa.xy, offset, panto, a0) * stroke;
        float ahead1 = ArmPastBlade(d.pos, wa.xy, offset, panto, a1) * stroke;
        if (abs(ahead0) > 1.5707963f || abs(ahead1) > 1.5707963f) continue; // the far side of the pivot
        if (ahead0 * sRad < -reach || ahead1 * sRad > reach) continue;      // not on this substep's way
        if (rad >= wa.w && rad <= wa.z) {
            // Far enough ahead of the blade that it is still ahead when this bead lands, a frame from now - and on the game's lane at
            // least (C.view.y, the blade's pushed water: CSUpdate).
            SpawnRecord sr;
            sr.pos = ArmPoint(wa.xy, offset, panto, a1 + stroke * max(max(abs(turn), max(ahead1, 0.0f)), C.view.y / max(sRad, 0.05f)), rad);
            sr.vel = float2(0.0f, 0.0f);
            sr.volume = d.volume;
            sr.seed = rr_hash(d.flags + index * 0x9E3779B9u);
            sr.mark = float2(0.0f, 0.0f);
            sr.theta = 0.0f;
            sr.star = 0.0f;
            sr.sheet = float2(0.0f, 0.0f);
            g_gpuSpawnOut.Append(sr);
        }
        d.star = (float)(w + 1u) * stroke;
        d.prevPos.x = a1;
        survives = ahead1 * sRad > -reach;
        break;
    }
    return survives;
}

// A sheet creeps along the glass: a thin layer the air's shear and gravity drive at a fraction of what they drive a bead. For
// a rim about 0.1 mm thick: shear stress ~1 Pa x h / viscosity, about 10 cm/s in 20 m/s of air; rho g h^2 / (3 eta), about
// 3 cm/s under gravity. It stretches along its way as it goes.
static const float kSheetShear = 0.005f; // (m/s) per (m/s) of air
static const float kSheetDrain = 0.003f; // (m/s) per (m/s^2)

// rad/s: the fastest a real wiper blade turns (fast mode, mid-stroke: about 5); see omega in the blade's bow wave below.
static const float kMaxBladeOmega = 6.0f;

// ------------------------------------------------------------------ CSUpdate: physics, trails, wipers

[numthreads(64, 1, 1)]
void CSUpdate(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= C.counts.x) return;
    Drop d = g_drops[i];
    if (!Alive(d)) return;
    float dt = C.glass.z;
    DropForceParams fp = LoadForces();
    float theta = fp.contactAngle;

    if ((d.flags & kDropSheet) != 0u) {
        bool oneWater = OneWater();
        [branch] if (oneWater) {
            // What it took in during this substep (the drops it landed on, an older sheet under it): its water now.
            MergeAccum taken = g_accum[i];
            if (taken.volume > 0u) {
                d.volume += taken.volume / kVolumeFixed;
                MergeAccum none = (MergeAccum)0;
                g_accum[i] = none;
            }
        }
        float2 flow = AirVelocityAt(d.pos, fp) * kSheetShear + (fp.gravity + fp.inertial) * kSheetDrain;
        d.pos += flow * dt;
        d.vel = flow;
        // The air stretches it along one axis, the one it landed with. A mark that turned toward the flow spun the whole sheet
        // as it spread: the mark's direction swings round as it passes near zero.
        float flowLen = length(flow), markLen = length(d.mark);
        float2 axis = markLen > 1e-6f ? d.mark / markLen : (flowLen > 1e-6f ? flow / flowLen : float2(0.0f, 1.0f));
        d.mark = axis * (markLen + flowLen * dt * 15.0f);
        d.age += dt;
        bool outside = abs(d.pos.x) > 0.5f * C.glass.x || d.pos.y < 0.0f || d.pos.y > C.glass.y;
        bool survives = SheetSurvivesBlades(d, i); // (always asked, as before: it hands a wiped sheet's water to the blade)
        bool spent = d.age >= kSheetLife;
        [branch] if (oneWater && spent && !outside && survives && d.volume >= C.drop1.x) {
            // What is left of it draws together into a bead where it lay, holding what landed and what it took in: the drop one
            // sees form where a splash was. (It joins the bead the same impact left at its middle, if that one is still there, by
            // the drops' own merge.)
            d.flags &= ~(kDropSheet | kDropSliding | kDropCarried | kDropSecondary);
            d.sheet = float2(0.0f, 0.0f);
            d.mark = float2(0.0f, 0.0f);
            d.star = 0.0f; // (on a sheet: the blade passing over it)
            d.theta = 0.0f;
            d.age = 1.0f;  // (no landing left to recoil from)
            d.stretch = 1.0f;
            d.morph = float2(0.0f, 0.0f);
            d.lobe = float4(0.0f, 0.0f, 0.0f, 0.0f);
            d.vel = float2(0.0f, 0.0f);
            d.prevPos = d.pos;
            g_drops[i] = d;
        } else if (outside || spent || !survives) {
            Kill(i);
        } else {
            g_drops[i] = d;
        }
        return;
    }

    // Fold in drops merged during this substep (volume and momentum conserved, centroid moves to the mass centre).
    MergeAccum acc = g_accum[i];
    // The blade's ridge shape: renewed while carried; laid down at a reversal it stays a ridge while its contact line is
    // pinned and rounds up quickly once it runs.
    d.morph *= exp(-dt / ((d.flags & kDropSliding) != 0u ? 0.15f : 1.5f));
    // Coalescence on glass: the two caps join through a neck within milliseconds, but the merged drop's contact line
    // stays pinned where both footprints were (contact-angle hysteresis), so the body keeps two lobes and pulls round
    // only slowly - seconds at rest, a fraction of a second once its contact line moves (sliding or pushed by a blade).
    float lobeTau = (d.flags & (kDropSliding | kDropCarried)) != 0u ? 0.2f : 3.0f;
    d.lobe.xy *= exp(-dt / lobeTau);
    if (dot(d.lobe.xy, d.lobe.xy) < 1e-8f) d.lobe.xyz = float3(0.0f, 0.0f, 0.0f); // w: the bank's freshness (kFreshBank)
    if (acc.volume > 0u) {
        float add = acc.volume / kVolumeFixed;
        float total = d.volume + add;
        float2 offsetSum = float2(acc.offX, acc.offY) / kOffFixed; // sum of absorbed volume x offset from this drop
        float2 shift = offsetSum / total;                          // the centroid moves to the mass centre
        // The absorbed water's footprint, seen from the new centroid; it replaces the old lobe when more pronounced.
        float2 absorbedLobe = offsetSum / max(add, 1e-6f) - shift;
        float share = add / total;
        float2 oldLobe = d.lobe.xy - shift;
        if (length(absorbedLobe) * share >= length(oldLobe) * d.lobe.z) d.lobe.xyz = float3(absorbedLobe, share);
        else d.lobe.xy = oldLobe;
        d.pos += shift;
        d.vel = (d.vel * d.volume + float2(acc.momX, acc.momY) / kMomFixed) / total;
        d.volume = total;
        RelaxLanding(d, 1.0f - share, theta);
        MergeAccum z = (MergeAccum)0;
        g_accum[i] = z;
    }
    if (C.counts.w == 0u) d.prevPos = d.pos; // trail segment for this frame starts here
    // Water riding on a wiper blade's bow wave: held together by the blade, it neither sheds droplets nor splits.
    bool wasCarried = (d.flags & kDropCarried) != 0;

    float2 uv = GlassToFieldUv(d.pos);
    float2 field = g_field.SampleLevel(g_linearClamp, uv, 0);
    float wet = saturate(field.x * C.drop2.y);
    // The line a blade just laid down: on the blade's wet band, its contact line still moving (see kLaidBead).
    bool laid = Laid(d);
    if (laid) wet = max(wet, saturate(d.lobe.w / (0.5f * (kFreshBank - kLaidAfter))));

    // Capillary pull toward wetter glass (drops follow existing trails).
    float2 texel = float2(1.0f / C.field2.x, 1.0f / C.field2.y);
    float fx = g_field.SampleLevel(g_linearClamp, uv + float2(texel.x, 0), 0).x - g_field.SampleLevel(g_linearClamp, uv - float2(texel.x, 0), 0).x;
    float fy = g_field.SampleLevel(g_linearClamp, uv - float2(0, texel.y), 0).x - g_field.SampleLevel(g_linearClamp, uv + float2(0, texel.y), 0).x;
    float aMm = ContactRadiusMm(d.volume, theta);
    float ret = RetentionForce(aMm, 1.0f, 0.0f, fp);
    float2 grad = float2(fx, fy) * C.drop2.y;
    float gl = length(grad);
    float2 capillary = gl > 1e-4f ? grad / gl * (0.25f * ret * saturate(gl)) : float2(0.0f, 0.0f);

    DropStepInput si;
    si.position = d.pos;
    si.velocity = d.vel;
    si.volumeUl = d.volume;
    si.pinNoise = PinNoise(d.pos);
    si.wetness = wet;
    si.extraForce = capillary + WettabilityForce(d.pos, aMm, fp.surfaceTension);
    si.sliding = (d.flags & kDropSliding) != 0 || laid;
    DropStepResult r = StepDrop(si, fp, dt);
    d.vel = r.velocity;
    d.flags = r.sliding ? (d.flags | kDropSliding) : (d.flags & ~kDropSliding);
    if (r.sliding) RelaxLanding(d, exp(-dt / 0.25f), theta);
    float2 oldPos = d.pos;
    d.pos += d.vel * dt;

    float speed = length(d.vel);
    if (r.sliding && speed > 1e-4f && !wasCarried) {
        // Trail deposition and sweep-up over the band the trail splat covers (kTrailWidth): the film gains what the
        // drop loses, and the share of the old film the drop collects is removed from the film by the same splat.
        float distMm = speed * dt * 1000.0f;
        float bandMm2 = kTrailWidth * aMm * distMm;
        float lossUl = bandMm2 * C.drop0.y * 1e-3f * (1.0f - wet);
        float gainUl = bandMm2 * field.x * 1e-3f * C.drop2.z;
        d.volume = max(d.volume - lossUl + gainUl, 0.0f);
        // No pearling: the beads a fast runner sheds lined up behind it in rows, which read as drops queued on the glass
        // rather than as one runner's trail (the trail film above carries the water it leaves).
    }
    float stretchTarget = 1.0f + min(speed * 6.0f, 1.6f);
    // A drop the air loads while it still holds leans downstream (common/drop_physics.hlsli AirLoadStretch; C.view.w bit 0) - not
    // water a blade carries or has just laid, which keeps the blade's shape.
    [branch] if (AirStretch() && !r.sliding && !wasCarried && !laid && d.lobe.w <= 0.0f)
        stretchTarget = max(stretchTarget, AirLoadStretch(AirLoad(d.pos, d.volume, r.retention, fp)));
    d.stretch = lerp(d.stretch, stretchTarget, 1.0f - exp(-dt / 0.08f));

    // No breakup into halves: a drop beyond the size that can stay put runs - heavier, so faster. Splitting runners in two
    // left ladders of equal beads behind them.

    // Wipers: a working blade is a wall on the glass. A drop that crosses its line during this substep - swept over by
    // the blade, or driven into it by the air or by gravity, however fast either moves - is stopped on the side it came
    // from: ahead of the moving blade it is pushed along and carried, collecting the film in the blade's path and merging
    // with the other carried drops into a growing bow wave. When the blade reverses, or the water slips off the end of
    // the blade, it is left behind: a ridge of large drops at the end of the stroke that then runs down. Behind the blade
    // only the residual film remains (fields.hlsl).
    d.flags &= ~kDropCarried;
    uint wipers = (uint)C.wiperC.x;
    float substeps = C.wiperC.w + 1.0f;
    float frameDt = C.glass.z * substeps; // the blade angles step once per frame; within it the blade turns evenly
    float t0 = (float)C.counts.w / substeps;
    float t1 = ((float)C.counts.w + 1.0f) / substeps;
    bool parkedUnder = false; // under a parked blade: removed below
    bool offEnd = false;      // run off an end of its blade in this substep: it leaves with the blade's speed
    [loop] for (uint w = 0; w < wipers; ++w) {
        float4 wa = C.wiperA[w];
        float4 wb = C.wiperB[w];
        float step = wb.y - wb.x; // the blade's turn in one frame
        if (wb.w > 0.5f) {
            // The game's own blade: the sweep the tracker laid out for this frame (shaders/wiper.hlsl), leading the blade
            // just measured by one frame's turn - the water drawn next frame lies where the blade is drawn then.
            float4 sweep = g_wiperState[4 + w];
            step = sweep.z;
            wb.xyz = float3(sweep.x, sweep.y, g_wiperState[w].z * sweep.w);
        }
        // A blade at rest in its park position (wipers off, or between intermittent strokes) covers the glass under it:
        // no water lies there, and the bow wave its last stroke pushed against it runs off along the rubber with the rain
        // falling on the blade - large beads left on a parked blade read as water on top of it. Only with arms measured
        // on the game's blades (wiperD.y; a typical layout guessed for an unknown truck may not match a real blade) and
        // only near the park angle (wiperD.z): the stroke's top reversal keeps its draining ridge.
        bool fromState = wb.w > 0.5f;
        bool gameFed = fromState && (((uint)g_wiperState[8].z >> w) & 1u) != 0u;
        // A sweep held after a reversal (CSGameBlades' SweepEnd waits for the drawn blade) has no step while the game's
        // blade turns: a still wall, not a parked blade. Parked: the game's own blade did not turn this frame.
        bool standing = fromState ? (wb.z > 0.5f && step == 0.0f && (!gameFed || g_wiperState[13 + w].z == 0.0f)) : (wb.z < 0.5f || step == 0.0f);
        // The parked blade lies at the game's own angle; the sweep's end is where the moving wall stood (a frame's lead and
        // the drawn blade's offset ahead of it), centimetres off along a blade.
        float parkAt = gameFed ? g_wiperState[w].y : wb.y;
        float parkOff = parkAt - C.wiperD[w].z;
        parkOff -= 6.2831853f * floor((parkOff + 3.14159265f) / 6.2831853f);
        if (standing && C.wiperD[w].y > 0.5f && abs(parkOff) < 0.12f) {
            float radP, angP;
            float offP = C.wiperD[w].x;
            if (ArmPolar(d.pos, wa.xy, offP, C.wiperP[w], radP, angP) && radP >= wa.w - 0.01f && radP <= wa.z + 0.01f) {
                // distance from the blade's line (m)
                float across = abs(ArmPastBlade(d.pos, wa.xy, offP, C.wiperP[w], parkAt)) * ArmSpeedRadius(C.wiperP[w], radP);
                bool covered = across < 0.015f + aMm * 1e-3f;
                // The blade's own footprint in the depth (contact just outside the glass, from the frame just drawn) where
                // the picture shows it: the rubber and its frame lie up to a few centimetres off the game's line.
                uint cw, ch;
                g_moving.GetDimensions(cw, ch);
                if (!covered && across < 0.03f && cw > 1u) {
                    int2 ct = clamp(int2(GlassToFieldUv(d.pos) * float2(cw, ch)), int2(0, 0), int2(cw, ch) - 1);
                    covered = (g_moving.Load(int3(ct, 0)) & 2u) != 0u;
                }
                if (covered) parkedUnder = true;
            }
            continue;
        }
        if (wb.z < 0.5f) continue;
        float offset = C.wiperD[w].x;
        float4 panto = C.wiperP[w]; // (a pantograph's: its blade keeps its direction - common/arm_space.hlsli)
        float rad, angHere;
        if (!ArmPolar(d.pos, wa.xy, offset, panto, rad, angHere) || rad < wa.w || rad > wa.z) continue;
        float sRad = ArmSpeedRadius(panto, rad); // m the blade moves here per radian of its arm
        // Angles past the blade line at the start and the end of the substep (the blade lies beside its arm's line).
        float b0 = lerp(wb.x, wb.y, t0);
        float b1 = lerp(wb.x, wb.y, t1);
        float rel0 = ArmPastBlade(oldPos, wa.xy, offset, panto, b0);
        float rel1 = ArmPastBlade(d.pos, wa.xy, offset, panto, b1);
        if (abs(rel0) > 1.5707963f || abs(rel1) > 1.5707963f) continue; // the far side of the pivot
        float stroke = sign(step);
        float side = rel0 != 0.0f ? sign(rel0) : stroke;
        // The water this blade was carrying a substep ago, still in front of its rubber, rides on with it whether the rubber's
        // line crossed it in this substep or not: a bow wave is held by the rubber as long as the blade comes on. Carried only when
        // crossed, a drop flew on between crossings at the speed the blade had when it last touched it - so the bow wave ran ahead of a
        // blade that slows toward its stroke's end (1.4 cm in front of the Scania R's blade as it arrived there, session e315, frame
        // 26), and through a long frame it ran off altogether.
        bool rides = wasCarried && stroke != 0.0f && side == stroke && rel1 * side > 0.0f && rel1 * side * sRad < kRideReach &&
                     ((d.flags & kDropArmMask) >> kDropArmShift) == w;
        if (!rides && (side == 0.0f || rel1 * side > 0.0f)) continue; // still on the side it was
        // A worn blade on near-dry glass hops (src/simulation/blade_wear.h): it passes over the small drops of a band it skips,
        // the same bands the field's film keeps (fields.hlsl, ChatterSkip with its phase counted from the park angle). Water it
        // has carried (the bow wave) stays with it.
        if (C.wiperE.x > 0.0f && d.volume < 3.0f && (d.flags & kDropBank) == 0u) {
            float fromPark = angHere - C.wiperD[w].z;
            fromPark -= 6.2831853f * floor((fromPark + 3.14159265f) / 6.2831853f);
            float lu = saturate((rad - wa.w) / max(wa.z - wa.w, 1e-3f)) * (float)kWipeLoadBins - 0.5f;
            float lb0 = clamp(floor(lu), 0.0f, (float)kWipeLoadBins - 1.0f), lb1 = min(lb0 + 1.0f, (float)kWipeLoadBins - 1.0f);
            uint row = 4u + w * kWipeLoadBins;
            float load = max(lerp(g_wipeArms[row + (uint)lb0].x, g_wipeArms[row + (uint)lb1].x, saturate(lu - lb0)), g_wipeArms[w].z);
            float hop = ChatterSkip(fromPark, rad, w, (uint)g_wipeArms[w].x, step > 0.0f ? 1u : 0u, C.wiperE.x, WaterAhead(field.x, load),
                                    asuint(C.wiperE.y));
            if (hop > 0.5f) continue;
        }
        // The fan wiped in one go (wiperE.w: the rear window's wiper back in the picture after seconds out of it, the host's
        // RearWiper::catchStep): this water went with the strokes that were not drawn. It is no bow wave of this sweep - carried,
        // eight seconds of rain were let go as a cluster of large drops at the stroke's far end (session 146l) - and is gone,
        // as under a parked blade.
        if (C.wiperE.w > 0.5f) {
            parkedUnder = true;
            break;
        }
        // Back on that side: its contact radius plus 3 mm off the blade's edge - and ahead of a blade fed by the engine's own blades,
        // on the game's lane (C.view.y: its glass config's drops_moving_offset, metres, the same at every radius - the lane is the
        // blade's line moved along the way it travels, not turned), where the game puts its own drops: in ETS2 15 mm, in ATS 10 mm
        // ahead of the rubber's line (2026-11-15: "com a informação que o jogo já usa", the user). A drop wider than that keeps its
        // radius clear of the rubber. Behind the rubber (a drop it ran into from behind) the old margin: the lane leads only ahead.
        float aheadM = aMm * 1e-3f + 0.003f;
        if (side == stroke) aheadM = max(aheadM, C.view.y);
        float at = b1 + side * aheadM / max(sRad, 0.05f);
        if (side != stroke) {
            // It ran into the rubber's BACK (or into a blade that stands): stopped there, behind the blade, and no part of its bow
            // wave. It keeps what speed it has along the rubber, and across it no more than the blade's own - it cannot pass. Taken
            // for carried water as the drops in front are, it was given the blade's speed and the bow wave's shape: in a long frame
            // (a stall: the blade's step of a short frame spread over a long one makes a slow wall) the drops sliding on the wiped
            // glass caught up with the rubber from behind along its slow inner half, were torn along with it and let go a
            // centimetre later - rows of stretched drops in the blade's shape left in the wiped glass (sessions e315 and e317: 9 to
            // 23 of them every tenth of a second on the Scania R's driver's blade, "deixando gotas pelo caminho", the user).
            float2 alongB = ArmBladeDir(panto, at);
            float2 acrossB = float2(-alongB.y, alongB.x);
            float wallSpeed = min(abs(step) / max(frameDt, 1e-4f), kMaxBladeOmega) * sRad;
            float through = dot(d.vel, acrossB);
            d.pos = ArmPoint(wa.xy, offset, panto, at, rad);
            d.vel = alongB * dot(d.vel, alongB) + acrossB * clamp(through, -wallSpeed, wallSpeed);
            oldPos = d.pos;
            break;
        }
        {
            // The film over the way it was pushed: the blade gathers all the water it wipes into its bow wave, and the
            // drops it carries share the blade's length between them (wiperD.w, from last frames' count of the arm's
            // carried drops). With two drop diameters each, sparse bow waves (light rain) lost most of the film the blade
            // wiped, and the line they laid down was too thin to run.
            // (a drop that rides: the strip the rubber swept in this substep)
            float travelMm = sRad * (rides ? abs(b1 - b0) : abs(at - b1 - rel1)) * 1000.0f;
            d.volume += field.x * 1e-3f * max(4.0f * aMm, C.wiperD[w].w * 1000.0f) * travelMm;
            // The bow wave's load: what this drop's share of the rubber (wiperD.w) can hold (kRidgeLoad); the rest spills - counted
            // (statistics byte 44, 1e-3 uL), and per arm and bin from kWipeSpillOffset, where the water sheet's bow wave takes it back
            // while the sheet runs (shaders/sheet.hlsl CSSheetWipeEmit); otherwise it is the water the blades fling off.
            float ridge = kRidgeLoad * max(C.wiperD[w].w * 1000.0f, 2.0f * kBankBead / kRidgeLoad);
            if (d.volume > ridge) {
                uint spilt = (uint)((d.volume - ridge) * 1000.0f + 0.5f);
                uint bin = min((uint)(saturate((rad - wa.w) / max(wa.z - wa.w, 1e-3f)) * (float)kWipeLoadBins), kWipeLoadBins - 1u);
                g_stats.InterlockedAdd(44u, spilt);
                g_stats.InterlockedAdd(kWipeSpillOffset + 4u * (w * kWipeLoadBins + bin), spilt);
                d.volume = ridge;
            }
        }
        // Along the rubber the water is free to flow: in the blade's turning frame the load is driven by gravity, inertia and
        // the air along the blade plus the centrifugal force m w^2 s, against the friction of its wet contact line. A fast
        // blade drives its bow wave out to the tip, and what runs off an end leaves with the blade's momentum - flung
        // beyond the wiped arc, farther the faster the blade turns.
        // The blade's speed, at most a real blade's (kMaxBladeOmega). A frame's sweep can cover far more than a frame's turn: the
        // first sweep fed with arms fitted to the first degrees starts at park (12 to 20 deg in one frame), the first reading of a
        // blade that left park (2 to 5 deg), the frame after a game hitch (10 to 18 deg); and the game steps its blades by its own
        // clock, so a frame's turn read against ours is now and then two or three of its frames (spikes to 15-36 rad/s in 0.1 %
        // of the frames fed, against a real 3.4 at the 99th percentile; sessions 164-165). Taken as the blade's speed, 40 rad/s
        // drove the bow wave to the tip by the centrifugal force and released it there at 28 m/s: the water the blade had just
        // gathered flew up the glass ahead of it (session 165a, DAF XD, Water view; the user: "as gotas de chuva dao um pulo pro
        // alto do nada na primeira passada algumas vezes").
        float omega = clamp(step / max(frameDt, 1e-4f), -kMaxBladeOmega, kMaxBladeOmega);
        // Fed by the game's blades: no faster than the blade's own rate this frame (CSGameBlades). The frame a blade leaves rest covers
        // the 3-4 deg the game steps it in that one frame - 9 rad/s over the frame, capped at 6, still flung the droplets the blade had
        // just gathered up the glass as it set off (the user, 2026-11-13: "as gotinhas dão um pulinho pra cima").
        if (gameFed) {
            float bound = abs(g_wiperState[13u + w].x) * 1.25f + 0.3f;
            omega = clamp(omega, -bound, bound);
        }
        float2 along = ArmBladeDir(panto, at);                // the blade's line
        float sNow = sqrt(max(rad * rad - offset * offset, 0.0f)); // position along it (a pantograph's: its arm space's radius)
        float sTip = sqrt(max(wa.z * wa.z - offset * offset, 0.0f));
        float sInner = sqrt(max(wa.w * wa.w - offset * offset, 0.0f));
        float aM = aMm * 1e-3f;
        float2 F = DrivingForce(d.pos, d.volume, aMm, CapHeightMm(aMm, theta), float2(0.0f, 0.0f), fp);
        // (the frame turning with the blade pulls outward along it by omega^2 s; a pantograph's blade does not turn, its frame swings
        // round the pivot with the blade's middle: omega^2 R outward from the pivot, its part along the blade)
        float spin = panto.x > 0.0f ? panto.x * dot(float2(cos(at), sin(at)), along) : sNow;
        float Fs = dot(F, along) + kRhoWater * d.volume * 1e-9f * omega * omega * spin;
        float held = fp.stopRatio * RetentionForce(aMm, 1.0f, 1.0f, fp);
        float uS = abs(Fs) > held ? sign(Fs) * (abs(Fs) - held) / max(fp.frictionBeta * 2.0f * aM * kEtaWater, 1e-12f) : 0.0f;
        float vS = lerp(dot(d.vel, along), clamp(uS, -3.0f, 3.0f), 1.0f - exp(-dt / max(fp.relaxTime, 1e-4f)));
        float sNew = sNow + vS * dt;
        float radNew = sqrt(sNew * sNew + offset * offset);
        d.pos = ArmPoint(wa.xy, offset, panto, at, radNew);
        d.vel = ArmBladeVelocity(wa.xy, offset, panto, at, radNew, omega) + along * vS; // the blade's own speed here, plus the flow along it
        d.stretch = 1.0f;
        d.mark = float2(0.0f, 0.0f); // in the blade's bow wave: its shape is the blade's
        d.star = 0.0f;
        d.theta = 0.0f;
        oldPos = d.pos;
        d.prevPos = d.pos; // no trail across the swept area
        if (side == stroke && (sNew > sTip + aM || sNew < sInner - aM)) {
            // Off an end of the blade: released, gliding on with the blade's momentum (out of the blade's reach now).
            d.flags = (d.flags | kDropSliding) & ~kDropCarried;
            d.morph = float2(0.0f, 0.0f);
            offEnd = true;
            break;
        }
        // The bow wave is one meniscus along the rubber: stretched along the blade, more as the blade speeds up.
        float bladeSpeed = abs(omega) * ArmSpeedRadius(panto, radNew);
        d.flags = ((d.flags | kDropCarried | kDropBank) & ~(kDropSliding | kDropArmMask)) | (w << kDropArmShift);
        d.morph = along * (kRidgeElongation * (1.0f + 2.0f * saturate(bladeSpeed / 1.5f)));
        if (d.volume > 2.0f * kBankBead) {
            // Spread along the rubber: half of the bead moves on along the blade, toward its middle.
            float halfVol = 0.5f * d.volume;
            float2 toward = sNew > 0.5f * (sTip + sInner) ? -along : along;
            SpawnRecord sr;
            sr.pos = d.pos + toward * (2.4e-3f * ContactRadiusMm(halfVol, theta));
            sr.vel = d.vel;
            sr.volume = halfVol;
            sr.seed = rr_hash(d.flags + i * 0x9E3779B9u);
            sr.mark = float2(0.0f, 0.0f);
            sr.theta = 0.0f;
            sr.star = 0.0f;
            sr.sheet = float2(0.0f, 0.0f);
            g_gpuSpawnOut.Append(sr);
            d.volume = halfVol;
        }
        break;
    }
    // Water its blade no longer pushes - the blade has turned back, or stands at its stroke's end - stays where the rubber left
    // it: the drop keeps only its run ALONG the rubber. Let go with the speed the blade last gave it, the bow wave slid on past
    // the stroke's end on its own: the ridge 1.4 cm in front of the Scania R's blade as it arrived at its far end and 3.5 cm from
    // it 50 ms later (session e315, frames 26 and 27; 45 to 70 px past the blade drawn in session e316) - "a distância de pixels
    // que fica evidente só quando o wiper chega no final do curso", the user, 2026-11-14, where the game's own drops end exactly
    // at the blade. (Not the water that ran off an end of the blade: that is flung.)
    [branch] if (wasCarried && !offEnd && (d.flags & kDropCarried) == 0u) {
        uint arm = (d.flags & kDropArmMask) >> kDropArmShift;
        [branch] if (arm < wipers) {
            float4 wb = C.wiperB[arm];
            float step = wb.y - wb.x;
            if (wb.w > 0.5f) {
                float4 sweep = g_wiperState[4 + arm];
                step = sweep.z;
                wb.xy = sweep.xy;
            }
            float4 panto = C.wiperP[arm];
            float b1 = lerp(wb.x, wb.y, t1);
            float rel = ArmPastBlade(d.pos, C.wiperA[arm].xy, C.wiperD[arm].x, panto, b1);
            // (still ahead of a wall that comes on: it is pushed again in a moment, and flies on meanwhile)
            bool pushed = step != 0.0f && rel * step > 0.0f && abs(rel) < 1.5707963f;
            if (!pushed) {
                float2 along = ArmBladeDir(panto, b1);
                d.vel = along * dot(d.vel, along);
            }
        }
    }

    if (parkedUnder) {
        // Gone with the water running off the parked blade (killed below; counted in statistics byte 48, 1e-3 uL, not as runoff).
        g_stats.InterlockedAdd(48u, (uint)(d.volume * 1000.0f + 0.5f));
        d.volume = 0.0f;
    }
    // The bank's freshness: renewed while a blade carries the drop, counted down once it is left behind (kLaidBead).
    d.lobe.w = (d.flags & kDropCarried) != 0u ? kFreshBank : max(d.lobe.w - dt, 0.0f);

    // Evaporation (diffusion limited, scaled by humidity/airflow on the CPU side).
    d.volume = EvaporateVolume(d.volume, theta, C.drop0.x, dt);
    d.age += dt;

    bool outside = abs(d.pos.x) > 0.5f * C.glass.x || d.pos.y < 0.0f || d.pos.y > C.glass.y;
    if (outside || d.volume < C.drop1.x) {
        // Water the air drives off a lateral edge of the windshield is blown around the A-pillar onto that side window:
        // counted per side (bytes 12-20 left, 24-32 right: drops, volume in 1e-3 uL, volume x height in uL mm) and handed
        // to the window by the CPU.
        if (outside && C.force6.w > 0.5f && abs(d.pos.x) > 0.5f * C.glass.x && d.volume >= C.drop1.x) {
            uint at = d.pos.x < 0.0f ? 12u : 24u;
            g_stats.InterlockedAdd(at, 1u);
            g_stats.InterlockedAdd(at + 4u, (uint)(d.volume * 1000.0f));
            g_stats.InterlockedAdd(at + 8u, (uint)(d.volume * clamp(d.pos.y, 0.0f, C.glass.y) * 1000.0f));
        }
        Kill(i);
        return;
    }
    g_drops[i] = d;
    if (C.counts.w == (uint)C.wiperC.w) {
        // Last substep of the frame: statistics (alive count, volume in 1e-3 uL units).
        g_stats.InterlockedAdd(0, 1u);
        g_stats.InterlockedAdd(4, (uint)(d.volume * 1000.0f));
        // Each arm's bow wave (bytes 112..124): the drops its blade carried within kLaidAfter. Counting only those
        // crossed in this substep undercounted at high frame rates, where a slow blade moves less than a drop's gap
        // in a frame and crosses each only every few frames.
        // (on any pane with blades: the rear window's wiper divides its blade by this count too)
        if ((C.force6.w > 0.5f || C.wiperC.x > 0.5f) && d.lobe.w >= kFreshBank - kLaidAfter)
            g_stats.InterlockedAdd(112u + 4u * ((d.flags & kDropArmMask) >> kDropArmShift), 1u);
        // The bow wave along each blade (kWipeLoadOffset on): the volume its blade carries, by bin from its inner radius to its
        // tip. How wet its rubber is there sets how much water the defects in it leave behind (shaders/fields.hlsl).
        uint carrier = (d.flags & kDropArmMask) >> kDropArmShift;
        if (C.force6.w > 0.5f && (d.flags & kDropCarried) != 0u && carrier < (uint)C.wiperC.x) {
            float4 wa = C.wiperA[carrier];
            float radC, angC; // (in the arm's space: a pantograph's - common/arm_space.hlsli)
            bool onArm = ArmPolar(d.pos, wa.xy, C.wiperD[carrier].x, C.wiperP[carrier], radC, angC);
            float reach = onArm ? (radC - wa.w) / max(wa.z - wa.w, 1e-3f) : -1.0f;
            if (reach >= 0.0f && reach < 1.0f)
                g_stats.InterlockedAdd(kWipeLoadOffset + 4u * (carrier * kWipeLoadBins + (uint)(reach * (float)kWipeLoadBins)), (uint)(d.volume * 1000.0f));
        }
        // Windshield, the game's blades followed: a drop of some size that has been on the glass for a while and lies
        // where a real blade is passing over the glass (the moving contact recorded from the frame just drawn) yet is
        // not carried has been passed by the blade - counted against all such drops under a blade (bytes 36, 40).
        // Only with the game's blades followed (wiperB.w): the contact map is also bound for the model's parked blades, whose
        // footprint it gives, and the head turning moves contact there that no blade made.
        uint mw, mh;
        g_moving.GetDimensions(mw, mh);
        bool followed = wipers > 0u && C.wiperB[0].w > 0.5f;
        if (C.force6.w > 0.5f && followed && mw > 1u && d.age > 3.0f * C.glass.z * (C.wiperC.w + 1.0f) && d.volume >= 3.0f) {
            float2 uvm = GlassToFieldUv(d.pos) * float2(mw, mh);
            int2 c0 = clamp(int2(uvm), int2(1, 1), int2(mw, mh) - 2);
            uint under = g_moving.Load(int3(c0, 0)) | g_moving.Load(int3(c0 + int2(1, 0), 0)) | g_moving.Load(int3(c0 - int2(1, 0), 0)) |
                         g_moving.Load(int3(c0 + int2(0, 1), 0)) | g_moving.Load(int3(c0 - int2(0, 1), 0));
            if ((under & 1u) != 0u) {
                bool leaked = (d.flags & kDropCarried) == 0u;
                g_stats.InterlockedAdd(36, 1u);
                if (leaked) g_stats.InterlockedAdd(40, 1u);
                // And per blade (bytes 64 + 4 arm under it, 80 + 4 arm of them not carried, 96 + 4 arm of those still
                // ahead of the wall after this frame's sweep - water the blade seen has reached and the wall has not): the
                // arm whose blade, at this frame's angle, lies nearest the drop.
                uint nearest = 4u;
                float best = 0.05f;
                bool ahead = false;
                [loop] for (uint w = 0; w < wipers; ++w) {
                    float4 wa = C.wiperA[w];
                    float offset = C.wiperD[w].x;
                    float4 panto = C.wiperP[w];
                    float rad, angHere;
                    if (!ArmPolar(d.pos, wa.xy, offset, panto, rad, angHere) || rad < wa.w - 0.03f || rad > wa.z + 0.03f) continue;
                    bool fromState = C.wiperB[w].w > 0.5f;
                    float angle = fromState ? g_wiperState[w].y : C.wiperB[w].y;
                    float off = abs(ArmPastBlade(d.pos, wa.xy, offset, panto, angle)) * ArmSpeedRadius(panto, rad);
                    if (off < best) {
                        best = off;
                        nearest = w;
                        float4 sweep = fromState ? g_wiperState[4 + w] : float4(C.wiperB[w].x, C.wiperB[w].y, C.wiperB[w].y - C.wiperB[w].x, 1.0f);
                        ahead = sweep.z != 0.0f && ArmPastBlade(d.pos, wa.xy, offset, panto, sweep.y) * sign(sweep.z) > 0.0f;
                    }
                }
                if (nearest < 4u) {
                    g_stats.InterlockedAdd(64u + 4u * nearest, 1u);
                    if (leaked) g_stats.InterlockedAdd(80u + 4u * nearest, 1u);
                    if (leaked && ahead) g_stats.InterlockedAdd(96u + 4u * nearest, 1u);
                }
            }
        }
    }
}
