#ifndef RR_STREAKS_HLSLI
#define RR_STREAKS_HLSLI
// What a wiper blade leaves where its rubber does not wipe clean (the design notes): defects at fixed places
// along the rubber - nicks in the truck's blades, grit that comes and goes - each drawing a thin line of water along the arc
// it sweeps. How much water a line holds comes from what the blade was pushing there (the wipe record, shaders/fields.hlsl).
// Shared by the shaders and the unit tests (tests/test_streaks.cpp).
#include "common/compat.hlsli"
#include "common/random.hlsli"

RR_NAMESPACE_BEGIN

// ---- the wipe record: one per texel of the windshield's field (R32G32_UINT). x: when a blade last wiped it (simulation
// time, s, as float bits); y packed as below.
RR_CONST uint kWipeArmMask = 0x3u;        // bits 0-1: the arm
RR_CONST uint kWipeDirBit = 0x4u;         // bit 2: the blade's angle grew on that pass
RR_CONST uint kWipeStrokeShift = 3u;      // bits 3-10: the arm's stroke count (mod 256)
RR_CONST uint kWipeValid = 0x800u;        // bit 11: a blade has wiped here
RR_CONST uint kWipeWaterShift = 12u;      // bits 12-19: the water at the blade's edge (WaterAhead), 0..255
RR_CONST uint kWipeSeedShift = 20u;       // bits 20-29: the field's drop seed at the wipe (the last drop that ran there)
RR_CONST uint kWipeCrossed = 0x40000000u; // bit 30: a running drop has crossed it since (the seed changed): it took the water

RR_FN uint PackWipe(uint arm, uint dir, uint stroke, float water, uint seed) {
    uint w = (uint)(saturate(water) * 255.0f + 0.5f);
    return (arm & kWipeArmMask) | (dir != 0u ? kWipeDirBit : 0u) | ((stroke & 255u) << kWipeStrokeShift) | kWipeValid |
           (w << kWipeWaterShift) | ((seed & 1023u) << kWipeSeedShift);
}
RR_FN uint WipeArm(uint packed) { return packed & kWipeArmMask; }
RR_FN uint WipeDir(uint packed) { return (packed & kWipeDirBit) != 0u ? 1u : 0u; }
RR_FN uint WipeStroke(uint packed) { return (packed >> kWipeStrokeShift) & 255u; }
RR_FN float WipeWater(uint packed) { return (float)((packed >> kWipeWaterShift) & 255u) / 255.0f; }
RR_FN uint WipeSeed(uint packed) { return (packed >> kWipeSeedShift) & 1023u; }

// How wet the rubber's edge is where it wipes (0..1): the film it wipes off plus the water at its lip (uL per mm of rubber: the
// bow wave it pushes there, at least what the rubber holds from its last strokes). A glass only as wet as a blade leaves it (about
// a micrometre) floods the deep defects; a bow wave of 0.1 uL/mm, a ridge a few tenths of a millimetre high, fills them all.
RR_CONST float kFilmHead = 1.0f; // um
RR_CONST float kLoadHead = 0.1f; // uL/mm
RR_FN float WaterAhead(float filmUm, float loadUlPerMm) {
    return 1.0f - exp(-(max(filmUm, 0.0f) / kFilmHead + max(loadUlPerMm, 0.0f) / kLoadHead));
}

// The bow wave's load along each blade (CSWipeStrokes): bins over the blade's reach, from its inner radius to its tip. CSUpdate
// sums the volume its blade carries (1e-3 uL) per arm and bin into the simulation's statistics from this byte on.
RR_CONST uint kWipeLoadBins = 64u;
RR_CONST uint kWipeLoadOffset = 128u;
// From this byte on, per arm and bin as above, what the bow wave's load cap spilled this frame (1e-3 uL, which is a nanolitre;
// shaders/sim.hlsl): while the water sheet runs, its bow wave takes it back into the blades' load (shaders/sheet.hlsl
// CSSheetWipeEmit) instead of letting it vanish.
RR_CONST uint kWipeSpillOffset = kWipeLoadOffset + 4u * kWipeLoadBins * 4u;
RR_CONST uint kSimStatsBytes = kWipeSpillOffset + 4u * kWipeLoadBins * 4u;

// An arm's strokes (CSWipeStrokes): x strokes so far, y the direction of the last (+1, -1; 0 none yet). A reversal of the
// blade's turn starts the next stroke. (z, w are kept: z is the water its rubber holds.)
RR_FN float4 CountStroke(float4 state, float turn) {
    if (abs(turn) < 1e-4f) return state;
    float dir = turn > 0.0f ? 1.0f : -1.0f;
    if (state.y != 0.0f && dir != state.y) state.x = state.x + 1.0f >= 65536.0f ? 0.0f : state.x + 1.0f;
    state.y = dir;
    return state;
}

// ---- the rubber's defects
RR_CONST float kStreakCell = 0.004f; // m of rubber per defect site

struct BladeDefect {
    float s;     // where along the rubber (m from the foot of the pivot on the blade's line)
    float width; // of the line of water it leaves (m)
    float depth; // 0..1: how much of the water at the edge it lets through
    float kind;  // 0 none (or none on this pass), 1 a nick, 2 grit
};

// Defect site `cell` of arm `arm`'s blade on stroke `stroke`, going `dir`, for the blades' wear `wear` (0 new .. 1 worn,
// Wipers.Residue) of the truck whose seed is `truck`.
//  - Nicks and worn spots stay where they are: the same lines every pass, the same blades every session of that truck. Each
//    site has a fixed rank and wear is the share of sites worn, so more wear adds lines and never moves one.
//  - Half the nicks wipe badly one way only: rubber set to one side does not flip over at the reversal.
//  - Grit sticks at a site for a few strokes, then goes: lines that come and go.
RR_FN BladeDefect StreakDefectAt(uint arm, int cell, uint stroke, uint dir, float wear, uint truck) {
    BladeDefect d;
    d.s = 0.0f;
    d.width = 0.0f;
    d.depth = 0.0f;
    d.kind = 0.0f;
    uint c = (uint)(cell + 4096);
    uint h = rr_hash3(c, arm + 1u, truck);
    uint h1 = rr_hash(h), h2 = rr_hash(h1), h3 = rr_hash(h2), h4 = rr_hash(h3);
    uint life = 2u + rr_hash2(c, arm + 37u) % 5u; // strokes a grain stays: 2 to 6
    uint epoch = (stroke + rr_hash2(c, arm + 59u) % life) / life;
    uint g = rr_hash3(c, arm + 101u, truck ^ (epoch * 0x9E3779B9u));
    uint g1 = rr_hash(g), g2 = rr_hash(g1), g3 = rr_hash(g2);
    float side = rr_unorm(h4);
    float uw = rr_unorm(h2);
    if (rr_unorm(h) < 0.12f * wear * wear) {
        // A nick; set to the other side, it wipes clean this way.
        if (side >= 0.5f || (side < 0.25f) == (dir != 0u)) {
            d.s = ((float)cell + 0.15f + 0.7f * rr_unorm(h1)) * kStreakCell;
            d.width = (0.15f + 0.65f * uw * uw) * 1e-3f;
            d.depth = 0.35f + 0.65f * rr_unorm(h3);
            d.kind = 1.0f;
        }
    } else if (rr_unorm(g) < 0.004f + 0.02f * wear) {
        d.s = ((float)cell + 0.15f + 0.7f * rr_unorm(g1)) * kStreakCell;
        d.width = (0.1f + 0.3f * rr_unorm(g2)) * 1e-3f;
        d.depth = 0.25f + 0.55f * rr_unorm(g3);
        d.kind = 2.0f;
    }
    return d;
}

// How much of a defect's line is water this pass (0..1): its depth times the water at the edge, nothing below a trickle (a
// shallow defect on a glass that is only damp leaves no line).
RR_FN float StreakStrength(BladeDefect d, float water) { return d.kind > 0.0f ? smoothstep(0.1f, 0.35f, d.depth * water) : 0.0f; }

// ---- a worn blade on near-dry glass (src/simulation/blade_wear.h): its rubber, no longer lubricated, sticks and slips
// (~30 Hz) and hops - bands of glass it skipped, parallel to the blade, one every kChatterStep of its angle. The water
// lubricates it: none where its edge is wet (heavy rain, the bow wave).
RR_CONST float kChatterStep = 0.075f; // rad between bands: about 2.5 rad/s over the stick-slip's period

// How much of the water at a point the pass left there (0 wiped .. 1 a skipped band's middle). `ang` the blade angle that
// brings the blade to the point (rad), `rad` its distance from the pivot (m), `chatter` the stick-slip's strength (0..1),
// `water` how wet the rubber's edge is there (WaterAhead, 0..1).
//  - Rubber set to one side hops going one way only, until it is badly worn (chatter above 0.7: both ways).
//  - Each stroke hops at its own phase and a little faster or slower; along the blade the hop is stronger in places.
RR_FN float ChatterSkip(float ang, float rad, uint arm, uint stroke, uint dir, float chatter, float water, uint truck) {
    if (chatter <= 0.0f) return 0.0f;
    if (chatter < 0.7f && dir != (rr_hash2(arm + 11u, truck) & 1u)) return 0.0f;
    float dry = 1.0f - smoothstep(0.15f, 0.55f, water);
    float duty = 0.4f * chatter * dry; // share of each step the blade is off the glass
    if (duty <= 0.01f) return 0.0f;
    uint h = rr_hash3(arm + 7u, stroke, truck);
    float step = kChatterStep * (0.8f + 0.4f * rr_unorm(h));
    float f = frac(ang / step + rr_unorm(rr_hash(h)));
    float e = 0.3f * duty;
    float band = smoothstep(0.0f, e, f) * (1.0f - smoothstep(duty - e, duty, f));
    // Along the blade: a smooth profile over ~8 cm stretches, per stroke.
    float u = rad / 0.08f + 7.3f * rr_unorm(rr_hash(h + 1u));
    float t = frac(u);
    uint i0 = (uint)(u - t + 4096.0f);
    float a0 = rr_unorm(rr_hash3(i0, h, 3u)), a1 = rr_unorm(rr_hash3(i0 + 1u, h, 3u));
    float along = lerp(a0, a1, t * t * (3.0f - 2.0f * t));
    return band * smoothstep(0.15f, 0.55f, along);
}

// ---- pitted glass (src/simulation/blade_wear.h): a pit's receding contact angle is near 0, so it keeps a droplet after every
// pass. Pits stay where they are: one site per kPitCell square of the glass, each with a fixed rank - more wear adds pits
// and never moves one.
RR_CONST float kPitCell = 0.003f; // m

struct GlassPit {
    float2 pos;   // glass space (m)
    float radius; // contact radius of the droplet it keeps (m); 0: no pit at this site
};

RR_FN GlassPit PitAt(int cx, int cy, float share, uint truck) {
    GlassPit p;
    uint h = rr_hash3((uint)(cx + 65536), (uint)(cy + 65536), truck ^ 0x7F4A7C15u);
    uint h1 = rr_hash(h), h2 = rr_hash(h1), h3 = rr_hash(h2);
    float s = rr_unorm(h3);
    p.pos = float2(((float)cx + 0.2f + 0.6f * rr_unorm(h1)) * kPitCell, ((float)cy + 0.2f + 0.6f * rr_unorm(h2)) * kPitCell);
    p.radius = rr_unorm(h) < share ? (0.15f + 0.45f * s * s) * 1e-3f : 0.0f; // one return: fxc, inlined in unrolled loops
    return p;
}

RR_NAMESPACE_END

#endif
