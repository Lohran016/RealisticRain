// entries: cs:CSFxMicro=fxw_micro_step cs:CSFxMicroRemap=fxw_micro_remap
// The micro map of the "reference" water (round 11; the rules: common/fxw_micro.hlsli): the droplets too small to be drops, at half
// the water map's size, updated in place once a frame per pane (CSFxMicro) and carried to the same place of the glass when the pane
// is measured anew (CSFxMicroRemap). Its own file: the group sums need groupshared memory, which the water map's pixel and vertex
// entries may not declare - it takes the water map's declarations (FxWaterCB, FxRemapCB, the maps) from shaders/fxw_water.hlsl.
#include "fxw_water.hlsl"

// The micro map of the new pane, read in a copy of the old one at the same point of the glass (a packed texel: the nearest, never
// filtered); nothing outside the old rectangle. Without it a pane measured anew would drop its droplets again - the "sumindo" of round 6.
[numthreads(8, 8, 1)]
void CSFxMicroRemap(uint3 id : SV_DispatchThreadID) {
    uint mw, mh;
    g_fmMicro.GetDimensions(mw, mh);
    if (id.x >= mw || id.y >= mh) return;
    const float2 uvWas = FrOldUv((float2(id.xy) + 0.5f) / float2(mw, mh));
    uint v = 0u;
    if (all(uvWas >= 0.0f) && all(uvWas <= 1.0f)) v = g_fmMicroOld.Load(int3(min(int2(uvWas * float2(mw, mh)), int2(mw - 1u, mh - 1u)), 0));
    g_fmMicro[id.xy] = v;
}

// ---- The micro map (round 11; common/fxw_micro.hlsli FxMicroStep) ----------------------------------------------------------------
// At half the water map's size, in place: per texel the water map's 2 x 2 texels under it, each through the rules on its own
// (FxMicroChild: its trail now and in the frame before, its drops' bodies, the blades' pass over it), and the pane's rates (FxWaterCB
// g_fwMicro*). Each group sums its coverage for the logs (one atomic add a group).
groupshared float gsMicroCover[64];
groupshared float gsMicroCoverRadius[64];
groupshared float gsMicroDryCover[64];
groupshared float gsMicroDry[64];

[numthreads(8, 8, 1)]
void CSFxMicro(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    uint mw, mh;
    g_fmMicro.GetDimensions(mw, mh);
    float cover = 0.0f, coverRadius = 0.0f, dryCover = 0.0f, dry = 0.0f;
    [branch] if (id.x < mw && id.y < mh) {
        const int2 t = int2(id.xy);
        const float2 uv = (float2(t) + 0.5f) / float2(mw, mh);
        uint ww, wh, wl;
        g_fwWater.GetDimensions(0u, ww, wh, wl);
        // (the trail's drying this frame, as PSFxFade has it: its patches, the air over the glass)
        const float dryPatch = FxDryPatch(Pattern(uv * g_fwPane.xy * 2.2f * 16.0f, 0xD21u));
        const float dried = lerp(g_fwDry.y, g_fwDry.x, dryPatch) * FxDryByAir(g_fwAir.x);
        // (the deposit's patches: the classic's ~4 cm noise, drifting a few mm a second - glass metres)
        const float tNow = g_fwSize.w;
        FxMicroHere h = FxMicroHereEmpty(g_fwFog.y, 0.4f + 1.2f * RainValueNoise(uv * g_fwPane.xy * g_fwMicro2.w * 23.0f + float2(-tNow * 0.05f, tNow * 0.07f), 29u),
                                         g_fwDry.w);
        float trailMean = 0.0f;
        [unroll] for (uint k = 0u; k < 4u; ++k) {
            const int3 at = int3(min(2 * t + int2(k & 1u, k >> 1u), int2(ww - 1u, wh - 1u)), 0);
            const float4 now = g_fwWater.Load(at);
            const float4 was = g_fmWaterBefore.Load(at);
            // (the blades: where their line passed this frame, the share their pass removes - the quality record's w is that pass, faded
            // at the rubber's ends; with the record missing, the white stand-in gives the cover every frame as before)
            float wiped = 0.0f, bladeHere = 0.0f;
            if (g_fwFog.x > 0.5f) {
                const float4 q = g_fwQuality.Load(at);
                bladeHere = g_fwWipers.Load(at).w;
                wiped = bladeHere * q.w * q.x;
            }
            // (how fast the body there in the frame before moved, m/s: the map's flow is 10 x its profile x its velocity in atlas units a
            // second - PSFxSplat -, clamped at 1: up to some 0.15 m/s. None where a blade lies or passes this frame, its rubber or its edge:
            // water it pushes rides on with it and is no runner - at a stroke's end, where the blade turns, it left droplets no pass ever
            // wiped; the review, finding 4)
            const float speedWas = bladeHere > 0.05f ? 0.0f : length(was.xy) / (10.0f * max(was.w, 0.05f)) * g_fwMicro2.w;
            FxMicroChild(h, now.z, was.z, now.w, wiped, dried, was.w, speedWas);
            trailMean += 0.25f * now.z;
        }
        // (a runner has just left some of it: how wet the glass round is - the trails over a window of some 3 cm, the water map's level
        // nearest it on every preset (24-36 mm): one track keeps under a quarter of it; at level 3, 12 mm on Ultra and Experimental, the
        // runner's own track gated its droplets out - the review, finding 2 -, and the patch its droplets fall in, a 2 x 2 block's,
        // another for each generation)
        [branch] if (h.runner > 0.0f) {
            const float texelM = g_fwPane.x * g_fwMicro2.w / (float)ww;
            const uint lv = (uint)clamp(round(log2(0.03f / max(texelM, 1e-5f))), 3.0f, (float)(wl - 1u));
            uint wv, hv, lvs;
            g_fwWater.GetDimensions(lv, wv, hv, lvs);
            h.wetAround = g_fwWater.Load(int3(min(int2((id.xy * 2u) >> lv), int2(wv - 1u, hv - 1u)), lv)).z;
            h.trailPatch = 2.0f * rr_unorm(rr_hash3((uint)t.x >> 1u, (uint)t.y >> 1u, FxMicroGeneration(g_fmMicro[t]) + 0x3Du));
        }
        FxMicroRates r;
        r.deposit = g_fwMicro0.x;
        r.radiusIn = g_fwMicro0.y;
        r.coarsen = g_fwMicro0.z;
        r.overrun = g_fwMicro0.w;
        r.wet = g_fwMicro1.x;
        r.beadGain = g_fwMicro1.y;
        r.beadRadius = g_fwMicro1.z;
        r.decay = g_fwMicro1.w;
        r.uptake = g_fwMicro2.x;
        r.cap = g_fwMicro2.y;
        r.trailSize = g_fwMicro3.x;
        r.trailGate = g_fwMicro3.y;
        // The spray of the vehicle ahead (2026-11-17; src/simulation/follow_spray.h): its mist and medium drops (50 and 150 um) land as spots
        // of 0.1-0.4 mm - more where its cloud reaches the pane (FxSprayShare: the lower glass under a car's low cloud, the near side of a lead
        // in the next lane) -, on the open glass like the rain's small drops, and coarsen the droplets there; at a 1 s gap behind a semi, half
        // the glass spotted in about a second (the study's t50). Water, drawn as water - the micro droplets' lenses -, never a veil.
        [branch] if (g_fwSpray0.x > 0.0f) {
            const float share = FxSprayShare(uv.y, (uv.x - 0.5f) * g_fwPane.x * g_fwMicro2.w, g_fwSpray1, g_fwSpray2);
            const float sd = g_fwSpray0.x * share;
            r.radiusIn = (r.deposit * r.radiusIn + sd * g_fwSpray0.y) / max(r.deposit + sd, 1e-6f);
            r.deposit += sd;
            r.coarsen += g_fwSpray0.z * share;
        }
        const uint packed = g_fmMicro[t];
        FxMicroTexel m;
        m.cover = FxMicroCover(packed);
        m.radius = FxMicroRadius(packed);
        m.gen = FxMicroGeneration(packed);
        m.trail = FxMicroTrail(packed) ? 1u : 0u;
        const FxMicroTexel o = FxMicroStep(m, h, r);
        const uint h1 = rr_hash3(id.x, id.y, asuint(g_fwMicro2.z)), h2 = rr_hash(h1 + 0x6D2Bu);
        g_fmMicro[t] = FxMicroMarkTrail(FxMicroPack(o.cover, o.radius, o.gen, rr_unorm(h1), rr_unorm(h2)), o.trail);
        cover = o.cover;
        coverRadius = o.cover * o.radius;
        // (glass with no water now: no trail over 0.3, no drop's body)
        if (max(0.9f * trailMean, h.drops) < 0.3f) {
            dryCover = o.cover;
            dry = 1.0f;
        }
    }
    gsMicroCover[gi] = cover;
    gsMicroCoverRadius[gi] = coverRadius;
    gsMicroDryCover[gi] = dryCover;
    gsMicroDry[gi] = dry;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint s = 32u; s > 0u; s >>= 1u) {
        if (gi < s) {
            gsMicroCover[gi] += gsMicroCover[gi + s];
            gsMicroCoverRadius[gi] += gsMicroCoverRadius[gi + s];
            gsMicroDryCover[gi] += gsMicroDryCover[gi + s];
            gsMicroDry[gi] += gsMicroDry[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0u) {
        InterlockedAdd(g_fmStats[0], (uint)(gsMicroCover[0] * 1000.0f + 0.5f));
        InterlockedAdd(g_fmStats[1], (uint)(gsMicroCoverRadius[0] * 1000.0f + 0.5f));
        InterlockedAdd(g_fmStats[2], (uint)(gsMicroDryCover[0] * 1000.0f + 0.5f));
        InterlockedAdd(g_fmStats[3], (uint)(gsMicroDry[0] + 0.5f));
    }
}
