// entries: cs:CSFxEmit=fxw_emit cs:CSFxSimulate=fxw_sim cs:CSFxHashClear=fxw_hash_clear cs:CSFxHashInsert=fxw_hash_insert cs:CSFxMergeFind=fxw_merge_find cs:CSFxMergeApply=fxw_merge_apply cs:CSFxMergeResolve=fxw_merge_resolve
// The drops of the "reference" water (Config::waterLook = Reference; rules and their source: common/fxw_rules.hlsli): particles
// on the pane, in the reference's atlas units, that are born where the rain can reach, stick until a budget is spent, then run
// with the force along the glass, steered by the water already there, losing their water along the path. No drop knows of
// another one: they meet only in the water map (shaders/fxw_water.hlsl), which the simulation reads a frame late.
#include "common/sim_shared.hlsli"
#include "common/drop_physics.hlsli"
#include "common/random.hlsli"
#include "common/fxw_rules.hlsli"
#include "common/fxw_wear.hlsli"
#include "common/fxw_micro.hlsli"
#include "common/fxw_spray.hlsli"

struct FxDrop {
    float2 pos;    // atlas units: x across the pane, y DOWN it (the water map's rows)
    float2 vel;    // atlas units a second
    float life;    // > 0: alive (kFxLifeBorn at birth; the last 1 is the fading second)
    float size;    // 0..1.2: the radius' own term, and the water left for the path
    float seed;    // 0..1, the drop's own
    float carried; // > 0: carried hidden under a blade
    float grown;   // the radius' multiplier: grows in from 0 after birth
    float stick;   // the budget that holds it in place
    float wiper;   // < 0 recovering from a blade, 0 free, > 0 pushed by one
    float impact;  // a fresh hit: larger, ragged, a ring; decays with a tenth of a second
    float pushed;  // 0..1: has just been pushed by a blade (it leaves no trail then)
    float spare;   // its shape at rest (FxPackShape): the axis it is drawn longer along, and by how much
};

struct FxMergeAccum { // (CSFxMergeApply: what joins a drop this step, in fixed point)
    uint volume;
    int momX;
    int momY;
    int offX;
    int offY;
};

cbuffer FxCB : register(b0) {
    float4 g_fxStep;  // x dt (s), y this step in steps of 1/60 s, z time (s), w 1: the wipers' map is bound
    float4 g_fxPane;  // xy the pane in atlas units (across, down), zw one over that
    float4 g_fxForce; // xy gravity less the vehicle's acceleration, in g, along the pane's across and DOWN axes
    float4 g_fxAir;   // x the air's drag along the glass (g per (m/s)^2), y its press onto the glass (the same unit), z the air
                      // into the glass (m/s), w what a drop's ageing is multiplied by (the panel's evaporation)
    float4 g_fxGain;  // x what a g along the glass accelerates (the reference's tangent scale), y the lateral kicks' gain,
                      // z headwind 0..1, w clearing K (the rain over: drops are taken off)
    float4 g_fxRain;  // x how far the glass faces the apparent rain (N.R), y exposure 0..1 (a roof, a tunnel: 0), z chance A, w chance B
    float4 g_fxBorn;  // x the chance of being born stuck (C), y the speed factor, z the outline's blur for the edge rules (atlas units),
                      // w the share of the free air along the glass (1; less on a pane the air leaves: the cab's wake)
    uint4 g_fxCount;  // x capacity, y candidates this step, z the ring's cursor, w the frame's number
    float4 g_fxMerge; // the joining's grid: x its cell (atlas units), y one over that, z cells across, w cells down
    float4 g_fxShape; // x the stamps' radius scale, y the elongation's gain, z what a drop at rest ages by (1 moving), w the steps since the last joining (1 every frame)
    float4 g_fxRainDir; // xy the way the rain moves along the glass (atlas axes, unit), z how slantwise it lands (0 square on .. 1), w a landing drop joins within this share of the two stamps' radii summed
    float4 g_fxTune;  // x two drops join at this share of their stamps' radii summed, y the size draw's power, z its scale, w the speed (atlas units a second) under which a drop stands
    float4 g_fxTune2; // x the joined size from which joining shakes a drop's contact line loose, y its stick budget then at most, z the hops a joining may chain (0: the drop it touches only), w 1: no joining past the largest size
    float4 g_fxTune3; // x the speed (atlas units a second) from which a drop runs and takes what it touches, y the share of the candidates that are fine drops, z a fine drop's largest size, w the drag on a running drop (a second)
    float4 g_fxTune4; // x the weight (force times size, as the stick budget counts it) from which a drop's own weight spends its stick budget, y how fast, zw the holding ramp's ends
    float4 g_fxTune5; // x a large drop's extra speed (times its size past 1, squared), y standing drops join when their centres are this share of their stamps' radii summed apart,
                      // z 1: a drop whose weight cannot free it stays where it landed (round 11: FxPinned), w 0
    float4 g_fxSizes[4]; // (round 11) the birth sizes' table by the rain's rate: entry i at the share FxBirthU(i) of the drops (common/fxw_micro.hlsli)
    // (2026-11-17) The spray of the vehicle ahead (src/simulation/follow_spray.h; common/fxw_spray.hlsli): x the rain's candidates this step -
    // those past it are the spray's coarse drops -, y its density (the reference's S.w, 0..1), z its crown by its speed (min(0.05 |v|, 1)), w how
    // squarely it meets the pane (1 square on .. 0 grazing)
    float4 g_fxSpray0;
    float4 g_fxSpray1; // xy its velocity along the glass (atlas units a second: across, down) - a sliding birth's -, z its coarse drops' birth size,
                       // w 1 / the most of FxSprayShare over the pane (a candidate is born where a pick falls under its share times this:
                       // never over 1; the CPU issues the born rate times the most over the mean)
    float4 g_fxSpray2; // FxSprayShare's band: x the pane's bottom above the road (m), y its top, z the cloud's top, w 1 / the band's mean share
    float4 g_fxSpray3; // FxSprayShare's lateral: x the cloud's axis (m from the pane's middle along x), y its spread (m), z the cap; w metres of
                       // glass per atlas unit
};

// The pane's own simulation constants: the air over the glass is this plugin's (common/drop_physics.hlsli AirVelocityAt - the
// stagnation point, the flow outward from it, the wind and its gusts), not one vector for the whole pane.
cbuffer SimCB : register(b1) { SimConstants C; };

RWStructuredBuffer<FxDrop> g_fxDrops : register(u0);
RWTexture2D<float> g_fxLoad : register(u1); // 256 x 1: the water a blade carries, by the place along its rubber
RWBuffer<uint> g_fxCellHead : register(u2);                // the joining's grid: the first drop of each cell
RWStructuredBuffer<uint> g_fxCellNext : register(u3);      // the next drop of its cell
RWStructuredBuffer<uint> g_fxMergeTarget : register(u4);   // the larger drop it joins this step
RWStructuredBuffer<FxMergeAccum> g_fxAccum : register(u5); // what joins it this step
RWBuffer<uint> g_fxStats : register(u7);                   // the drops' motion, sampled (an eighth of them a step): x standing, y running, z their speeds summed (0.1 mm/s), w the fastest
RWStructuredBuffer<float4> g_fxJoinInfo : register(u6);     // per joining drop: its place, its stamp's reach (negative: it runs), its water (negative: it has just landed) - 16 bytes, not 56
Texture2D<float4> g_fxWater : register(t0);  // the water map of the frame before: xy flow x10, z trail, w drops
Texture2D<float4> g_fxWipers : register(t1); // xy the blade's velocity (atlas units a second), z how far the point lies ahead of the
                                             // rubber's line (atlas units; negative: the blade has passed it), w cover
Texture2D<float> g_fxMask : register(t2);    // the glass's outline in the pane's rectangle: 1 glass (with mips)
Texture2D<float4> g_fxQuality : register(t3); // what this frame's pass of a worn rubber does (fxw_wipers.hlsl): x the share it removes
SamplerState g_fxLinear : register(s0);

float2 UvOf(float2 pos) { return pos * g_fxPane.zw; }
// How hard a blade presses here, read wide: its cover where its rubber touches the glass (a lifted tip, a torn piece, a hop: none).
float Pressed(float2 pos) { return g_fxWipers.SampleLevel(g_fxLinear, UvOf(pos), 2.5f).w * g_fxQuality.SampleLevel(g_fxLinear, UvOf(pos), 2.5f).x; }

// The air along the glass at an atlas point (m/s; atlas axes: x across, y DOWN).
float2 AirAt(float2 pos) {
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
    // (glass space: metres, x from the pane's middle, y up from its bottom)
    const float2 metres = pos * g_fxPane.zw * C.glass.xy;
    const float2 air = AirVelocityAt(float2(metres.x - 0.5f * C.glass.x, C.glass.y - metres.y), f);
    return float2(air.x, -air.y) * g_fxBorn.w; // (w: the share of the free air that runs over a pane in the cab's wake)
}

// The glass at a point: the pane's own outline and the rectangle's edge, read as wide as `blur` (atlas units).
float GlassAt(float2 pos, float lod, float blur) {
    float2 toEdge = min(pos, g_fxPane.xy - pos);
    float rect = saturate(0.5f + min(toEdge.x, toEdge.y) / max(2.0f * blur, 1e-5f));
    return min(rect, g_fxMask.SampleLevel(g_fxLinear, UvOf(pos), lod));
}

// The glass's unevenness: a smooth signed pattern, `cells` across the atlas unit, two components.
float2 Unevenness(float2 pos, float cells) {
    float2 p = pos * cells;
    float2 i = floor(p), f = p - i;
    float2 w = f * f * (3.0f - 2.0f * f);
    float2 acc = 0.0f;
    for (uint k = 0u; k < 4u; ++k) {
        float2 o = float2(k & 1u, k >> 1u);
        uint h = rr_hash2((uint)(int)(i.x + o.x) + 0x51EDu, (uint)(int)(i.y + o.y));
        float2 v = float2(rr_unorm(h), rr_unorm(rr_hash(h))) * 2.0f - 1.0f;
        float2 t = lerp(1.0f - w, w, o);
        acc += v * (t.x * t.y);
    }
    // (four corners blended pull the values to the middle: widened so that about a tenth of the glass passes FxKick's threshold)
    return clamp(acc * 1.9f, -1.0f, 1.0f);
}

// ---- Drops that meet join ------------------------------------------------------------------------------------------------------
// (this plugin's own; the reference has no drop that knows another, and its "joining" is only drawn. The user, 2026-11-16: "as
// gotas se juntando e somando para cair mais rápido deixando um rastro de água mais vivo ... mais gotas se acumulando no vidro com
// o veículo parado e elas se juntando pra descer". The way of this plugin's own simulation, shaders/sim.hlsl CSHashInsert ..
// CSMergeApply: a grid of cells holds the drops, each drop looks in the 3 x 3 cells around it for a larger one its stamp touches -
// along the way it ran in this step too, so a runner takes what it runs over -, the drops that touch join the largest of their
// cluster, their water and momentum summed in fixed point (no two threads write one drop's numbers), and the joined drop is laid
// at their centre of water. A joined drop is heavier: it lets go sooner (the stick budget is spent by the force times its size)
// and runs faster (CSFxSimulate), and the stamp it leaves is wider.)
static const uint kFxNone = 0xFFFFFFFFu;

uint2 FxCellOf(float2 pos) {
    int2 c = int2(floor(pos * g_fxMerge.y));
    return uint2(clamp(c, int2(0, 0), int2((int)g_fxMerge.z - 1, (int)g_fxMerge.w - 1)));
}
uint FxCellIndex(uint2 c) { return c.y * (uint)g_fxMerge.z + c.x; }
// (a drop a blade carries or pushes keeps to the blade; one in its first instant of life is still an impact's crown)
bool FxJoins(FxDrop d) { return d.life > 0.0f && d.carried <= 0.0f && d.wiper == 0.0f; }
// The reach of a drop's stamp as it is drawn (shaders/fxw_water.hlsl VSFxSplat), its newborn growth floored: a drop that
// lands on another joins it at once.
float FxReach(FxDrop d) { return max(d.grown, 0.35f) * FxDropRadius(d.size) * g_fxShape.x * kFxQuad; }
// Which pairs join: one of the two runs (some 2 cm/s and up: a drop creeping a few millimetres a second takes nothing) and they touch - a running drop takes what it meets -, or one has
// just landed (this fifth of a second) on the other (its centre within the other's body) - rain falling on a drop adds to it. Two
// standing drops side by side stay two, and a raindrop landing beside a drop stays a drop of its own.
bool FxRunning(FxDrop d) { return dot(d.vel, d.vel) > g_fxTune3.x * g_fxTune3.x; }
bool FxLanding(FxDrop d) { return d.life > kFxLifeBorn - 0.05f; }
float FxSegmentDistance(float2 p, float2 a, float2 b) {
    float2 ab = b - a;
    float t = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-12f));
    return length(p - (a + ab * t));
}

[numthreads(256, 1, 1)]
void CSFxHashClear(uint3 id : SV_DispatchThreadID) {
    if (id.x < (uint)(g_fxMerge.z * g_fxMerge.w)) g_fxCellHead[id.x] = kFxNone;
}

[numthreads(64, 1, 1)]
void CSFxHashInsert(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= g_fxCount.x) return;
    g_fxMergeTarget[i] = kFxNone;
    FxMergeAccum none = (FxMergeAccum)0;
    g_fxAccum[i] = none;
    const FxDrop d = g_fxDrops[i];
    if (!FxJoins(d)) return;
    g_fxJoinInfo[i] = float4(d.pos, FxRunning(d) ? -FxReach(d) : FxReach(d), FxLanding(d) ? -FxDropVolume(d.size) : FxDropVolume(d.size));
    uint prev;
    InterlockedExchange(g_fxCellHead[FxCellIndex(FxCellOf(d.pos))], i, prev);
    g_fxCellNext[i] = prev;
}

[numthreads(64, 1, 1)]
void CSFxMergeFind(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= g_fxCount.x) return;
    const FxDrop d = g_fxDrops[i];
    if (!FxJoins(d)) return;
    const float vd = FxDropVolume(d.size), rd = FxReach(d);
    const bool running = FxRunning(d), landing = FxLanding(d);
    // (where it was at the last search: a runner takes what it ran over - the search runs every step on Ultra and Experimental, every
    // second or third on the lower qualities)
    const float2 from = d.pos - d.vel * (g_fxStep.x * max(g_fxShape.w, 1.0f));
    const int2 c = int2(FxCellOf(d.pos));
    uint best = kFxNone;
    float bestVol = 0.0f;
    [loop] for (int dy = -1; dy <= 1; ++dy) {
        [loop] for (int dx = -1; dx <= 1; ++dx) {
            const int2 cc = c + int2(dx, dy);
            if (cc.x < 0 || cc.y < 0 || cc.x >= (int)g_fxMerge.z || cc.y >= (int)g_fxMerge.w) continue;
            uint j = g_fxCellHead[FxCellIndex(uint2(cc))];
            uint guard = 0u;
            [loop] while (j != kFxNone && guard < 48u) {
                ++guard;
                if (j != i) {
                    const float4 o = g_fxJoinInfo[j]; // (place, reach - negative: it runs -, water - negative: it has just landed)
                    const float vo = abs(o.w);
                    const bool larger = vo > vd || (vo == vd && j < i); // (a strict order: no cycles)
                    // (a drop at the largest size takes no more: the two stay side by side rather than lose the water above it)
                    const bool fits = g_fxTune2.w < 0.5f || vo + vd <= FxDropVolume(kFxSizeMost);
                    // (round 9b: two standing drops that lie on each other join too - g_fxTune5.y of their radii summed: a storm's
                    // crowded glass grows drops to the size that runs)
                    const float share = (running || o.z < 0.0f) ? g_fxTune.x : ((landing || o.w < 0.0f) ? max(g_fxRainDir.w, g_fxTune5.y) : g_fxTune5.y);
                    if (larger && fits && vo > bestVol && share > 0.0f) {
                        const float dist = min(length(o.xy - d.pos), FxSegmentDistance(o.xy, from, d.pos));
                        if (dist < share * (rd + abs(o.z))) {
                            best = j;
                            bestVol = vo;
                        }
                    }
                }
                j = g_fxCellNext[j];
            }
        }
    }
    g_fxMergeTarget[i] = best;
}

[numthreads(64, 1, 1)]
void CSFxMergeApply(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= g_fxCount.x) return;
    uint t = g_fxMergeTarget[i];
    if (t == kFxNone) return;
    // (a drop joins the drop it touches when that one joins nothing this step; through larger drops only as far as the hops allow - a
    // cascade goes one drop a step: a 16-hop chain collapsed a crowded glass's whole clusters into one drop in a single frame)
    const uint hops = (uint)g_fxTune2.z;
    [loop] for (uint hop = 0u; hop < hops; ++hop) {
        const uint next = g_fxMergeTarget[t];
        if (next == kFxNone) break;
        t = next;
    }
    if (g_fxMergeTarget[t] != kFxNone) return; // (the rest of the cascade in the next steps)
    const FxDrop d = g_fxDrops[i];
    const FxDrop root = g_fxDrops[t];
    const float v = FxDropVolume(d.size);
    InterlockedAdd(g_fxAccum[t].volume, (uint)(v * kFxVolumeFixed));
    InterlockedAdd(g_fxAccum[t].momX, (int)(d.vel.x * v * kFxMomentumFixed));
    InterlockedAdd(g_fxAccum[t].momY, (int)(d.vel.y * v * kFxMomentumFixed));
    InterlockedAdd(g_fxAccum[t].offX, (int)((d.pos.x - root.pos.x) * v * kFxOffsetFixed));
    InterlockedAdd(g_fxAccum[t].offY, (int)((d.pos.y - root.pos.y) * v * kFxOffsetFixed));
    g_fxDrops[i].life = 0.0f;
}

[numthreads(64, 1, 1)]
void CSFxMergeResolve(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= g_fxCount.x) return;
    const FxMergeAccum a = g_fxAccum[i];
    if (a.volume == 0u) return;
    FxDrop d = g_fxDrops[i];
    if (d.life <= 0.0f) return;
    const float v0 = FxDropVolume(d.size);
    const float vt = v0 + (float)a.volume / kFxVolumeFixed;
    d.vel = (d.vel * v0 + float2((float)a.momX, (float)a.momY) / kFxMomentumFixed) / vt;
    d.pos += float2((float)a.offX, (float)a.offY) / kFxOffsetFixed / vt;
    d.size = min(FxSizeOfVolume(vt), kFxSizeMost);
    // (joining shakes the contact line loose only of a drop grown near the size that runs: below it the joined drop stays where it is,
    // larger, and waits for the next. With every joined drop shaken loose the joined drops ran off and swept a standing vehicle's glass)
    if (d.size >= g_fxTune2.x) d.stick = min(d.stick, g_fxTune2.y);
    d.impact = max(d.impact, 0.3f);          // (and it spreads and wobbles for a moment: half again its radius, gone in 0.1 s)
    d.life = max(d.life, 3.0f);
    g_fxDrops[i] = d;
}

// ---- Birth ------------------------------------------------------------------------------------------------------------------

// The birth sizes' table entry i (FxCB g_fxSizes).
float FxSizeEntry(uint i) {
    const float4 row = g_fxSizes[min(i, kFxSizeEntries - 1u) >> 2u];
    const uint c = i & 3u;
    return c == 0u ? row.x : (c == 1u ? row.y : (c == 2u ? row.z : row.w));
}
// The size a pick u (0..1) is born with by the rain's rate (round 11: the rain's own sizes - drizzle mostly fine drops, a storm a tail of
// large ones; moderate rain the uniform draw of rounds 1-10), before the speed factor.
float FxBirthSize(float u) {
    const float x = FxBirthX(u);
    const uint i = min((uint)x, kFxSizeEntries - 1u);
    return lerp(FxSizeEntry(i), FxSizeEntry(i + 1u), saturate(x - (float)i));
}

[numthreads(64, 1, 1)]
void CSFxEmit(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_fxCount.y) return;
    // (the candidates' windows of kFxBirthTries places do not overlap: no two threads write one place)
    uint slot = (g_fxCount.z + id.x * kFxBirthTries) % g_fxCount.x;
    float faded = 1e9f;
    [loop] for (uint k = 0u; k < kFxBirthTries; ++k) {
        const uint place = (g_fxCount.z + id.x * kFxBirthTries + k) % g_fxCount.x;
        const float life = g_fxDrops[place].life;
        if (life < faded) {
            faded = life;
            slot = place;
        }
        if (life <= 0.0f) break;
    }
    uint rng = rr_hash3(id.x, g_fxCount.w, 0xF17Au);
    float2 pos = float2(rr_next(rng), rr_next(rng)) * g_fxPane.xy;
    float sf = g_fxBorn.y;
    // The spray of the vehicle ahead (2026-11-17, the user: "o spray afetando o vidro, dependendo do tamanho, velocidade e proximidade do
    // veículo a frente"): the candidates past the rain's are its coarse drops (0.25-1 mm; its mist and medium drops are the micro map's -
    // shaders/fxw_micro.hlsl), born by the reference's own spray branch (spec S2.8): where its cloud reaches the pane (FxSprayShare), a crown
    // by its speed, and a fifth of those meeting the glass at a grazing angle born already sliding with the spray's own velocity along it (the
    // fresh phase, kFxLifeBornSliding). No rain test: the road's water comes from ahead whatever the sky does. A branch of its own: the rain's
    // candidates draw exactly as before.
    [branch] if ((float)id.x >= g_fxSpray0.x) {
        const float share = FxSprayShare(pos.y * g_fxPane.w, (pos.x - 0.5f * g_fxPane.x) * g_fxSpray3.w, g_fxSpray2, g_fxSpray3);
        if (rr_next(rng) >= share * g_fxSpray1.w || GlassAt(pos, 0.0f, 0.25f * g_fxBorn.z) < 0.5f) return;
        FxDrop s = (FxDrop)0;
        s.pos = pos;
        s.size = min(g_fxSpray1.z * (0.5f + rr_next(rng)) + 0.25f * saturate(g_fxSpray0.y), kFxSizeMost);
        s.seed = clamp(rr_next(rng), 0.0002f, 0.9998f);
        const float impact0 = 2.0f + 2.0f * rr_next(rng) + sf * sf;
        const float slidePick = rr_next(rng), slideAngle = rr_next(rng);
        if (slidePick > 0.8f && g_fxSpray0.w < 0.5f + 0.5f * slideAngle) {
            s.life = kFxLifeBornSliding;
            s.vel = g_fxSpray1.xy;
            s.impact = impact0;
        } else {
            s.life = kFxLifeBorn;
            s.stick = rr_next(rng) < g_fxBorn.x ? FxStickBorn(rr_next(rng)) : 0.0f;
            const float crown = rr_next(rng);
            s.impact = impact0 + (4.0f + 4.0f * crown * crown) * saturate(g_fxSpray0.z);
        }
        s.impact *= 1.0f - saturate(g_fxWater.SampleLevel(g_fxLinear, UvOf(pos), 0.0f).w); // (onto a drop already there: no crown)
        const float wayLen = length(g_fxSpray1.xy);
        s.spare = FxPackShape(wayLen > 1e-5f ? g_fxSpray1.xy / wayLen : float2(0.0f, 1.0f), 0.7f * saturate(1.0f - g_fxSpray0.w) * saturate(s.impact / 4.0f));
        g_fxDrops[slot] = s;
        return;
    }
    float facing = g_fxRain.x;
    float exposure = g_fxRain.y;

    FxDrop d = (FxDrop)0;
    d.pos = pos;
    d.life = rr_next(rng) < g_fxRain.z * saturate(2.0f * exposure) ? kFxLifeBorn : 0.0f;
    // (sizes: many small drops and a few large - the drops a raindrop leaves on glass, the rain's own sizes and the splash's -
    // where they were uniform; the large ones come from drops joining)
    const float sizePick = rr_next(rng);
    // (round 11: from the rain's own sizes - FxBirthSize, the table at moderate rain the uniform draw 0.9 u of rounds 1-10, times
    // 1 + sf / 3 as their 0.9 + 0.3 sf; the bench's power and scale on top)
    d.size = min(g_fxTune.z * FxBirthSize(pow(sizePick, g_fxTune.y)) * (1.0f + sf / 3.0f), kFxSizeMost);
    // (heavy rain where few drops land: a share of the candidates are fine drops - the splash of the big drops off the roof's edge, the
    // cowl and the blades, and the rain's own small drops: small, no crown of their own, holding where they land)
    const bool fine = rr_next(rng) < g_fxTune3.y;
    if (fine) d.size = g_fxTune3.z * rr_next(rng);
    d.seed = clamp(rr_next(rng), 0.0002f, 0.9998f);
    d.stick = rr_next(rng) < g_fxBorn.x ? FxStickBorn(rr_next(rng)) : 0.0f;
    float impact = (2.0f + 2.0f * rr_next(rng) + sf * sf) * saturate(2.0f * facing) * (fine ? 0.25f : 1.0f);
    // The rain driven at the glass: a part of the candidates take a second test and hit harder.
    float driven = rr_next(rng), drivenPick = rr_next(rng), drivenHit = rr_next(rng);
    bool failed = false;
    if (driven < g_fxRain.w) {
        // (the reference drops the candidate that fails this; here the pane's share of the rain is in the candidates' number
        // already - dropped again, a door window lost half of its rain at speed)
        if (drivenPick < 1.2f * facing) impact += (8.0f + 8.0f * drivenHit * drivenHit) * saturate(2.0f * g_fxRain.w) * saturate(2.0f * facing);
    }
    if (failed) d.life = 0.0f;
    else {
        float4 here = g_fxWater.SampleLevel(g_fxLinear, UvOf(pos), 0.0f);
        impact *= 1.0f - saturate(here.w); // (onto a drop already there: no crown)
        // A place that holds a moderate trail takes a drop whatever the rest says.
        bool onTrail = here.z > 0.1f && here.z < 0.8f && here.w < 0.9f;
        float open = min(4.0f * (1.0f - saturate(2.0f * exposure - 1.0f)), 1.0f);
        float pickA = rr_next(rng), pickB = rr_next(rng);
        bool rejected = 0.05f + 0.5f * pickA < open;
        // (the reference also turns candidates away by how the glass faces the rain; here the candidates' number already holds
        // each pane's own share of the rain - its slope, the vehicle's speed, the wind, the wake behind the cab: RainSystem)
        rejected = rejected || GlassAt(pos, 0.0f, 0.25f * g_fxBorn.z) < 0.5f;
        if (rejected && !onTrail) d.life = 0.0f;
    }
    d.impact = impact;
    // (rain that lands slantwise splashes along the way it moves: the crown drawn long that way, relaxing as the drop settles)
    d.spare = FxPackShape(g_fxRainDir.xy, 0.7f * g_fxRainDir.z * saturate(impact / 4.0f));
    if (d.life > 0.0f) g_fxDrops[slot] = d;
}

// ---- A step -----------------------------------------------------------------------------------------------------------------

// This plugin's own, on top of the reference's rules. The reference gives a freed drop no friction and no way to hold again, and
// its glass pushes a drop sideways as hard as the force itself: on a racing car's screen, where one strong air drives every drop
// the same way, that reads as lively streaks. On a truck's glass at road speeds gravity and the air nearly cancel, and the drops
// wandered from side to side - the user, 2026-11-16: "ficam sambando de um lado para o outro, e na vida real não acontece bem
// isso, elas no máximo sofrem alguns desvios quando encontram gotas no caminho". So: the sideways push of the glass's unevenness
// is a tenth of the reference's (g_fxGain.y), a drop's motion across the force on it dies out in a tenth of a second, the contact
// line drags (a terminal speed of about 25 times the force's acceleration), and a running drop stops where the force falls under
// what frees one. What turns a drop aside is the water it meets (the reference's own steering by the water map).
static const float kOwnAcrossDies = 10.0f; // a second
static const float kOwnDrag = 1.2f;        // a second
static const float kOwnHolds = 8.0f;       // a second
static const float kOwnRubberLead = 0.006f; // atlas units: where a pushed drop rides ahead of the rubber's line (9 mm)
static const float kOwnPushedLife = 2.0f;   // the life a drop keeps at most once a blade has pushed it (about five seconds left)
static const float kOwnSteerShare = 0.35f; // of the force on a drop: the most the water it meets turns it by
static const float kOwnHeavyFrom = 0.5f;   // the force on a drop counts for the stick budget by this plus its size (0..1.2)

[numthreads(64, 1, 1)]
void CSFxSimulate(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_fxCount.x) return;
    FxDrop d = g_fxDrops[id.x];
    if (d.life <= 0.0f) return;
    const float dt = g_fxStep.x, steps = g_fxStep.y;
    if (dt <= 0.0f) return;
    const float2 uv = UvOf(d.pos);
    float life = d.life;

    // The rain over: a share of the drops, by their seed, is taken off quickly.
    const float clearing = g_fxGain.w;
    if (frac(d.seed * 274.31f) * 0.98f < clearing) life -= dt * clearing * (50.0f + 950.0f * clearing);

    // The water around, as the map of the frame before has it.
    const float2 flow = 0.1f * g_fxWater.SampleLevel(g_fxLinear, uv, 2.0f).xy;
    const float flowSq = dot(flow, flow), flowLen = sqrt(flowSq);
    const float crowd = g_fxWater.SampleLevel(g_fxLinear, uv, 3.0f).w;
    const float wet = FxWet(crowd);
    const float sizeTerm = FxSizeTerm(d.size);
    const bool rider = d.carried > 0.0f;
    float stick = rider ? d.stick : FxStick(d.stick, dt, sizeTerm, flowLen, wet);

    d.pushed = (d.wiper != 0.0f ? 1.0f : 0.0f) + (d.pushed - (d.wiper != 0.0f ? 1.0f : 0.0f)) / (1.0f + 40.0f * dt);

    // ---- Under a blade ----
    float2 pos = d.pos;
    float state = d.wiper;
    float2 blade = 0.0f; // the blade's velocity here, atlas units a second
    float cover = 0.0f, core = 0.0f, aheadOfRubber = 0.0f;
    if (g_fxStep.w > 0.5f) {
        float speed = length(d.vel);
        float2 ahead = d.pos + (speed > 0.0f ? d.vel / speed : 0.0f) * d.pushed * kFxStepMost;
        float4 w = g_fxWipers.SampleLevel(g_fxLinear, UvOf(ahead), 0.0f);
        blade = w.xy;
        aheadOfRubber = g_fxWipers.SampleLevel(g_fxLinear, UvOf(d.pos), 0.0f).z; // (at the drop's own place, not the look-ahead's)
        cover = w.w;
        core = w.w;
    }
    const float2 counted = blade * kFxBladeShare; // (the rules below count with a part of the blade's velocity)
    const float countedSq = dot(counted, counted);
    if (state < 0.0f) {
        state = min(state + 10.0f * dt, 0.0f);
    } else if (core > 0.5f) {
        const bool moving = countedSq > 0.001f;
        // A worn rubber's pass (fxw_wipers.hlsl, common/fxw_wear.hlsli): where it lifts off - a hop of the chatter, the tip, a
        // torn piece, a claw's low-pressure stretch - a free drop is not touched at all: it stays as it was, its water and its motion
        // its own (no new path takes water off a drop: "ela apaga a chuva ao invés de mover a água para o lado", the user). Decided
        // by the drop's own seed against the share the pass removes, the same on every frame of the pass; never a bead the blade
        // already carries (state > 0: the rubber's pushing - "a palheta está excelente" - stays as it is).
        const float removed = g_fxQuality.SampleLevel(g_fxLinear, UvOf(d.pos), 0.0f).x;
        const bool untouched = FxUntouched(state, removed, d.seed);
        if (rider || (FxRider(d.seed) && moving && !untouched)) {
            if (!rider) d.vel = counted; // (taken up now: it goes with the blade, whatever it ran with - FxPushedVelocity)
            d.carried += 5.0f * dt;
            life = (moving && dot(counted, d.vel) >= 0.0f) ? 1.0f : 0.0f;
            d.vel = counted + (d.vel - counted) / (1.0f + 10.0f * dt);
            pos = d.pos + blade * dt * 0.8f * kFxBladeShare;
        } else if (untouched) {
            // (the rubber did not touch it: nothing changes)
        } else if (moving && !FxBladeTurnedOnIt(state, d.vel, counted)) {
            // Pushed: it follows at a part of the blade's velocity - from the first contact (state 0), not eased from the way it ran
            // (FxPushedVelocity: a drop running up the glass at speed met by the returning blade) - and is moved with the blade.
            const float2 target = counted * FxPushShare(d.seed);
            d.vel = FxPushedVelocity(d.vel, target, dt, state <= 0.0f);
            // This plugin's own: the rubber does not pass over water. A drop it reaches is put just ahead of its line and rides
            // there, stroke after stroke of the frame, as the water a blade pushes before it: a bead of water that travels with
            // the rubber and is left where the stroke ends, outside the swept fan - to run down from there or dry. By the
            // reference's rules a drop the sweep overtook stayed BEHIND the rubber's line, was carried there and stood in the
            // returning blade's way: pushed back and forth ("jogando as gotas de um lado para o outro", the user, 2026-11-16);
            // taken off by the rubber instead (this file's version of 12:50) it read as rain erased, not moved ("ela apaga a
            // chuva ao invés de mover a água para o lado").
            const float bladeSpeed = length(blade);
            pos = d.pos + blade / max(bladeSpeed, 1e-6f) * max(kOwnRubberLead - aheadOfRubber, 0.0f);
            if (GlassAt(pos + 0.06f * d.vel, 0.0f, 0.25f * g_fxBorn.z) < 0.5f) life = 0.0f; // pushed off the glass
            life = min(life, kOwnPushedLife); // (what the blade has carried lasts a few seconds where it is left)
            stick = 0.0f;
            state = 1.0f;
        } else if (removed >= 0.5f) {
            // The blade stands, or the drop runs against it: squeezed out from under it, drying.
            // (out from where its rubber presses: a worn blade's lifted tip squeezes nothing - with no wear the cover alone)
            const float e = 0.005f;
            const float gx = Pressed(d.pos + float2(e, 0.0f)) - Pressed(d.pos - float2(e, 0.0f));
            const float gy = Pressed(d.pos + float2(0.0f, e)) - Pressed(d.pos - float2(0.0f, e));
            pos = d.pos - float2(gx, gy) * e;
            life -= dt;
            d.vel = 0.0f;
            stick = 1.0f;
            state = 0.0f;
        } else {
            state = 0.0f; // (under a worn rubber that does not touch the glass here: a free drop again, its water its own)
        }
    } else {
        state = saturate(state - 0.5f);
        if (rider) life = min(life - 20.0f * dt, 1.0f);
    }

    // ---- Free on the glass ----
    float size = d.size;
    if (state <= 0.0f && !rider) {
        // (a drop standing on the glass - stuck, or held by the force's ramp - lasts longer: it loses no water along a path and the
        // rain's air is near saturated, so it hardly dries; it goes by joining others and running off. Drops gather on the glass of a
        // vehicle standing in the rain. Round 7's first version counted only drops still holding their stick budget: the glass of a
        // standing vehicle emptied - the bench's parked drops 2.0 -> 1.6 %, a storm's 5.5 -> 3.5 %)
        const bool held = life <= kFxLifeFresh && dot(d.vel, d.vel) < g_fxTune.w * g_fxTune.w;
        life -= FxAgeing(life, dt) * g_fxAir.w * (held ? g_fxShape.z : 1.0f);
        if (frac(d.seed * 13539.5166f) > 0.3f) life -= 5.0f * dt * wet;
        const float edge = FxEdge(GlassAt(pos, 4.0f, g_fxBorn.z));
        const float edgeSlow = FxEdgeSlow(edge);
        life -= dt * FxEdgeDrain(edge);
        d.impact *= FxImpactKeep(dt);
        const float headwind = g_fxGain.z;
        d.grown = FxGrownTarget(headwind) + (d.grown - FxGrownTarget(headwind)) * FxGrownKeep(dt);
        life -= 0.5f * dt * headwind;

        if (state == 0.0f) {
            // The force on the drop, in g: gravity less the vehicle's acceleration, and the drag of the air that runs over the
            // glass at the drop's own place, quadratic in its speed; across it the glass's unevenness. All along the glass.
            const float2 air = AirAt(pos);
            const float airSpeed = sqrt(dot(air, air) + g_fxAir.z * g_fxAir.z);
            const float3 force = float3(g_fxForce.xy + g_fxAir.x * airSpeed * air, g_fxAir.y * airSpeed * g_fxAir.z);
            const float forceLen = length(force);
            const float2 inPlane = force.xy;
            const float inLen = length(inPlane);
            const float2 across = inLen > 1e-6f ? float2(inPlane.y, -inPlane.x) / inLen : float2(1.0f, 0.0f);
            const float2 n = Unevenness(pos, 128.0f);
            const float kick = (FxKick(n.x) + 0.35f * FxKick(n.y)) * (1.0f - min(abs(force.z), 1.0f)) * min(2.0f * forceLen, 2.0f);
            float2 acc = (inPlane + across * kick * g_fxGain.y) * g_fxGain.x;
            const float accLenSq = dot(acc, acc);
            float2 dir = float2(0.0f, 1.0f);
            if (accLenSq > 1e-12f) {
                dir = acc * rsqrt(accLenSq);
                const float2 side = float2(dir.y, -dir.x);
                const float2 ahead = pos + kFxSteerAhead * dir;
                const float4 a = g_fxWater.SampleLevel(g_fxLinear, UvOf(ahead + kFxSteerSide * side), 2.5f);
                const float4 b = g_fxWater.SampleLevel(g_fxLinear, UvOf(ahead - kFxSteerSide * side), 2.5f);
                // (this plugin's own: the reference's steering is an absolute number, sized for its force scale - with ours it was up
                // to three times the force itself, and a drop beside a trail ran sideways faster than it fell. A share of the force
                // on the drop at most: the water it meets turns it aside, it does not drive it)
                const float steer = kFxSteerGain * (FxSteerWater(a.z, a.w) - FxSteerWater(b.z, b.w));
                const float most = kOwnSteerShare * sqrt(accLenSq);
                acc -= clamp(steer, -most, most) * side;
            }
            d.impact = max(d.impact, clamp(0.2f * force.z, 0.0f, 0.6f)); // (the air pressing it onto the glass flattens it)
            // Its shape at rest: drawn longer along the force on it - downward on upright glass, along the air at speed -, more so
            // the larger it is; it settles there in a quarter of a second.
            {
                const float2 shapeNow = FxShapeDoubled(FxShapeAxis(d.spare), FxShapeElongation(d.spare));
                const float2 shapeTo = inLen > 1e-4f ? FxShapeDoubled(inPlane / inLen, FxRestElongation(inLen, d.size) * g_fxShape.y) : float2(0.0f, 0.0f);
                d.spare = FxPackDoubled(lerp(shapeTo, shapeNow, exp(-dt / 0.25f)));
            }
            // (what frees a drop and what holds it again is the force itself, not the turn the water gives it)
            const float accLen = sqrt(accLenSq);
            float2 v;
            if (life > kFxLifeFresh) {
                life -= dt;
                v = d.vel + acc * dt;
            } else {
                const float speed = length(d.vel);
                const float2 heading = speed > 1e-9f ? d.vel / speed : dir;
                v = d.vel * FxTurnKeep(dt, crowd, dot(heading, dir));
                if (flowSq > 0.001f) {
                    const float2 target = flow / flowLen * speed;
                    v = target + (v - target) * FxFlowKeep(dt, flowSq);
                }
                // (a large drop runs faster than in proportion: rivulet heads go at 10-30 cm/s - round 9b)
                const float past = max(d.size - 1.0f, 0.0f);
                if (stick <= 0.0f) v += acc * dt * FxForceGain(edgeSlow) * (FxSizeSpeed(d.size) + g_fxTune5.x * past * past);
                // This plugin's own (below, kOwn*): what runs across the force dies out, the contact line drags, and under the
                // force that frees a drop a running one holds again.
                const float accNow = length(acc);
                const float2 way = accNow > 1e-9f ? acc / accNow : dir;
                const float alongWay = dot(v, way);
                v = way * alongWay + (v - way * alongWay) / (1.0f + kOwnAcrossDies * dt);
                // (holding: by the same size-weighted force the stick budget is spent by, over a ramp - a hard step at one force
                // made a drop stop and go with every gust)
                // (round 9: the ramp holds the small drops only - from 0.0007-0.0014 it held a mid-size drop on upright glass to 4 mm/s
                // -, and the drag on a running drop is lower: 1.2 a second kept the largest joined drop under 7 cm/s)
                const float hold = 1.0f - smoothstep(g_fxTune4.z, g_fxTune4.w, accLen * (kOwnHeavyFrom + d.size));
                v /= 1.0f + (g_fxTune3.w + kOwnHolds * hold) * dt;
                // (round 11: under the weight that frees a drop nothing moves it by itself - it stays where it landed until a runner, a
                // landing drop, a blade or its ageing takes it; the reference's time budget let it crawl down at a few millimetres a
                // second for minutes, and with drizzle's fine drops the glass would be full of crawling dots. Only a drop already slower
                // than a standing one is pinned: a runner losing water slows through the hold and the drag first. g_fxTune5.z: the share of
                // the drops this applies to, by the drop's own seed - all of them on a standing vehicle, none from about 30 km/h: at speed the
                // stagnation zone held its small drops and the cover at 90 km/h grew a seventh, the thick water's blur with it - bench)
                if (frac(d.seed * 7919.37f) < g_fxTune5.z && FxPinned(length(v), g_fxTune.w, accLen * (kOwnHeavyFrom + d.size), g_fxTune4.x, flowSq)) v = 0.0f;
            }
            // (this plugin's own: a larger drop is the first to let go - its weight grows faster than the line that holds it -, so
            // how many drops run standing still follows the pane's own slope: most of the large ones on upright glass, fewer on a
            // raked screen, none on a roof hatch; with one threshold for every size a few degrees of rake switched all of them)
            // (round 9: the drop's own weight - the force times its size, as the stick budget counts it - spends the budget from the
            // critical size up: on upright glass a drop of size 0.6 lets go in some three seconds, of size 1 in one, a joined drop at
            // once; the reference's rule spent nothing below 0.001, which is size 0.75 on upright glass, and only time freed the rest.
            // The film flowing past spends it as before)
            stick -= g_fxTune4.y * steps * max(accLen * (kOwnHeavyFrom + d.size) - g_fxTune4.x, 0.0f) + 3.0f * steps * max(flowSq - 0.001f, 0.0f);
            size = max(size - length(v) * dt, 0.0f); // the water it leaves along its path
            d.vel = v;
        }
        d.vel *= 1.0f - 0.1f * edgeSlow * steps;
        float2 move = d.vel * dt;
        const float moved = length(move);
        if (moved > 0.0f) {
            if (state == 0.0f) move *= min(moved, kFxStepMost * steps) / moved;
            pos += move;
        }
        const bool off = GlassAt(d.pos, 0.0f, 0.25f * g_fxBorn.z) <= 0.0f || any(pos < 0.0f) || any(pos > g_fxPane.xy);
        if (off) life = 0.0f;
    }

    d.pos = pos;
    d.life = life;
    d.size = size;
    d.stick = stick;
    d.wiper = state;
    g_fxDrops[id.x] = d;
    // (the drops' motion for the log, an eighth of them a step: standing or running, how fast - in 0.1 mm/s)
    // (round 11: a different eighth every frame, picked by a hash of the place - the frame's number is g_fxCount.w over 16. The same
    // eighth every frame was the one the emitter fills first, and the counts read up to 8 times too high until the ring was full; an eighth
    // by the place's last bits, turning with the frame, read 0 on seven frames of eight for the same reason - most drops sit in the
    // emitter's first places, every eighth one)
    if ((rr_hash(id.x) & 7u) == ((g_fxCount.w >> 4u) & 7u) && life > 0.0f) {
        const uint speed = (uint)min(length(d.vel) * kFxUnitMetres * 10000.0f, 4.0e8f);
        if (length(d.vel) > g_fxTune3.x) {
            InterlockedAdd(g_fxStats[1], 1u);
            InterlockedAdd(g_fxStats[2], speed);
            InterlockedMax(g_fxStats[3], speed);
        } else {
            InterlockedAdd(g_fxStats[0], 1u);
        }
    }
}
