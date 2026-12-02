// entries: vs:VSFxFull=fxw_full_vs ps:PSFxFade=fxw_fade_ps vs:VSFxSplat=fxw_splat_vs ps:PSFxSplat=fxw_splat_ps ps:PSFxMip=fxw_mip_ps ps:PSFxFinalize=fxw_finalize_ps ps:PSFxFog=fxw_fog_ps cs:CSFxRemapDrops=fxw_remap_drops ps:PSFxRemap=fxw_remap_ps ps:PSFxTraces=fxw_traces_ps
// The water map of the "reference" water (Config::waterLook = Reference; rules and their source: common/fxw_rules.hlsli).
// Every frame, per pane:
//   (shaders/fxw_wipers.hlsl: the blades' swept area as a map - their velocity, the place along the rubber, their cover - and what
//   a worn rubber's pass does there: the share of the water it removes, the film and the rivulets it leaves)
//   PSFxFade      the map of the frame before -> this frame's: only the trail (z) stays, dried in patches and wiped; xy and w empty
//   VS/PSFxSplat  every drop stamped anew as a mesa (flow in xy, its trail stamp in z, its body in w)
//   PSFxMip       the map's mips, each level a cubic B-spline of the one above (reads between levels are smooth, not blocky)
//   PSFxFinalize  the surface the glass material reads: the slope of max(trail, drops) taken at LOD 1.5, and the raw amounts
//   PSFxFog       the thick-water scalar, with its memory; and how lately a blade passed
//   PSFxTraces    (panes with blades) what worn blades left: the film, its droplets, the rivulets (common/fxw_wear.hlsli)
//   (round 11: shaders/fxw_micro.hlsl CSFxMicro, the micro map in place - the droplets too small to be drops -, with this file's
//   declarations)
// and when the pane is measured anew (src/graphics/rain_system.cpp, the classic water's RemapPane):
//   CSFxRemapDrops / PSFxRemap   the drops, the trail, the thick water and the traces moved to the same place of the glass on the new pane
//   (and fxw_micro.hlsl CSFxMicroRemap the micro map)
#include "common/random.hlsli"
#include "common/bspline.hlsli"
#include "common/rain_film.hlsli"
#include "common/fxw_rules.hlsli"
#include "common/fxw_wear.hlsli"
#include "common/fxw_micro.hlsli"
#include "common/fxw_spray.hlsli"

struct FxDrop { // shaders/fxw_sim.hlsl
    float2 pos;
    float2 vel;
    float life;
    float size;
    float seed;
    float carried;
    float grown;
    float stick;
    float wiper;
    float impact;
    float pushed;
    float spare;
};

cbuffer FxWaterCB : register(b0) {
    float4 g_fwPane;   // xy the pane in atlas units, zw one over that
    float4 g_fwDry;    // x what the trail loses this frame in the fast patches, y elsewhere (whole steps of the 8-bit map), z the cap, w dt
    float4 g_fwSize;   // xy the texels of the texture read (the mip pass: the level above), z the drops' radius scale, w the time (s)
    float4 g_fwFog;    // x 1: the wipers' map is bound, y the rain (0..1), z the share of a worn blade's film that beads (FxTracesStep)
    float4 g_fwAir;    // x the air's speed over the glass (m/s): it dries the thin sheets; the traces pass: y how fast a worn blade's film
                       // clears (um/s: FxClearingRate), z the time modulo kFxTracesPeriod (s), w the film's thickest band over its mean
                       // (FxSmearMost)
    // (round 11, the micro map's pass - common/fxw_micro.hlsli FxMicroRates)
    float4 g_fwMicro0; // x deposit (a second), y the new droplets' radius (mm), z coarsening (a second), w overrun (a second)
    float4 g_fwMicro1; // x wet (0..1), y bead gain, z bead radius (mm), w drying at 0.42 mm (a second)
    float4 g_fwMicro2; // x uptake under a body (a second), y the cap, z the frame's seed (uint bits), w metres of glass per atlas unit
    float4 g_fwMicro3; // the droplets a runner leaves: x their size at 0.1 m/s (mm; 0: none), y the pane's gate (0..1); zw 0
    // (2026-11-17, the micro map's pass) The spray of the vehicle ahead (src/simulation/follow_spray.h): x the coverage its mist and medium
    // drops lay a second at the pane's mean, y their spots' radius (mm), z their coarsening a second; w 0. And FxSprayShare's band and lateral
    // (common/fxw_spray.hlsli).
    float4 g_fwSpray0;
    float4 g_fwSpray1;
    float4 g_fwSpray2;
};

StructuredBuffer<FxDrop> g_fwDrops : register(t0);
Texture2D<float4> g_fwWater : register(t1);  // the water map (the fade: the frame before's; the mip pass: one level of it)
Texture2D<float4> g_fwWipers : register(t2);
Texture2D<float2> g_fwFogBefore : register(t3); // x the thick-water scalar, y how lately a blade passed (1: just now)
Texture2D<float4> g_fwQuality : register(t4);   // what this frame's pass of a worn rubber does (fxw_wipers.hlsl): x the share it removes,
                                                // y the film it lays, z the rivulets, w laid this frame; mips
Texture2D<float4> g_fwTracesBefore : register(t5); // the traces of the frame before (PSFxTraces)
SamplerState g_fwLinear : register(s0);
// (round 11, shaders/fxw_micro.hlsl CSFxMicro / CSFxMicroRemap: common/fxw_micro.hlsli)
Texture2D<float4> g_fmWaterBefore : register(t6); // the water map of the frame before (its trail: how much dried this frame)
Texture2D<uint> g_fmMicroOld : register(t7);      // the micro map as it was (the remap's copy)
RWTexture2D<uint> g_fmMicro : register(u1);       // the micro map, updated in place (each thread its own texel)
RWBuffer<uint> g_fmStats : register(u2);          // x the coverage summed (x 1000 a group), y coverage x radius (mm), z the coverage on dry
                                                  // glass, w the dry texels

cbuffer FxRemapCB : register(b1) { // (CSFxRemapDrops, PSFxRemap: new glass point = A old + b, as shaders/remap.hlsl RemapCB)
    float4 g_frA;   // A row major: (a11, a12, a21, a22)
    float4 g_frB;   // xy b (m), zw the new pane (m)
    float4 g_frOld; // xy the old pane (m), z metres of glass per atlas unit, w the drops' capacity
};
RWStructuredBuffer<FxDrop> g_frDrops : register(u0);

struct FullOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

FullOut VSFxFull(uint id : SV_VertexID) {
    FullOut o;
    o.uv = float2((id << 1u) & 2u, id & 2u);
    o.pos = float4(o.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}

// A smooth pattern 0..1, `p` in cells.
float Pattern(float2 p, uint salt) {
    float2 i = floor(p), f = p - i;
    float2 w = f * f * (3.0f - 2.0f * f);
    float v00 = rr_unorm(rr_hash3((uint)(int)i.x, (uint)(int)i.y, salt));
    float v10 = rr_unorm(rr_hash3((uint)(int)i.x + 1u, (uint)(int)i.y, salt));
    float v01 = rr_unorm(rr_hash3((uint)(int)i.x, (uint)(int)i.y + 1u, salt));
    float v11 = rr_unorm(rr_hash3((uint)(int)i.x + 1u, (uint)(int)i.y + 1u, salt));
    return lerp(lerp(v00, v10, w.x), lerp(v01, v11, w.x), w.y);
}

// ---- The trail's drying -----------------------------------------------------------------------------------------------------

float4 PSFxFade(FullOut i) : SV_Target {
    const float before = g_fwWater.Load(int3(i.pos.xy, 0)).z;
    const float patch = FxDryPatch(Pattern(i.uv * g_fwPane.xy * 2.2f * 16.0f, 0xD21u)); // (fitted: patches a few centimetres across)
    // (this plugin's own: a thin sheet dries the faster the more air runs over it - the air thins it and carries its water off;
    // the reference's trail dried at two fixed rates)
    const float dried = lerp(g_fwDry.y, g_fwDry.x, patch) * FxDryByAir(g_fwAir.x);
    // (a worn rubber wipes only the share its pass removes: where it lifts off - a hop, the tip, a torn piece - the trail stays as it
    // was. The rivulets and the film it leaves are not laid here: they live in the traces map, PSFxTraces - in this channel they would
    // draw births and steer the drops into lines)
    const float wiped = g_fwFog.x > 0.5f ? g_fwWipers.SampleLevel(g_fwLinear, i.uv, 0.0f).w * g_fwQuality.SampleLevel(g_fwLinear, i.uv, 0.0f).x : 0.0f;
    return float4(0.0f, 0.0f, FxTrailAfter(before, dried, wiped, g_fwDry.z), 0.0f);
}

// ---- The drops' stamps ------------------------------------------------------------------------------------------------------

struct SplatOut {
    float4 pos : SV_Position;
    float2 local : TEXCOORD0;             // -1..1 across the quad
    nointerpolation float4 flowStamp : TEXCOORD1; // xy the drop's velocity, z its trail stamp, w its wake k
    nointerpolation float2 freshSeed : TEXCOORD2;
};

SplatOut VSFxSplat(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    SplatOut o = (SplatOut)0;
    FxDrop d = g_fwDrops[instance];
    o.pos = float4(0.0f, 0.0f, 0.0f, 0.0f); // (a dead or carried drop: no quad)
    if (d.life <= 0.0f || d.carried > 0.0f) return o;
    const float radius = FxRadius(d.grown, d.size, d.life, d.impact) * g_fwSize.z;
    if (radius <= 0.0f) return o;
    const bool pushed = d.pushed > 0.1f;
    const float speed = length(d.vel);
    const float2 dir = speed > 1e-6f ? d.vel / speed : float2(0.0f, 1.0f);
    const float2 side = float2(dir.y, -dir.x);
    // (a drop a blade pushes: no wake, no stretch, no trail)
    const float k = pushed ? 1.0f : FxWake(speed);
    const float reach = pushed ? 0.0f : FxStretch(radius, speed);
    const float2 corner = float2((vertex & 1u) ? 1.0f : -1.0f, (vertex & 2u) ? 1.0f : -1.0f);
    // A drop at rest is drawn longer along its shape's axis (the force on it, a slantwise landing) and a little narrower.
    const float elong = FxShapeElongation(d.spare);
    [branch] if (speed < 0.02f && elong > 0.01f && !pushed) {
        const float2 axis = FxShapeAxis(d.spare);
        const float2 across = float2(axis.y, -axis.x);
        const float2 atRest = d.pos + (across * (corner.x * radius * (1.0f - 0.3f * elong)) + axis * (corner.y * radius * (1.0f + elong))) * kFxQuad;
        const float2 uvRest = atRest * g_fwPane.zw;
        o.pos = float4(uvRest * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
        o.local = corner;
        o.flowStamp = float4(d.vel, FxTrailStamp(d.size, pushed), 1.0f);
        o.freshSeed = float2(FxFresh(d.impact), d.seed);
        return o;
    }
    // The quad: kFxQuad of the radius, wider by the wake; along its way longer by the stretch, at both ends.
    const float2 at = d.pos + (side * (corner.x * radius) + dir * (corner.y * (radius + reach))) * (kFxQuad * k);
    const float2 uv = at * g_fwPane.zw;
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.local = corner;
    o.flowStamp = float4(d.vel, FxTrailStamp(d.size, pushed), k);
    o.freshSeed = float2(FxFresh(d.impact), d.seed);
    return o;
}

float4 PSFxSplat(SplatOut i) : SV_Target {
    const float fresh = i.freshSeed.x;
    const float noise = Pattern(i.local * FxOutlineScale(fresh) * 16.0f + i.freshSeed.y * 977.0f, 0x5EEDu); // (fitted: two to four lobes around)
    const float2 q = i.local * FxOutline(noise, fresh);
    const float d = length(q);
    if (d > 1.0f) discard;
    const float p = FxProfile(d, i.flowStamp.w, fresh);
    // (premultiplied by the profile, laid over what is there: a later drop covers, bodies join as a union)
    return float4(clamp(10.0f * p * i.flowStamp.xy, -1.0f, 1.0f), p * i.flowStamp.z, p);
}

// ---- Smooth mips ------------------------------------------------------------------------------------------------------------

float4 PSFxMip(FullOut i) : SV_Target {
    Cubic c = CubicTaps(i.uv, g_fwSize.xy);
    return (g_fwWater.SampleLevel(g_fwLinear, float2(c.p0.x, c.p0.y), 0.0f) * c.g0.x + g_fwWater.SampleLevel(g_fwLinear, float2(c.p1.x, c.p0.y), 0.0f) * c.g1.x) * c.g0.y +
           (g_fwWater.SampleLevel(g_fwLinear, float2(c.p0.x, c.p1.y), 0.0f) * c.g0.x + g_fwWater.SampleLevel(g_fwLinear, float2(c.p1.x, c.p1.y), 0.0f) * c.g1.x) * c.g1.y;
}

// ---- The surface the material reads -----------------------------------------------------------------------------------------

float HeightAt(float2 uv) {
    const float4 w = g_fwWater.SampleLevel(g_fwLinear, uv, kFxSlopeLod);
    return FxHeight(w.z, w.w);
}

float4 PSFxFinalize(FullOut i) : SV_Target {
    const float2 e = kFxSlopeStep * g_fwPane.zw;
    const float sx = FxSlopeStored(HeightAt(i.uv + float2(e.x, 0.0f)), HeightAt(i.uv - float2(e.x, 0.0f)));
    const float sy = FxSlopeStored(HeightAt(i.uv + float2(0.0f, e.y)), HeightAt(i.uv - float2(0.0f, e.y)));
    const float4 raw = g_fwWater.SampleLevel(g_fwLinear, i.uv, 0.0f);
    return float4(saturate(sx), saturate(sy), saturate(raw.z), saturate(raw.w));
}

// ---- Thick water ------------------------------------------------------------------------------------------------------------

float2 PSFxFog(FullOut i) : SV_Target {
    // Sixteen taps on a spiral inside the radius: the mean drop cover of the place.
    float sum = 0.0f;
    for (uint k = 0u; k < 16u; ++k) {
        const float r = sqrt(((float)k + 0.5f) / 16.0f);
        const float a = (float)k * 2.39996323f;
        const float2 at = i.uv + float2(cos(a), sin(a)) * r * kFxFogRadius * g_fwPane.zw;
        sum += g_fwWater.SampleLevel(g_fwLinear, at, 4.5f).w;
    }
    const float around = 3.0f * sum / 16.0f;
    const float2 before = g_fwFogBefore.SampleLevel(g_fwLinear, i.uv, 0.0f);
    // (as much as a worn rubber's pass removes: where it lifts off the thick water stays, and the timer is not set there - the micro
    // droplets and the thick water come back in the tip's wedge and a torn piece's band. The quality record's LOD 3 is this map's size)
    const float wiped = g_fwFog.x > 0.5f ? g_fwWipers.SampleLevel(g_fwLinear, i.uv, 2.5f).w * g_fwQuality.SampleLevel(g_fwLinear, i.uv, 2.5f).x : 0.0f;
    const float under = g_fwFog.x > 0.5f ? g_fwWipers.SampleLevel(g_fwLinear, i.uv, 0.0f).w * g_fwQuality.SampleLevel(g_fwLinear, i.uv, 3.0f).x : 0.0f;
    // (the glass a blade has just passed keeps clear of micro droplets and thick water for a while: the timer falls with the
    // trail's slow drying, some twenty seconds)
    return float2(FxFog(before.x, around, g_fwDry.w, wiped, g_fwDry.z), FxWipedLately(before.y, under, g_fwDry.y));
}

// ---- What worn blades left (common/fxw_wear.hlsli FxTracesStep) -----------------------------------------------------------------
// At half the water map's size: per texel the 2 x 2 texels of the blades' quality record as one (FxTracesGather: laid if any was), the
// flow of the water map of now (a running drop takes a row of beads).
float4 PSFxTraces(FullOut i) : SV_Target {
    const int2 t = int2(i.pos.xy);
    const float4 before = g_fwTracesBefore.Load(int3(t, 0));
    const int2 at = 2 * t;
    const float4 q = FxTracesGather(g_fwQuality.Load(int3(at, 0)), g_fwQuality.Load(int3(at + int2(1, 0), 0)), g_fwQuality.Load(int3(at + int2(0, 1), 0)),
                                    g_fwQuality.Load(int3(at + int2(1, 1), 0)));
    const float flow = length(g_fwWater.SampleLevel(g_fwLinear, i.uv, 1.0f).xy);
    return FxTracesStep(before, q, flow, g_fwDry.w, g_fwAir.y, g_fwAir.z, g_fwAir.w, g_fwFog.z);
}

// ---- The pane measured anew: its water stays where it is on the glass ------------------------------------------------------------
// Glass points as the classic water's (shaders/remap.hlsl): x from the pane's middle, y up from its bottom, in metres. The atlas: x
// from the left edge, y down from the top, in atlas units. A drop the new pane does not hold leaves the glass; a texel of the new
// pane outside the old one is dry.

float2 FrTurn(float2 v) { return float2(dot(g_frA.xy, v), dot(g_frA.zw, v)); }

[numthreads(64, 1, 1)]
void CSFxRemapDrops(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)g_frOld.w) return;
    FxDrop d = g_frDrops[id.x];
    if (d.life <= 0.0f) return;
    const float unit = g_frOld.z;
    const float2 was = float2(d.pos.x * unit - 0.5f * g_frOld.x, g_frOld.y - d.pos.y * unit);
    const float2 now = FrTurn(was) + g_frB.xy;
    d.pos = float2((now.x + 0.5f * g_frB.z) / unit, (g_frB.w - now.y) / unit);
    const float2 vel = FrTurn(float2(d.vel.x, -d.vel.y));
    d.vel = float2(vel.x, -vel.y);
    if (any(d.pos < 0.0f) || d.pos.x > g_frB.z / unit || d.pos.y > g_frB.w / unit) d.life = 0.0f;
    g_frDrops[id.x] = d;
}

// The point of the old pane (its uv) at a point of the new one (uv).
float2 FrOldUv(float2 uv) {
    const float2 now = float2((uv.x - 0.5f) * g_frB.z, (1.0f - uv.y) * g_frB.w);
    const float2 q = now - g_frB.xy;
    const float det = g_frA.x * g_frA.w - g_frA.y * g_frA.z;
    const float2 was = float2(g_frA.w * q.x - g_frA.y * q.y, -g_frA.z * q.x + g_frA.x * q.y) / det;
    return float2(was.x / g_frOld.x + 0.5f, 1.0f - was.y / g_frOld.y);
}

// A map of the new pane (the water map's level 0: the trail; the thick water and how lately a blade passed) read in the old map at
// the same point of the glass.
float4 PSFxRemap(FullOut i) : SV_Target {
    const float2 uvWas = FrOldUv(i.uv);
    if (any(uvWas < 0.0f) || any(uvWas > 1.0f)) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    return g_fwWater.SampleLevel(g_fwLinear, uvWas, 0.0f);
}
