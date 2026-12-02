// The reference water's worn blades (shaders/common/fxw_wear.hlsli; round 10, 2026-11-16): a worn blade removes less where its
// rubber fails and leaves water behind - never a drawn line. These tests hold the rules the study and its review set: a sound blade
// leaves nothing, the default blades leave nothing seen, a bead the blade carries is never dropped, the chatter is a pure function of the
// place and spaced by the blade's speed, the film clears and then beads, rivulets break into rows of beads.

#include <cmath>
#include <cstdint>

#include "common/fxw_wear.hlsli"
#include "simulation/blade_wear.h"
#include "test_framework.h"

using namespace rr;
using namespace rr::hlsl;

namespace {

// The pass a worn rubber makes at a point, as shaders/fxw_wipers.hlsl WornPass composes it from the rules (the shader's own inputs:
// the blade's condition as the CPU uploads it; a moving blade, `wetEdge` the water it meets ahead of its strip).
struct Pass {
    float pass, filmUm, rivulets;
};
Pass WornPassOf(const sim::BladeCondition& b, std::uint32_t arm, std::uint32_t truck, std::uint32_t stroke, std::uint32_t dir, float rad, float u,
                float wetEdge, float inner, float full, float texel, float glassWet = 0.0f) {
    const float filmExcess = static_cast<float>(b.smearUm); // (RainSystem: BladeCondition::smearUm, smearWetUm)
    const float miss = FxTipMiss(static_cast<float>(b.tipRestM), static_cast<float>(b.tipLiftM), u, full - inner);
    float pass = FxTipPass(rad, full, miss); // (the claws: more film, the pass whole)
    const float tear = static_cast<float>(b.tear);
    const float tornAt = FxTornCentre(arm, truck, stroke, inner, full, tear), tornWidth = FxTornWidth(tear);
    pass *= FxTornPass(rad, tornAt, tornWidth, tear);
    const std::uint32_t bad = FxBadStroke(arm, truck);
    const float duty = FxChatterDuty(static_cast<float>(b.chatter), wetEdge, dir, bad, static_cast<float>(b.setStrength));
    if (duty > 0.01f)
        pass *= 1.0f - FxChatterSkip(u, kFxSweepDefault, kFxPeakSpeedDefault, FxChatterFreq(arm, truck), duty, 0.3f, FxChatterAlong(rad, arm, truck, stroke));
    Pass p;
    p.pass = pass;
    p.filmUm = FxSmearLaid(filmExcess, static_cast<float>(b.smearWetUm), wetEdge, glassWet, static_cast<float>(b.smearBeads),
                           FxSmearDir(dir, bad, static_cast<float>(b.setStrength)), duty);
    p.rivulets = std::max(FxStreakDeposit(arm, rad, stroke, dir, static_cast<float>(b.defectWear), truck, texel, wetEdge),
                          FxTornRivulet(rad, tornAt, tornWidth, tear, wetEdge));
    return p;
}

float Rand(std::uint32_t& s) { return rr_next(s); }

// The traces' step as PSFxTraces makes it: the four quality records under a traces texel gathered, then the step.
float4 TracesOf(float4 before, float4 q0, float4 q1, float4 q2, float4 q3, float flow, float dt, float clearing, float now, float bandsMost,
               float beads = 1.0f) {
    return FxTracesStep(before, FxTracesGather(q0, q1, q2, q3), flow, dt, clearing, now, bandsMost, beads);
}
float4 TracesOf(float4 before, float4 q, float flow, float dt, float clearing, float now, float bandsMost, float beads = 1.0f) {
    return TracesOf(before, q, q, q, q, flow, dt, clearing, now, bandsMost, beads);
}
const float kBandsNew = 1.7f; // FxSmearMost of a blade with no damage and no claws

} // namespace

RR_TEST(FxwWear_ASoundBladeLeavesNothing) {
    // Residue 0 and wear 0: P = 1 everywhere, no film, no rivulet - at any speed, on any arm, any stroke, any water at the edge.
    std::uint32_t seed = 12345u;
    for (double speed : {0.0, 25.0, 33.0}) {
        const sim::BladeCondition b = sim::BladeFromWear(0.0, 0.0, speed);
        RR_CHECK_NEAR(b.setStrength + b.tear + b.clawGap + b.tipRestM + b.tipLiftM, 0.0, 1e-12);
        for (int n = 0; n < 4000; ++n) {
            const std::uint32_t arm = n % 4, truck = 1u + n % 97, stroke = n % 300, dir = n & 1;
            const float rad = 0.05f + 0.6f * Rand(seed), u = Rand(seed), wet = Rand(seed);
            const Pass p = WornPassOf(b, arm, truck, stroke, dir, rad, u, wet, 0.05f, 0.65f, 0.0023f);
            RR_CHECK(p.pass == 1.0f);
            RR_CHECK(p.filmUm == 0.0f);
            RR_CHECK(p.rivulets == 0.0f);
        }
    }
    // ... and the traces it lays stay empty: a sound pass (1, 0, 0, laid) over an empty map, laid or not, all four or some.
    float4 t = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float4 laid = float4(1.0f, 0.0f, 0.0f, 1.0f), under = float4(1.0f, 0.0f, 0.0f, 0.0f);
    for (int f = 0; f < 600; ++f)
        t = TracesOf(t, (f % 3) == 0 ? laid : under, (f % 2) ? laid : under, under, laid, 0.4f, 1.0f / 60.0f, 2.0f, f / 60.0f, kBandsNew);
    RR_CHECK(t.x == 0.0f);
    RR_CHECK(t.y == 0.0f);
    RR_CHECK(t.z == 0.0f);
}

RR_TEST(FxwWear_ADryGlassTakesNoFilm) {
    // The round's review, 1st finding: the worn edge's own film is the water it met spread thin - on dry glass none, whatever the wear,
    // the stroke, the chatter.
    std::uint32_t seed = 4242u;
    for (double residue : {0.5, 1.0})
        for (double cabin : {0.0, 0.5, 1.0})
            for (double speed : {0.0, 25.0}) {
                const sim::BladeCondition b = sim::BladeFromWear(residue, cabin, speed);
                for (int n = 0; n < 500; ++n) {
                    const std::uint32_t arm = n % 4, truck = 3u + n % 53, stroke = n % 200, dir = n & 1;
                    const Pass p = WornPassOf(b, arm, truck, stroke, dir, 0.05f + 0.6f * Rand(seed), Rand(seed), 0.0f, 0.05f, 0.65f, 0.0023f);
                    RR_CHECK(p.filmUm == 0.0f);
                }
            }
    RR_CHECK(FxSmearDeposit(4.0f, 6.0f, 0.0f, 3.0f, 0.45f) == 0.0f);
    // ... and all of it from a little water on (kFxSmearWetFrom), more as the water grows.
    RR_CHECK(FxSmearDeposit(4.0f, 0.0f, 0.05f, 1.0f, 0.0f) < FxSmearDeposit(4.0f, 0.0f, kFxSmearWetFrom, 1.0f, 0.0f));
    RR_CHECK_NEAR(FxSmearDeposit(4.0f, 0.0f, 0.5f, 1.0f, 0.0f), 4.0, 1e-6);
}

RR_TEST(FxwWear_TheClawsLeaveFilmNotDrops) {
    // The round's review, 3rd finding: the claws' low-pressure stretches no longer leave whole drops in six rings every pass - the pass
    // is whole there (outside the tip's wedge and a torn piece, with no hop), only the film is thicker.
    const sim::BladeCondition b = sim::BladeFromWear(1.0, 1.0, 0.0);
    RR_CHECK(b.clawGap > 0.4);
    const float inner = 0.05f, full = 0.65f;
    const float tornAt = FxTornCentre(1u, 21u, 5u, inner, full, static_cast<float>(b.tear)), tornWidth = FxTornWidth(static_cast<float>(b.tear));
    for (int k = 0; k <= 3000; ++k) {
        const float rad = inner + 0.005f + (full - 0.08f - inner) * k / 3000.0f;
        if (std::fabs(rad - tornAt) < tornWidth) continue;
        RR_CHECK(WornPassOf(b, 1u, 21u, 5u, 1u, rad, 0.5f, 1.0f, inner, full, 0.0023f).pass == 1.0f);
    }
    // (the film between the claws: thicker)
    const float seg = (full - inner) / kFxClaws;
    RR_CHECK(FxSmearProfile(inner + 0.5f * seg, 1u, 21u, 5u, 1.0f, FxClawBump(inner + 0.5f * seg, inner, full), 0.5f) >
             FxSmearProfile(inner + 0.5f * seg, 1u, 21u, 5u, 1.0f, 0.0f, 0.5f) + 0.9f);
}

RR_TEST(FxwWear_TheDefaultBladesLeaveNothingSeen) {
    // The default install on a repaired truck (Wipers.ResidueSource = Game since 2026-11-17: the residue is the cabin's, none): no film
    // seen and no droplet field (the review's must-fix 10), on either stroke, any edge water, any band of the profile.
    const sim::BladeCondition b = sim::BladeFromWear(sim::ResidueInUse(false, 0.5, 0.0), 0.0, 25.0);
    std::uint32_t seed = 777u;
    float mostSeen = 0.0f, mostArmed = 0.0f;
    for (int n = 0; n < 20000; ++n) {
        const std::uint32_t arm = n % 4, truck = 1u + n % 131, stroke = n % 500, dir = (n >> 2) & 1;
        const float rad = 0.05f + 0.6f * Rand(seed), wet = Rand(seed);
        const Pass p = WornPassOf(b, arm, truck, stroke, dir, rad, Rand(seed), wet, 0.05f, 0.65f, 0.0023f);
        RR_CHECK(p.pass == 1.0f); // (no tip, no hops, no tear at no damage)
        const float profile = FxSmearProfile(rad, arm, truck, stroke, static_cast<float>(b.damage), FxClawBump(rad, 0.05f, 0.65f), static_cast<float>(b.clawGap));
        mostSeen = std::max(mostSeen, FxSmearSeen(p.filmUm * profile));
        mostArmed = std::max(mostArmed, -FxSmearArmed(p.filmUm));
    }
    RR_CHECK(mostSeen == 0.0f);
    RR_CHECK(mostArmed < 0.05f);
}

RR_TEST(FxwWear_TheResidueShowsByItsNumber) {
    // The user, 2026-11-17: the blade residue "tá muito fraca mesmo no 1.00 ... quero que realmente fique umas marcas de borrado". With
    // the cabin repaired, on wet glass: the share of the smear seen right after a pass follows the number, all of it at 1; every step
    // shows more and lasts longer before it clears (parked in drizzle: clearing rate 1). Measured 2026-11-17 with the residue's own bands
    // (FxSmearShade: the strongest at full, the faintest at 0.35): seen 0.07 / 0.17 / 0.35 / 0.59 / 0.67 at 0.1 / 0.25 / 0.5 / 0.75 / 1,
    // shown for 0.55 / 0.95 / 1.55 / 2.25 / 3.9 s. With one even band it was 0.095 / 0.24 / 0.50 / 0.86 / 1.00 - "uma película fina e
    // uniforme", the user wanted the bands back. Before: 0.005 / 0.13 / 0.44 / 0.59 / 0.67 (first scale), 0.036 / 0.30 / 0.71 / 0.88 /
    // 0.89 (second, in the rubber's bands - its thin stretches never showed).
    std::uint32_t seed = 9001u;
    float lastSeen = -1.0f, lastLife = -1.0f;
    for (double residue : {0.1, 0.25, 0.5, 0.75, 1.0}) {
        const sim::BladeCondition b = sim::BladeFromWear(residue, 0.0, 0.0);
        const float wearShare = static_cast<float>(b.smearBeads);
        double seenSum = 0.0, filmSum = 0.0;
        const int n = 6000;
        for (int k = 0; k < n; ++k) {
            const std::uint32_t arm = k % 2, truck = 5u + k % 61, stroke = k % 400, dir = (k >> 1) & 1;
            const float rad = 0.05f + 0.6f * Rand(seed), wet = 0.6f + 0.4f * Rand(seed);
            const Pass p = WornPassOf(b, arm, truck, stroke, dir, rad, Rand(seed), wet, 0.05f, 0.65f, 0.0023f);
            const float profile = FxSmearProfileMix(rad, arm, truck, stroke, static_cast<float>(b.damage), FxClawBump(rad, 0.05f, 0.65f),
                                                    static_cast<float>(b.clawGap), wearShare);
            seenSum += FxSmearSeen(std::min(p.filmUm, kFxFilmMostUm) * profile) * FxSmearShadeMix(rad, arm, truck, stroke, wearShare);
            filmSum += std::min(p.filmUm, kFxFilmMostUm);
        }
        const float seen = static_cast<float>(seenSum / n);
        // (how long the mean film keeps its thickest band seen)
        float film = static_cast<float>(filmSum / n), life = 0.0f;
        const float most = FxSmearMostMix(static_cast<float>(b.damage), static_cast<float>(b.clawGap), wearShare);
        while (film * most > kFxSmearSeenUm && life < 30.0f) {
            film = FxFilmCleared(film, 0.05f, 1.0f);
            life += 0.05f;
        }
        RR_CHECK(seen > lastSeen + 0.005f);
        RR_CHECK(life > lastLife + 0.2f);
        if (residue == 0.1) RR_CHECK(seen > 0.0f && seen < 0.2f);
        if (residue == 1.0) {
            RR_CHECK(seen > 0.6f);
            RR_CHECK(life > 3.5f);
        }
        lastSeen = seen;
        lastLife = life;
    }
}

RR_TEST(FxwWear_TheResidueLeavesOnlyTheSmear) {
    // The user, 2026-11-17: the residue must leave "só aquele rastro branco" - the failures are the wear's. Residue 1, no wear: every pass
    // removes all the water it meets (no tip, no hop, no tear), lays no rivulet, and its film - however thick - clears without a droplet.
    const sim::BladeCondition b = sim::BladeFromWear(1.0, 0.0, 25.0);
    std::uint32_t seed = 31337u;
    float mostFilm = 0.0f;
    for (int n = 0; n < 20000; ++n) {
        const std::uint32_t arm = n % 4, truck = 1u + n % 89, stroke = n % 300, dir = (n >> 2) & 1;
        const float rad = 0.05f + 0.6f * Rand(seed), wet = Rand(seed);
        const Pass p = WornPassOf(b, arm, truck, stroke, dir, rad, Rand(seed), wet, 0.05f, 0.65f, 0.0023f);
        RR_CHECK(p.pass == 1.0f);
        RR_CHECK(p.rivulets == 0.0f);
        mostFilm = std::max(mostFilm, p.filmUm);
    }
    RR_CHECK(mostFilm > kFxFilmMostUm); // (it does lay its smear: the record keeps 16 um)
    // The traces: a pass laying the most film, then 10 s of clearing - the film thins to nothing and no droplet is ever armed or loosed.
    const float bands = FxSmearMostMix(static_cast<float>(b.damage), static_cast<float>(b.clawGap), static_cast<float>(b.smearBeads));
    const float beads = static_cast<float>(b.smearBeads);
    float4 t = float4(0.0f, 0.0f, 0.0f, 0.0f);
    t = TracesOf(t, float4(1.0f, 1.0f, 0.0f, 1.0f), 0.0f, 1.0f / 60.0f, 1.0f, 0.0f, bands, beads);
    RR_CHECK(t.x > 15.0f);
    for (int f = 1; f < 600; ++f) {
        t = TracesOf(t, float4(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f / 60.0f, 1.0f, f / 60.0f, bands, beads);
        RR_CHECK(t.y == 0.0f);
        RR_CHECK(t.z == 0.0f);
    }
    RR_CHECK(t.x < 0.5f);
    // ... while a worn blade's film (wear alone) still beads as before.
    float4 w = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), float4(1.0f, 0.5f, 0.0f, 1.0f), 0.0f, 1.0f / 60.0f, 1.0f, 0.0f, kBandsNew,
                        static_cast<float>(sim::BladeFromWear(0.0, 0.6, 0.0).smearBeads));
    RR_CHECK(w.y < 0.0f);
}

RR_TEST(FxwWear_TheResiduesBandsVaryWithoutGaps) {
    // The user, 2026-11-17: the residue's white band lost pieces ("uns pedaços faltando"), then, made even, its bands: "quero aquelas faixas
    // com diferentes intensidades de forma natural também, só pedi pra tirar aqueles cortes". Its film lies in smooth bands (+-20 %) that show
    // at kFxSmearShadeLeast .. 1 of its strength: at 0.5 and at 1 every stretch shows, the strongest and the faintest differ by more than
    // half, and from one millimetre to the next nothing jumps (no cut). The rubber's bands (stretches near nothing, others three times the
    // mean) are the wear's: they come back with it.
    for (double residue : {0.5, 1.0}) {
        const sim::BladeCondition b = sim::BladeFromWear(residue, 0.0, 0.0);
        const float mean = static_cast<float>((b.smearUm + 0.8 * b.smearWetUm) * (1.0 + b.setStrength));
        const float share = static_cast<float>(b.smearBeads);
        float lo = 10.0f, hi = 0.0f, spread = 0.0f, jump = 0.0f;
        for (std::uint32_t truck = 1u; truck < 40u; ++truck)
            for (std::uint32_t arm = 0u; arm < 4u; ++arm) {
                float least = 10.0f, most = 0.0f, last = -1.0f;
                for (int k = 0; k <= 600; ++k) {
                    const float rad = 0.05f + 0.6f * k / 600.0f;
                    const std::uint32_t stroke = 7u + truck;
                    const float profile = FxSmearProfileMix(rad, arm, truck, stroke, static_cast<float>(b.damage), FxClawBump(rad, 0.05f, 0.65f),
                                                            static_cast<float>(b.clawGap), share);
                    const float shown = FxSmearSeen(std::min(mean, kFxFilmMostUm) * profile) * FxSmearShadeMix(rad, arm, truck, stroke, share);
                    lo = std::min(lo, profile);
                    hi = std::max(hi, profile);
                    least = std::min(least, shown);
                    most = std::max(most, shown);
                    if (last >= 0.0f) jump = std::max(jump, std::fabs(shown - last));
                    last = shown;
                    RR_CHECK(shown > 0.08f);
                }
                spread = std::max(spread, most - least);
            }
        RR_CHECK(lo >= 0.8f - 1e-4f);
        RR_CHECK(hi <= kFxSmearEvenMost + 1e-4f);
        RR_CHECK(spread > 0.5f);
        RR_CHECK(jump < 0.2f);
    }
    // With the wear the rubber's bands are back: thin stretches and thick ones.
    const sim::BladeCondition w = sim::BladeFromWear(0.0, 1.0, 0.0);
    float lo = 10.0f, hi = 0.0f;
    for (int k = 0; k <= 2000; ++k) {
        const float rad = 0.05f + 0.6f * k / 2000.0f;
        const float profile = FxSmearProfileMix(rad, 1u, 9u, 11u, static_cast<float>(w.damage), 0.0f, 0.0f, static_cast<float>(w.smearBeads));
        lo = std::min(lo, profile);
        hi = std::max(hi, profile);
    }
    RR_CHECK(lo < 0.5f);
    RR_CHECK(hi > 2.0f);
}

RR_TEST(FxwWear_TheResiduesFilmCoversTheWetGlass) {
    // The user, 2026-11-17: "aquela faixa branca que fica para trás fica com uns pedaços faltando". In rain the residue's film is laid over
    // the whole swept glass, whatever water the edge met there (drops here, none a centimetre on); on dry glass - no rain reaching it, no
    // water at the edge - none. The wear's film still follows the edge's water.
    const sim::BladeCondition b = sim::BladeFromWear(1.0, 0.0, 0.0);
    float lo = 1e9f, hi = 0.0f;
    for (float wet : {0.0f, 0.02f, 0.1f, 0.4f, 1.0f}) {
        const Pass p = WornPassOf(b, 0u, 3u, 10u, 1u, 0.3f, 0.5f, wet, 0.05f, 0.65f, 0.0023f, 1.0f);
        lo = std::min(lo, p.filmUm);
        hi = std::max(hi, p.filmUm);
    }
    RR_CHECK(lo > 15.0f);
    RR_CHECK_NEAR(hi, lo, 1e-4);
    RR_CHECK(WornPassOf(b, 0u, 3u, 10u, 1u, 0.3f, 0.5f, 0.0f, 0.05f, 0.65f, 0.0023f, 0.0f).filmUm == 0.0f);
    const sim::BladeCondition w = sim::BladeFromWear(0.0, 0.8, 0.0);
    RR_CHECK(WornPassOf(w, 0u, 3u, 10u, 1u, 0.3f, 0.5f, 0.0f, 0.05f, 0.65f, 0.0023f, 1.0f).filmUm == 0.0f);
    RR_CHECK(WornPassOf(w, 0u, 3u, 10u, 1u, 0.3f, 0.5f, 1.0f, 0.05f, 0.65f, 0.0023f, 1.0f).filmUm > 1.0f);
}

RR_TEST(FxwWear_ABeadTheBladeCarriesIsNeverLeft) {
    // A bead riding ahead of the rubber (state > 0) and a drop recovering (state < 0) are never decided by the pass: the round-4 pushing
    // the user called excellent stays as it is.
    for (int n = 0; n < 1000; ++n) {
        const float seed = (n + 0.5f) / 1000.0f;
        RR_CHECK(!FxUntouched(1.0f, 0.0f, seed));
        RR_CHECK(!FxUntouched(-0.5f, 0.0f, seed));
        RR_CHECK(!FxUntouched(0.0f, 1.0f, seed)); // (a sound wipe touches every drop)
        RR_CHECK(FxUntouched(0.0f, 0.0f, seed));  // (where the rubber lifts off, none)
    }
    // Where the pass removes half, about half of the drops are untouched - by their own seed, the same on every frame.
    int left = 0;
    for (int n = 0; n < 10000; ++n) left += FxUntouched(0.0f, 0.5f, (n + 0.5f) / 10000.0f) ? 1 : 0;
    RR_CHECK_RANGE(left, 4500, 5500);
    RR_CHECK(FxUntouched(0.0f, 0.5f, 0.123f) == FxUntouched(0.0f, 0.5f, 0.123f));
}

RR_TEST(FxwWear_ChatterIsThePlacesOwnAndSpacedByTheBladesSpeed) {
    const float amplitude = 1.75f, peak = 4.0f, freq = 30.0f, duty = 0.25f;
    // A pure function of the place: the same value on every call (every frame of a pass, every texel under the rubber).
    RR_CHECK(FxChatterSkip(0.4f, amplitude, peak, freq, duty, 0.2f, 1.0f) == FxChatterSkip(0.4f, amplitude, peak, freq, duty, 0.2f, 1.0f));
    // The bands' spacing in angle is the blade's local speed over the frequency: peak * sin(pi u) / f.
    auto bandStarts = [&](float from, float to) {
        int n = 0;
        float last = FxChatterSkip(from, amplitude, peak, freq, duty, 0.0f, 1.0f);
        for (int k = 1; k <= 20000; ++k) {
            const float u = from + (to - from) * k / 20000.0f;
            const float v = FxChatterSkip(u, amplitude, peak, freq, duty, 0.0f, 1.0f);
            if (last <= 0.0f && v > 0.0f) ++n;
            last = v;
        }
        return n;
    };
    // Around the middle (u 0.4 .. 0.6, speed within 5 % of the peak): 0.2 * 1.75 rad / (4 rad/s / 30 Hz) = some 2.6 bands.
    const int middle = bandStarts(0.4f, 0.6f);
    RR_CHECK_RANGE(middle, 2, 4);
    // Crowded where the blade slows (u 0.1 .. 0.3: speed 0.31 .. 0.81 of the peak): more bands over the same share of the sweep (some 4.9).
    RR_CHECK(bandStarts(0.1f, 0.3f) > middle);
    // None at the very ends, where the blade stops to turn back.
    for (int k = 0; k <= 100; ++k) {
        const float u = 0.04f * k / 100.0f;
        RR_CHECK(FxChatterSkip(u, amplitude, peak, freq, duty, 0.5f, 1.0f) == 0.0f);
        RR_CHECK(FxChatterSkip(1.0f - u, amplitude, peak, freq, duty, 0.5f, 1.0f) == 0.0f);
    }
    // No hop without a duty, nor where the profile along the blade is weak.
    RR_CHECK(FxChatterSkip(0.5f, amplitude, peak, freq, 0.0f, 0.0f, 1.0f) == 0.0f);
    RR_CHECK(FxChatterSkip(0.5f, amplitude, peak, freq, duty, 0.0f, 0.1f) == 0.0f);
}

RR_TEST(FxwWear_ChatterOnlyOnNearDryGlassAndTheSetStroke) {
    const std::uint32_t bad = 1u;
    RR_CHECK(FxChatterDuty(0.5f, 0.0f, bad, bad, 0.5f) > 0.1f);
    RR_CHECK(FxChatterDuty(0.5f, 0.0f, 1u - bad, bad, 0.5f) == 0.0f); // (the good stroke wipes clean below 0.7)
    RR_CHECK_NEAR(FxChatterDuty(0.8f, 0.0f, 1u - bad, bad, 1.0f), 0.5f * FxChatterDuty(0.8f, 0.0f, bad, bad, 1.0f), 1e-6);
    RR_CHECK(FxChatterDuty(1.0f, 0.6f, bad, bad, 1.0f) == 0.0f); // (the water lubricates it: none in rain)
    RR_CHECK(FxChatterDuty(0.0f, 0.0f, bad, bad, 1.0f) == 0.0f);
    RR_CHECK(FxChatterDuty(1.0f, 0.0f, bad, bad, 1.0f) <= 0.45f + 1e-6f);
}

RR_TEST(FxwWear_TheTipLiftsOffSoftlyAndMoreAtSpeed) {
    // At rest the tired spring's part; the air's lift adds over the upper sweep (counted once); never more than a third of the blade.
    RR_CHECK_NEAR(FxTipMiss(0.015f, 0.035f, 0.6f, 0.6f), 0.05, 1e-6);
    RR_CHECK_NEAR(FxTipMiss(0.015f, 0.035f, 0.0f, 0.6f), 0.015, 1e-4);
    RR_CHECK_NEAR(FxTipMiss(0.1f, 0.2f, 0.6f, 0.6f), 0.2, 1e-6);
    // The pass: the whole wedge unwiped, a soft edge inside it, a sound wipe further in.
    const float full = 0.65f, miss = 0.015f;
    RR_CHECK_NEAR(FxTipPass(full - 0.001f, full, miss), 0.0, 1e-6);
    RR_CHECK_NEAR(FxTipPass(full - miss, full, miss), 0.0, 1e-6);
    RR_CHECK_NEAR(FxTipPass(full - 2.0f * miss - 0.001f, full, miss), 1.0, 1e-6);
    const float mid = FxTipPass(full - 1.5f * miss, full, miss);
    RR_CHECK(mid > 0.1f && mid < 0.9f);
    RR_CHECK(FxTipPass(full - 0.001f, full, 0.0f) == 1.0f);
    // From the condition: the tip's two parts sum to the old miss; nothing below damage 0.45.
    for (double c : {0.0, 0.2, 0.3, 0.6, 1.0})
        for (double v : {0.0, 25.0, 33.0}) {
            const sim::BladeCondition b = sim::BladeFromWear(0.5, c, v);
            RR_CHECK_NEAR(b.tipRestM + b.tipLiftM, b.tipMissM, 1e-12);
            if (b.damage < 0.45) RR_CHECK(b.tipMissM == 0.0);
        }
    RR_CHECK(sim::BladeFromWear(0.5, 1.0, 0.0).tipLiftM == 0.0);
    RR_CHECK(sim::BladeFromWear(0.5, 1.0, 33.0).tipLiftM > sim::BladeFromWear(0.5, 1.0, 25.0).tipLiftM);
}

RR_TEST(FxwWear_ATornPieceAndTheClawsComeWithHighWear) {
    for (double c = 0.0; c <= 1.0001; c += 0.05) {
        const sim::BladeCondition b = sim::BladeFromWear(0.5, c, 25.0);
        if (b.damage < 0.7) RR_CHECK(b.tear == 0.0);
        if (b.damage < 0.4) RR_CHECK(b.clawGap == 0.0);
        RR_CHECK(b.clawGap <= 0.5 + 1e-12);
        RR_CHECK(b.setStrength >= 0.0 && b.setStrength <= 1.0);
    }
    RR_CHECK_NEAR(sim::BladeFromWear(0.5, 1.0, 25.0).tear, 1.0, 1e-12);
    RR_CHECK_NEAR(FxTornWidth(0.0f), 0.005, 1e-7);
    RR_CHECK_NEAR(FxTornWidth(1.0f), 0.025, 1e-7);
    // The torn piece wipes nothing; outside it the blade wipes; with no tear there is none.
    const float centre = FxTornCentre(2u, 99u, 7u, 0.05f, 0.65f, 1.0f), width = FxTornWidth(1.0f);
    RR_CHECK(centre > 0.05f + 0.15f * 0.6f && centre < 0.65f - 0.15f * 0.6f);
    RR_CHECK_NEAR(FxTornPass(centre, centre, width, 1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxTornPass(centre + width, centre, width, 1.0f), 1.0, 1e-6);
    RR_CHECK(FxTornPass(centre, centre, width, 0.0f) == 1.0f);
    // Its edges carry rivulets, more with water at the edge.
    RR_CHECK(FxTornRivulet(centre + 0.5f * width, centre, width, 1.0f, 1.0f) > 0.6f);
    RR_CHECK(FxTornRivulet(centre + 0.5f * width, centre, width, 1.0f, 0.0f) == 0.0f);
    // The claws: a low-pressure stretch in each of six segments, nothing far from them.
    int bumps = 0;
    float last = 0.0f;
    for (int k = 0; k <= 6000; ++k) {
        const float b = FxClawBump(0.05f + 0.6f * k / 6000.0f, 0.05f, 0.65f);
        if (last < 0.5f && b >= 0.5f) ++bumps;
        last = b;
    }
    RR_CHECK_EQ(bumps, 6);
}

RR_TEST(FxwWear_TheFilmClearsThenBeadsIntoDroplets) {
    // A worn pass lays 6 um: armed for a full droplet field; it clears (1 um/s while thin, a time constant of 3 s); each band beads on
    // its own as it thins through 2 um, and the whole is droplets once its thickest band (1.7 x the mean with no damage) has thinned
    // under 1.5 um - after 3 ln((6 + 3) / (1.5 / 1.7 + 3)) = 2.52 s -, then the droplets go.
    const float dt = 1.0f / 60.0f, clearing = 1.0f;
    float4 t = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), float4(1.0f, 6.0f / kFxFilmMostUm, 0.0f, 1.0f), 0.0f, dt, clearing, 10.0f, kBandsNew);
    RR_CHECK_NEAR(t.x, 6.0, 0.05);
    RR_CHECK_NEAR(t.y, -1.0, 1e-6);
    float now = 10.0f, brokeAt = -1.0f, meanUnder2At = -1.0f;
    float4 last = t;
    for (int f = 1; f <= 600; ++f) {
        now += dt;
        t = TracesOf(t, float4(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, dt, clearing, now, kBandsNew);
        if (meanUnder2At < 0.0f && t.x < 2.0f) {
            // The round's review, 4th finding: when the MEAN film crosses 2 um its thick bands still show (they went in one frame),
            // its thin ones have beaded.
            meanUnder2At = f * dt;
            RR_CHECK(t.y < 0.0f);
            RR_CHECK(FxSmearSeen(t.x * kBandsNew) > 0.1f);
            RR_CHECK(FxDewetShare(t.x * 0.4f) == 1.0f);
        }
        if (brokeAt < 0.0f && t.y > 0.0f) {
            brokeAt = f * dt;
            // No seam: the thickest band had beaded all but fully the frame before, the droplets carry on as they were.
            RR_CHECK(FxDewetShare(last.x * kBandsNew) > 0.99f);
            RR_CHECK_NEAR(t.y, -last.y, 1e-6);
            RR_CHECK(FxSmearSeen(last.x * kBandsNew) == 0.0f);
        }
        if (f * dt < 2.4f) RR_CHECK(t.y < 0.0f && t.x > 0.85f);
        last = t;
    }
    RR_CHECK_RANGE(meanUnder2At, 1.68, 1.85);
    RR_CHECK_RANGE(brokeAt, 2.45, 2.6);
    RR_CHECK(t.x == 0.0f);       // (the film is droplets now)
    RR_CHECK_RANGE(t.y, 0.0, 0.05); // (7.5 s later: gone in the air)
    // A band beads softly as it thins (no pop), from where it stops showing.
    RR_CHECK(FxDewetShare(kFxSmearSeenUm) == 0.0f);
    RR_CHECK(FxDewetShare(kFxDewetUm - kFxDewetSpan) == 1.0f);
    for (int k = 0; k < 100; ++k) RR_CHECK(FxDewetShare(1.4f + 0.012f * (k + 1)) <= FxDewetShare(1.4f + 0.012f * k));
    // A thicker film lasts longer, as the logarithm of what was laid (the lab's grades: under a second .. some four).
    auto visibleFor = [&](float laid) {
        float s = laid, time = 0.0f;
        while (s > kFxSmearSeenUm && time < 30.0f) {
            s = FxFilmCleared(s, dt, 1.0f);
            time += dt;
        }
        return time;
    };
    RR_CHECK_RANGE(visibleFor(3.7f), 0.5, 0.7);
    RR_CHECK_RANGE(visibleFor(7.4f), 1.8, 2.0);
    RR_CHECK_RANGE(visibleFor(16.0f), 3.5, 3.9);
    // A thinner film breaks up sooner into fewer droplets; a thin one leaves none.
    float4 thin = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), float4(1.0f, 1.9f / kFxFilmMostUm, 0.0f, 1.0f), 0.0f, dt, clearing, 0.0f, kBandsNew);
    RR_CHECK(thin.y < 0.0f && thin.y > -0.15f);
    for (int f = 1; f <= 48; ++f) thin = TracesOf(thin, float4(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, dt, clearing, f * dt, kBandsNew);
    RR_CHECK(thin.y > 0.0f && thin.y < 0.15f);
    const float4 none = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), float4(1.0f, 1.2f / kFxFilmMostUm, 0.0f, 1.0f), 0.0f, dt, clearing, 0.0f, kBandsNew);
    RR_CHECK(none.y == 0.0f);
    // Faster in the air over the glass, slower in the rain; within its bounds.
    RR_CHECK(FxClearingRate(20.0f, 0.0f) > FxClearingRate(0.0f, 0.0f));
    RR_CHECK(FxClearingRate(5.0f, 1.0f) < FxClearingRate(5.0f, 0.0f));
    RR_CHECK_RANGE(FxClearingRate(100.0f, 0.0f), 0.4, 4.0);
    RR_CHECK_RANGE(FxClearingRate(0.0f, 1.0f), 0.4, 4.0);
}

RR_TEST(FxwWear_OnePassOneDecision) {
    // The round's review, 6th finding: only the frame the rubber's line passes lays and takes the traces; under its strip before and after
    // that frame nothing changes (what it laid is kept - the first review's must-fix 3 -, and is not laid again from another reading).
    const float dt = 1.0f / 60.0f;
    const float4 laid = float4(1.0f, 8.0f / kFxFilmMostUm, 0.6f, 1.0f), under = float4(1.0f, 0.0f, 0.0f, 0.0f), lifted = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 t = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), laid, 0.0f, dt, 2.0f, 5.0f, kBandsNew);
    RR_CHECK_NEAR(t.x, 8.0, 1e-5);
    RR_CHECK_NEAR(t.y, -1.0, 1e-6);
    RR_CHECK_NEAR(t.z, 0.6, 1e-6);
    for (const float4& q : {under, lifted}) {
        const float4 next = TracesOf(t, q, 0.0f, dt, 2.0f, 5.0f + dt, kBandsNew);
        RR_CHECK_NEAR(next.x, FxFilmCleared(t.x, dt, 2.0f), 1e-5);
        RR_CHECK_NEAR(next.y, t.y, 1e-6);
        RR_CHECK_NEAR(next.z, t.z - dt / (2.0f + 4.0f * t.z), 1e-5);
        RR_CHECK_NEAR(next.w, t.w, 1e-6);
    }
    // The next pass takes the old traces as much as it removes: all of them where it wipes, none where it lifts off.
    const float4 wiped = TracesOf(t, float4(1.0f, 0.0f, 0.0f, 1.0f), 0.0f, dt, 2.0f, 6.0f, kBandsNew);
    RR_CHECK(wiped.x == 0.0f && wiped.z == 0.0f && wiped.y == 0.0f);
    const float4 kept = TracesOf(t, float4(0.0f, 0.0f, 0.0f, 1.0f), 0.0f, dt, 2.0f, 6.0f, kBandsNew);
    RR_CHECK_NEAR(kept.x, FxFilmCleared(t.x, dt, 2.0f), 1e-5);
    RR_CHECK(kept.z > 0.59f && kept.y < -0.99f);
}

RR_TEST(FxwWear_AFramesLineSplittingABlockStillLays) {
    // The round's review, 2nd finding: a frame's line splits a traces texel's 2 x 2 two and two (q.w = 0.5 over the block): the mean of a
    // half laid nothing on either frame - radial lines with no droplets nor beads. Laid when any of the four was, as the laid ones laid.
    const float dt = 1.0f / 60.0f;
    const float4 laid = float4(1.0f, 8.0f / kFxFilmMostUm, 0.6f, 1.0f), ahead = float4(1.0f, 0.0f, 0.0f, 0.0f), behind = float4(1.0f, 0.0f, 0.0f, 0.0f);
    const float4 g = FxTracesGather(laid, laid, ahead, ahead);
    RR_CHECK(g.w == 1.0f);
    RR_CHECK_NEAR(g.y, 8.0f / kFxFilmMostUm, 1e-6);
    RR_CHECK_NEAR(g.z, 0.6, 1e-6);
    RR_CHECK(FxTracesGather(ahead, ahead, ahead, ahead).w == 0.0f);
    // Two consecutive frames, the line passing two texels on each: the film, its armed droplets and the rivulets as a whole block's.
    float4 t = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), laid, laid, ahead, ahead, 0.0f, dt, 2.0f, 5.0f, kBandsNew);
    t = TracesOf(t, behind, behind, laid, laid, 0.0f, dt, 2.0f, 5.0f + dt, kBandsNew);
    RR_CHECK_NEAR(t.x, 8.0, 1e-5);
    RR_CHECK_NEAR(t.y, -1.0, 1e-6);
    RR_CHECK_NEAR(t.z, 0.6, 1e-6);
    RR_CHECK_NEAR(t.w, 5.0 + dt, 1e-5);
    // (where the rubber lifts off on some of the laid texels, the share removed is theirs)
    RR_CHECK_NEAR(FxTracesGather(laid, float4(0.0f, 0.0f, 0.0f, 1.0f), ahead, ahead).x, 0.5, 1e-6);
}

RR_TEST(FxwWear_RivuletsDrainAndARunningDropTakesThem) {
    const float dt = 1.0f / 60.0f;
    float4 t = TracesOf(float4(0.0f, 0.0f, 0.0f, 0.0f), float4(1.0f, 0.0f, 0.8f, 1.0f), 0.0f, dt, 2.0f, 20.0f, kBandsNew);
    RR_CHECK_NEAR(t.z, 0.8, 1e-6);
    RR_CHECK_NEAR(t.w, 20.0, 1e-6);
    // Standing drops beside it keep it; it drains over seconds, a wide one more slowly.
    float4 standing = t;
    for (int f = 1; f <= 60; ++f) standing = TracesOf(standing, float4(1.0f, 0.0f, 0.0f, 0.0f), 0.05f, dt, 2.0f, 20.0f + f * dt, kBandsNew);
    RR_CHECK_RANGE(standing.z, 0.5, 0.7); // (d L / dt = -1 / (2 + 4 L): 0.8 -> 0.59 in a second)
    RR_CHECK_NEAR(standing.w, 20.0, 1e-6); // (when it was laid stays: the beads' own)
    // A drop running over it takes it - not in the first tenths of a second, while the blade's pushed beads still pass.
    const float4 early = TracesOf(t, float4(1.0f, 0.0f, 0.0f, 0.0f), 1.0f, dt, 2.0f, 20.0f + 0.05f, kBandsNew);
    RR_CHECK(early.z > 0.75f);
    const float4 taken = TracesOf(standing, float4(1.0f, 0.0f, 0.0f, 0.0f), 1.0f, dt, 2.0f, 21.0f + dt, kBandsNew);
    RR_CHECK(taken.z == 0.0f);
    // The next pass lays its own afresh.
    const float4 again = TracesOf(standing, float4(1.0f, 0.0f, 0.3f, 1.0f), 0.0f, dt, 2.0f, 23.0f, kBandsNew);
    RR_CHECK_NEAR(again.z, 0.3, 1e-6);
    RR_CHECK_NEAR(again.w, 23.0, 1e-6);
    // Ages across the period's wrap.
    RR_CHECK_NEAR(FxAge(1.0f, 63.0f), 2.0, 1e-5);
    RR_CHECK_NEAR(FxAge(10.0f, 9.5f), 0.5, 1e-5);
}

RR_TEST(FxwWear_ARivuletIsALineForTenthsOfASecondThenARowOfBeads) {
    const float width = 0.001f, footprint = 0.0005f;
    // Fresh: a line as wide as the rivulet, nothing beside it.
    const FxBead fresh = FxBeadRow(0.0f, 0.1f, width, 0.8f, 0.05f, 7u, footprint);
    RR_CHECK(fresh.strip > 0.3f && fresh.share == fresh.strip);
    RR_CHECK(FxBeadRow(0.004f, 0.1f, width, 0.8f, 0.05f, 7u, footprint).strip == 0.0f);
    // (a thin cylinder: its surface tilts across it, toward its edges, not along it)
    const FxBead edge = FxBeadRow(0.0004f, 0.1f, width, 0.8f, 0.05f, 7u, footprint);
    RR_CHECK(edge.tilt.x > 0.5f && edge.tilt.y == 0.0f);
    // After its break-up: beads along the line with dry glass between them (not a line), within a width or two of it.
    int beads = 0, covered = 0;
    bool inBead = false;
    for (int k = 0; k < 4000; ++k) {
        const float along = 0.2f * k / 4000.0f;
        const FxBead b = FxBeadRow(0.0f, along, width, 0.8f, 1.0f, 7u, footprint);
        RR_CHECK(b.strip == 0.0f);
        const bool on = b.share > 0.5f;
        if (on && !inBead) ++beads;
        covered += on ? 1 : 0;
        inBead = on;
        RR_CHECK(FxBeadRow(0.004f, along, width, 0.8f, 1.0f, 7u, footprint).share == 0.0f);
    }
    // (0.2 m of rivulet 1 mm wide: cells of 4.5 mm, 1.5 x 0.8 of them full -> some 44 beads, each covering under half its cell)
    RR_CHECK_RANGE(beads, 20, 60);
    RR_CHECK(covered < 2000);
    // Another pass, another row: the beads lie elsewhere.
    int same = 0, onA = 0;
    for (int k = 0; k < 4000; ++k) {
        const float along = 0.2f * k / 4000.0f;
        const bool a = FxBeadRow(0.0f, along, width, 0.4f, 1.0f, 7u, footprint).share > 0.5f;
        const bool b = FxBeadRow(0.0f, along, width, 0.4f, 1.0f, 8u, footprint).share > 0.5f;
        onA += a ? 1 : 0;
        same += (a && b) ? 1 : 0;
    }
    RR_CHECK(same < onA / 2);
    // Drying, they shrink to nothing; no water, no beads.
    float early = 0.0f, late = 0.0f;
    for (int k = 0; k < 4000; ++k) {
        const float along = 0.2f * k / 4000.0f;
        early += FxBeadRow(0.0f, along, width, 0.5f, 0.6f, 7u, footprint).share;
        late += FxBeadRow(0.0f, along, width, 0.5f, 3.9f, 7u, footprint).share;
        RR_CHECK(FxBeadRow(0.0f, along, width, 0.0f, 1.0f, 7u, footprint).share == 0.0f);
    }
    RR_CHECK(late < 0.5f * early);
}

RR_TEST(FxwWear_MoreWearMoreRivuletsAndNoGritOnANewBlade) {
    // Rivulets at the rubber's defects: more of them with more wear; none at all on a blade with no wear (grit included: C3).
    const float texel = 0.0023f;
    auto rivuletSites = [&](float wear, std::uint32_t truck) {
        int n = 0;
        bool on = false;
        for (int k = 0; k < 6000; ++k) {
            const float rad = 0.05f + 0.6f * k / 6000.0f;
            const bool now = FxStreakDeposit(1u, rad, 9u, 1u, wear, truck, texel, 1.0f) > 0.05f;
            if (now && !on) ++n;
            on = now;
        }
        return n;
    };
    int low = 0, high = 0;
    for (std::uint32_t truck = 1; truck <= 40; ++truck) {
        RR_CHECK_EQ(rivuletSites(0.0f, truck), 0);
        low += rivuletSites(0.25f, truck);
        high += rivuletSites(1.0f, truck);
    }
    RR_CHECK(high > 2 * low);
    // Wider rivulets the more the lip is worn, within 0.25 .. 3 mm.
    RR_CHECK(FxRivuletWidth(0.0005f, 1.0f) > FxRivuletWidth(0.0005f, 0.0f));
    RR_CHECK_RANGE(FxRivuletWidth(0.0001f, 0.0f), 0.00024, 0.0031);
    RR_CHECK_RANGE(FxRivuletWidth(0.0008f, 1.0f), 0.00024, 0.0031);
}

RR_TEST(FxwWear_TheFilmsBandsAndItsStrokes) {
    // The profile along the rubber averages near 1, with more contrast the more worn, and the set stroke lays more.
    for (float damage : {0.0f, 0.5f, 1.0f}) {
        double sum = 0.0, lo = 1e9, hi = -1e9;
        const int n = 6000;
        for (int k = 0; k < n; ++k) {
            const float p = FxSmearProfile(0.05f + 0.6f * k / n, 1u, 33u, 40u, damage, 0.0f, 0.0f);
            sum += p;
            lo = std::min(lo, static_cast<double>(p));
            hi = std::max(hi, static_cast<double>(p));
        }
        RR_CHECK_RANGE(sum / n, 0.65, 1.3);
        RR_CHECK(hi - lo > 0.3);
        RR_CHECK(lo >= 0.3 - 1e-6 && hi <= 3.0 + 1e-6);
    }
    RR_CHECK(FxSmearDir(1u, 1u, 1.0f) == 3.0f);
    RR_CHECK(FxSmearDir(0u, 1u, 1.0f) == 1.0f);
    RR_CHECK(FxSmearDeposit(1.0f, 4.0f, 1.0f, 1.0f, 0.0f) == 5.0f);
    RR_CHECK(FxSmearDeposit(1.0f, 4.0f, 0.0f, 2.0f, 0.0f) == 0.0f);
    RR_CHECK_NEAR(FxSmearDeposit(1.0f, 4.0f, 0.05f, 2.0f, 0.0f), 2.0 * (0.5 + 0.2), 1e-6);
    // The thickest band: the profile's own most.
    for (float damage : {0.0f, 0.5f, 1.0f})
        for (float claws : {0.0f, 0.5f}) {
            float most = 0.0f;
            for (int k = 0; k < 6000; ++k) {
                const float rad = 0.05f + 0.6f * k / 6000.0f;
                most = std::max(most, FxSmearProfile(rad, 2u, 17u, 40u, damage, FxClawBump(rad, 0.05f, 0.65f), claws));
            }
            RR_CHECK(most <= FxSmearMost(damage, claws) + 1e-5f);
            RR_CHECK(most > 0.5f * FxSmearMost(damage, claws));
        }
    // Shown from 2.5 um over a sound blade's, fully at 8.5.
    RR_CHECK(FxSmearSeen(2.5f) == 0.0f);
    RR_CHECK_NEAR(FxSmearSeen(8.5f), 1.0, 1e-6);
    // The sweep's share from the park, across the arm's +-pi seam.
    RR_CHECK_NEAR(FxSweepShare(-3.0f, 3.0f, 1.75f), (6.2831853 - 6.0) / 1.75, 1e-4);
    RR_CHECK_NEAR(FxSweepShare(1.0f, 0.0f, 1.75f), 1.0 / 1.75, 1e-6);
    RR_CHECK_NEAR(FxSweepShare(3.0f, 0.0f, 1.75f), 1.0, 1e-6);
}
