// Round 11 of the reference water (shaders/common/fxw_micro.hlsli): the micro map's rules, its packing, the birth table's spacing,
// the pinning of small drops and the drawing rules, held here so that a change of a rule shows.

#include <algorithm>
#include <cmath>

#include "common/fxw_micro.hlsli"
#include "common/random.hlsli"
#include "test_framework.h"

using namespace rr;
using namespace rr::hlsl;

namespace {

FxMicroRates NoRates() {
    FxMicroRates k{};
    k.deposit = 0.0f;
    k.radiusIn = 0.4f;
    k.coarsen = 0.0f;
    k.overrun = 0.0f;
    k.wet = 0.0f;
    k.beadGain = 0.0f;
    k.beadRadius = kFxMicroBeadRadius;
    k.decay = 0.0f;
    k.uptake = 30.0f;
    k.cap = kFxMicroCap;
    k.trailSize = 0.0f;
    k.trailGate = 0.0f;
    return k;
}

// A micro texel whose four water texels hold the same: the trail now and in the frame before, the drops' bodies, a blade's pass, the
// trail's drying this frame.
FxMicroHere Glass(float dt, float trail = 0.0f, float trailBefore = 0.0f, float drops = 0.0f, float wiped = 0.0f, float dried = 0.0f) {
    FxMicroHere h = FxMicroHereEmpty(0.5f, 1.0f, dt);
    for (int k = 0; k < 4; ++k) FxMicroChild(h, trail, trailBefore, drops, wiped, dried, drops, 0.0f);
    return h;
}
FxMicroHere DryGlass(float dt) { return Glass(dt); }

FxMicroTexel Texel(float cover, float radius, uint gen = 0u) {
    FxMicroTexel m{};
    m.cover = cover;
    m.radius = radius;
    m.gen = gen;
    return m;
}

FxMicroTexel Run(FxMicroTexel m, const FxMicroHere& h, const FxMicroRates& k, int frames) {
    for (int i = 0; i < frames; ++i) m = FxMicroStep(m, h, k);
    return m;
}

} // namespace

RR_TEST(FxwMicro_TheBirthTableSpacingInverts) {
    // Entry i stands at the share FxBirthU(i) of the drops, and a pick there falls on the entry itself.
    for (uint i = 0u; i < kFxSizeEntries - 1u; ++i) RR_CHECK_NEAR(FxBirthX(FxBirthU(i)), static_cast<double>(i), 2e-3);
    RR_CHECK_NEAR(FxBirthU(0u), 0.0, 1e-7);
    RR_CHECK_NEAR(FxBirthU(15u), 0.9999, 1e-7);
    // Spaced cubically toward the top: the last percent of the drops spans the last three entries.
    for (uint i = 1u; i < kFxSizeEntries; ++i) RR_CHECK(FxBirthU(i) > FxBirthU(i - 1u));
    RR_CHECK(FxBirthU(11u) > 0.98f && FxBirthU(10u) < 0.98f);
    RR_CHECK_NEAR(FxBirthX(1.0f), 15.0, 1e-5);
}

RR_TEST(FxwMicro_PackingRoundsWithoutBias) {
    // A value between two steps rounds up or down at random: its mean over many writes is the value (the fog map's lesson).
    uint seed = 12345u;
    double sumCover = 0.0, sumRadius = 0.0;
    const float cover = 0.123456f, radius = 0.4321f;
    constexpr int kWrites = 100000;
    bool genKept = true;
    for (int k = 0; k < kWrites; ++k) {
        const float rc = rr_next(seed), rr = rr_next(seed);
        const uint v = FxMicroPack(cover, radius, 7u, rc, rr);
        sumCover += FxMicroCover(v);
        sumRadius += FxMicroRadius(v);
        genKept = genKept && FxMicroGeneration(v) == 7u;
    }
    RR_CHECK_NEAR(sumCover / kWrites, cover, 1e-4);
    RR_CHECK_NEAR(sumRadius / kWrites, radius, 1e-3);
    RR_CHECK(genKept);
    // A frame's decay at 144 fps (tau 90 s) is a hundredth of a step, and it survives the rounding on the whole.
    const float c0 = 0.1f, c1 = c0 * std::exp(-1.0f / 144.0f / 90.0f);
    double sumDecayed = 0.0;
    for (int k = 0; k < kWrites; ++k) sumDecayed += FxMicroCover(FxMicroPack(c1, 0.4f, 0u, rr_next(seed), 0.5f));
    RR_CHECK_NEAR(sumDecayed / kWrites, c1, 2e-5);
    RR_CHECK(sumDecayed / kWrites < c0 - 3e-6);
    // The ranges: none stays none; the cap and the radii's ends come back.
    RR_CHECK_NEAR(FxMicroCover(FxMicroPack(0.0f, 0.4f, 0u, 0.999f, 0.0f)), 0.0, 1e-7);
    RR_CHECK_NEAR(FxMicroCover(FxMicroPack(kFxMicroCap, 0.4f, 0u, 0.0f, 0.0f)), kFxMicroCap, 2e-4);
    RR_CHECK_NEAR(FxMicroRadius(FxMicroPack(0.0f, 0.0f, 0u, 0.0f, 0.0f)), 0.03, 1e-5);
    RR_CHECK_NEAR(FxMicroRadius(FxMicroPack(0.0f, 1.2f, 0u, 0.0f, 0.0f)), 1.2, 0.01);
    RR_CHECK_NEAR(FxMicroGeneration(FxMicroPack(0.3f, 0.4f, 300u, 0.0f, 0.0f)), 300u & 255u, 0.0);
}

RR_TEST(FxwMicro_DropletsLandOnlyOnDryGlass) {
    FxMicroRates k = NoRates();
    k.deposit = 0.01f;
    const float dt = 1.0f / 60.0f;
    // Dry glass: (1 - c) growth, about 1 - exp(-0.1) after 10 s.
    FxMicroTexel m = Run(Texel(0.0f, 0.4f), DryGlass(dt), k, 600);
    RR_CHECK_NEAR(m.cover, 1.0 - std::exp(-0.1), 2e-3);
    RR_CHECK_NEAR(m.radius, 0.4, 1e-4);
    // None where water stands: a drop's body, a trail.
    RR_CHECK_NEAR(Run(Texel(0.0f, 0.4f), Glass(dt, 0.0f, 0.0f, 0.9f), k, 600).cover, 0.0, 1e-7);
    RR_CHECK_NEAR(Run(Texel(0.0f, 0.4f), Glass(dt, 0.5f, 0.5f), k, 600).cover, 0.0, 1e-7);
    // ... nor where a splashing lamella's film keeps the glass wet; and more in the patches that take more.
    FxMicroRates wet = k;
    wet.wet = 1.0f;
    RR_CHECK_NEAR(Run(Texel(0.0f, 0.4f), DryGlass(dt), wet, 600).cover, 0.0, 1e-7);
    FxMicroHere patchy = DryGlass(dt);
    patchy.patch = 1.6f;
    RR_CHECK(Run(Texel(0.0f, 0.4f), patchy, k, 600).cover > m.cover * 1.5f);
    // The new droplets mix into the radius by their share.
    FxMicroRates small = k;
    small.radiusIn = 0.2f;
    const FxMicroTexel mixed = FxMicroStep(Texel(0.2f, 0.6f), DryGlass(1.0f), small);
    RR_CHECK(mixed.radius < 0.6f && mixed.radius > 0.55f);
}

RR_TEST(FxwMicro_BladesLeaveThreePerCentAndDealNewPlaces) {
    const FxMicroRates k = NoRates();
    const float dt = 1.0f / 60.0f;
    const FxMicroHere wiped = Glass(dt, 0.0f, 0.0f, 0.0f, 1.0f);
    const FxMicroTexel m = FxMicroStep(Texel(0.4f, 0.45f, 9u), wiped, k);
    RR_CHECK_NEAR(m.cover, 0.4 * 0.03, 1e-5);
    RR_CHECK_EQ(m.gen, 10u); // (cleared: the next droplets land elsewhere)
    // A worn rubber that lifts off (its pass removes nothing there) keeps them all.
    const FxMicroTexel kept = FxMicroStep(Texel(0.4f, 0.45f, 9u), Glass(dt), k);
    RR_CHECK_NEAR(kept.cover, 0.4, 1e-6);
    RR_CHECK_EQ(kept.gen, 9u);
    // Only a near-total clear deals new places: a partial uptake keeps them, and so does a texel that had next to none.
    const FxMicroHere half = Glass(dt, 0.0f, 0.0f, 0.0f, 0.5f);
    RR_CHECK_EQ(FxMicroStep(Texel(0.4f, 0.45f, 9u), half, k).gen, 9u);
    RR_CHECK_EQ(FxMicroStep(Texel(0.04f, 0.45f, 9u), wiped, k).gen, 9u);
    RR_CHECK_EQ(FxMicroStep(Texel(0.4f, 0.45f, 255u), wiped, k).gen, 0u);
}

RR_TEST(FxwMicro_TheCapHoldsAndFineDropletsDryFirst) {
    FxMicroRates k = NoRates();
    k.deposit = 5.0f;
    const FxMicroTexel full = Run(Texel(0.0f, 0.4f), DryGlass(1.0f / 60.0f), k, 3600);
    RR_CHECK(full.cover <= kFxMicroCap + 1e-6f);
    RR_CHECK_NEAR(full.cover, kFxMicroCap, 1e-3);
    // Drying goes as the radius squared: droplets of 0.1 mm go 17.6 times as fast as those of 0.42 mm (Hu & Larson, pinned caps).
    FxMicroRates dry = NoRates();
    dry.decay = 0.01f;
    const float dt = 0.1f;
    const float fine = FxMicroStep(Texel(0.3f, 0.1f), DryGlass(dt), dry).cover;
    const float mean = FxMicroStep(Texel(0.3f, kFxMicroRefRadius), DryGlass(dt), dry).cover;
    RR_CHECK_NEAR(std::log(fine / 0.3f) / std::log(mean / 0.3f), (0.42 / 0.1) * (0.42 / 0.1), 0.05);
    // ... bounded: the largest no slower than a quarter of the rate.
    const float big = FxMicroStep(Texel(0.3f, 0.9f), DryGlass(dt), dry).cover;
    RR_CHECK_NEAR(std::log(big / 0.3f) / std::log(mean / 0.3f), 0.25, 0.01);
}

RR_TEST(FxwMicro_RunnersFreshTrailsAndUndrawnImpactsTakeThem) {
    const FxMicroRates k = NoRates();
    const float dt = 1.0f / 60.0f;
    // A runner's body over a texel for three frames takes about four fifths of them (the classic's 85 % in a runner's path).
    RR_CHECK_RANGE(Run(Texel(0.4f, 0.45f), Glass(dt, 0.0f, 0.0f, 1.0f), k, 3).cover / 0.4f, 0.15, 0.3);
    // A fresh trail's film takes them at 4 a second; a drying thin one does not.
    RR_CHECK_NEAR(Run(Texel(0.4f, 0.45f), Glass(dt, 0.8f, 0.8f), k, 60).cover / 0.4f, std::exp(-4.0), 2e-3);
    RR_CHECK_NEAR(Run(Texel(0.4f, 0.45f), Glass(dt, 0.45f, 0.45f), k, 60).cover, 0.4, 1e-5);
    // The impacts the new look does not draw overrun them.
    FxMicroRates over = k;
    over.overrun = 1.0f;
    RR_CHECK_NEAR(Run(Texel(0.4f, 0.45f), DryGlass(dt), over, 60).cover / 0.4f, std::exp(-1.0), 2e-3);
}

RR_TEST(FxwMicro_AThinTrailDryingBeads) {
    FxMicroRates k = NoRates();
    k.beadGain = 0.9f;
    k.beadRadius = 0.45f;
    const float dt = 1.0f / 60.0f;
    // A trail drying from 0.45 to nothing at 0.6 a second leaves droplets over a third of its glass, of the beads' radius.
    FxMicroTexel m = Texel(0.0f, 0.4f);
    float trail = 0.45f;
    for (int i = 0; i < 120 && trail > 0.0f; ++i) {
        const float before = trail;
        trail = std::max(trail - 0.01f, 0.0f);
        m = FxMicroStep(m, Glass(dt, trail, before, 0.0f, 0.0f, 0.01f), k);
    }
    RR_CHECK_RANGE(m.cover, 0.25, 0.45);
    RR_CHECK_NEAR(m.radius, 0.45, 1e-3);
    // None from a thick trail, none from one a blade wipes, none under a drop.
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f), Glass(dt, 0.7f, 0.71f, 0.0f, 0.0f, 0.01f), k).cover, 0.0, 1e-7);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f), Glass(dt, 0.2f, 0.21f, 0.0f, 1.0f, 0.01f), k).cover, 0.0, 1e-7);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f), Glass(dt, 0.2f, 0.21f, 1.0f, 0.0f, 0.01f), k).cover, 0.0, 1e-7);
}

RR_TEST(FxwMicro_EachWaterTexelUnderAMicroTexelCountsOnItsOwn) {
    // The round's review (finding 1): the 2 x 2 water texels under a micro texel were averaged before the rules that are not linear.
    const float dt = 1.0f / 60.0f;
    FxMicroRates k = NoRates();
    // Half of it under a fresh lane (trail 0.8), half dry: the lane's film takes the droplets at half its rate - the mean of the four,
    // 0.4, took none -, and new ones land on the dry half only.
    FxMicroHere lane = FxMicroHereEmpty(0.5f, 1.0f, dt);
    for (int i = 0; i < 2; ++i) FxMicroChild(lane, 0.8f, 0.8f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 2; ++i) FxMicroChild(lane, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    RR_CHECK_NEAR(lane.open, 0.5, 1e-6);
    RR_CHECK_NEAR(lane.merge, 0.5, 1e-6);
    RR_CHECK_NEAR(Run(Texel(0.4f, 0.45f), lane, k, 60).cover / 0.4f, std::exp(-2.0), 2e-3);
    RR_CHECK_NEAR(Run(Texel(0.4f, 0.45f), Glass(dt, 0.4f, 0.4f), k, 60).cover, 0.4, 1e-5); // (the mean taken first)
    FxMicroRates rain = k;
    rain.deposit = 0.01f;
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f), lane, rain).cover,
                  0.5 * FxMicroStep(Texel(0.0f, 0.4f), DryGlass(dt), rain).cover * std::exp(-dt * kFxMicroFilmMerge * 0.5), 1e-9);
    // A thick track's edge drying (two texels of it at 0.8, two dry): no beads - each texel's own trail is too thick; the mean, 0.4,
    // beaded as a thin trail.
    FxMicroRates beads = k;
    beads.beadGain = 0.9f;
    FxMicroHere edge = FxMicroHereEmpty(0.5f, 1.0f, dt);
    for (int i = 0; i < 2; ++i) FxMicroChild(edge, 0.8f, 0.81f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f);
    for (int i = 0; i < 2; ++i) FxMicroChild(edge, 0.0f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f), edge, beads).cover, 0.0, 1e-7);
    RR_CHECK(FxMicroStep(Texel(0.0f, 0.4f), Glass(dt, 0.4f, 0.405f, 0.0f, 0.0f, 0.01f), beads).cover > 0.002f);
    // A thin trail over half of it beads on that half only: half the beads of a texel thin all over.
    FxMicroHere thinHalf = FxMicroHereEmpty(0.5f, 1.0f, dt);
    for (int i = 0; i < 2; ++i) FxMicroChild(thinHalf, 0.2f, 0.21f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f);
    for (int i = 0; i < 2; ++i) FxMicroChild(thinHalf, 0.0f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f), thinHalf, beads).cover,
                  0.5 * FxMicroStep(Texel(0.0f, 0.4f), Glass(dt, 0.2f, 0.21f, 0.0f, 0.0f, 0.01f), beads).cover, 1e-7);
    // The blades: a line passing two of the four this frame wipes the texel as a pass does - their most -, not half of one (the other
    // half's frame would leave a quarter, not 3 %).
    FxMicroHere line = FxMicroHereEmpty(0.5f, 1.0f, dt);
    for (int i = 0; i < 2; ++i) FxMicroChild(line, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 2; ++i) FxMicroChild(line, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.4f, 0.45f), line, k).cover, 0.4 * 0.03, 1e-5);
    // ... fading out over the rubber's last 2 cm at either end (the wiped arcs' edges no cut through the droplets).
    RR_CHECK_NEAR(FxMicroWipeEnds(0.5f, 0.2f, 0.9f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxMicroWipeEnds(0.2f, 0.2f, 0.9f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxMicroWipeEnds(0.21f, 0.2f, 0.9f), 0.5, 1e-4);
    RR_CHECK_NEAR(FxMicroWipeEnds(0.89f, 0.2f, 0.9f), 0.5, 1e-4);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.4f, 0.45f), Glass(dt, 0.0f, 0.0f, 0.0f, FxMicroWipeEnds(0.21f, 0.2f, 0.9f)), k).cover,
                  0.4 * (1.0 - 0.5 * 0.97), 1e-4);
}

RR_TEST(FxwMicro_NoSmallNorTrailDropletsKeepsTheGlassClear) {
    // Small droplets 0 (no deposit) and Trail droplets 0 (no beads): a drying trail and the rain lay nothing.
    FxMicroRates k = NoRates();
    k.decay = 0.0111f;
    k.overrun = 0.001f;
    FxMicroTexel m = Texel(0.0f, 0.4f);
    for (int i = 0; i < 600; ++i) m = FxMicroStep(m, Glass(1.0f / 60.0f, 0.3f, 0.31f, 0.0f, 0.0f, 0.01f), k);
    RR_CHECK_NEAR(m.cover, 0.0, 1e-9);
}

RR_TEST(FxwMicro_ArrivalsCoarsenTheDroplets) {
    FxMicroRates k = NoRates();
    k.coarsen = 0.01f;
    k.radiusIn = 0.4f;
    const FxMicroTexel m = Run(Texel(kFxMicroCap, 0.4f), DryGlass(1.0f / 60.0f), k, 6000); // 100 s at the cap
    RR_CHECK_NEAR(m.radius, 0.4 + 100.0 * 0.4 * 0.01, 0.01);
    FxMicroRates wet = k;
    wet.wet = 1.0f;
    RR_CHECK_NEAR(Run(Texel(kFxMicroCap, 0.4f), DryGlass(1.0f / 60.0f), wet, 600).radius, 0.4, 1e-5);
    // ... never past 0.9 mm (a drop's size: optional promotion, not here).
    RR_CHECK(Run(Texel(kFxMicroCap, 0.85f), DryGlass(1.0f), k, 200).radius <= 0.9f + 1e-6f);
}

RR_TEST(FxwMicro_DrawingAndPinningRules) {
    // The cells' density: the classic MicroDroplets' rule (9 in 10 at the cap).
    RR_CHECK_NEAR(FxMicroDensity(kFxMicroCap), 0.9, 1e-6);
    RR_CHECK_NEAR(FxMicroDensity(0.3f), 0.9 * 0.3 / 0.55, 1e-6);
    RR_CHECK_NEAR(FxMicroDensity(0.0f), 0.0, 1e-7);
    // A droplet's radius: its mean over the picks is the texel's.
    double sum = 0.0;
    for (int k = 0; k < 10000; ++k) sum += FxMicroDotRadius(0.42f, (k + 0.5f) / 10000.0f);
    RR_CHECK_NEAR(sum / 10000.0, 0.42, 0.005);
    RR_CHECK_NEAR(FxMicroDotRadius(0.8f, 1.0f), 0.9, 1e-6);
    RR_CHECK_NEAR(FxMicroDotRadius(0.01f, 0.0f), kFxMicroRadiusLeast, 1e-6);
    // A drop the wide read keeps a fifth of is unresolved; one it keeps most of is a lens of its own.
    RR_CHECK_NEAR(FxUnresolved(0.15f, 1.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxUnresolved(0.8f, 1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxUnresolved(0.45f, 1.0f), 0.5, 1e-5);
    // D: a slow drop under the weight that frees one stands; faster, heavier, or with a film flowing past, it moves.
    RR_CHECK(FxPinned(0.005f, 0.01f, 0.0004f, 0.00095f, 0.0f));
    RR_CHECK(!FxPinned(0.02f, 0.01f, 0.0004f, 0.00095f, 0.0f));
    RR_CHECK(!FxPinned(0.005f, 0.01f, 0.001f, 0.00095f, 0.0f));
    RR_CHECK(!FxPinned(0.005f, 0.01f, 0.0004f, 0.00095f, 0.01f));
}

RR_TEST(FxwMicro_ARunnerLeavesDropletsBehindIt) {
    // The classic's trail droplets on the reference water (the user, 2026-11-17: "aquelas gotinhas que vão deixando rastros para trás
    // enquanto caem quando a chuva é mais leve e o veículo está com menos movimento").
    const float dt = 1.0f / 60.0f;
    // The event: a body there in the frame before, sliding at 5 cm/s, none now - a runner has just left. One that vanished in place
    // (joined, dried away, pinned), crawled, is still over it, or was never there leaves none.
    RR_CHECK_NEAR(FxRunnerLeft(1.0f, 0.0f, 0.05f, 0.3f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxRunnerLeft(1.0f, 0.0f, 0.0f, 0.3f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxRunnerLeft(1.0f, 0.0f, 0.005f, 0.3f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxRunnerLeft(1.0f, 1.0f, 0.05f, 0.3f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxRunnerLeft(0.0f, 0.0f, 0.05f, 0.3f), 0.0, 1e-6);
    // ... once a pass at any frame rate: a body's edge 1.5 mm wide sliding off a texel at 2 and at 8 cm/s, its stamp falling there from
    // 1 to 0, seen at 30, 60, 144 and 240 frames a second - the same single event (the review: under a quarter in one frame missed it).
    for (const double speed : {0.02, 0.08}) {
        for (const double fps : {30.0, 60.0, 144.0, 240.0}) {
            double events = 0.0, wBefore = 1.0;
            for (int f = 1; f <= static_cast<int>(fps * 0.5); ++f) {
                const double w = std::clamp(1.0 - (f / fps) * speed / 0.0015, 0.0, 1.0);
                events += FxRunnerLeft(static_cast<float>(wBefore), static_cast<float>(w), static_cast<float>(speed), 0.3f);
                wBefore = w;
            }
            RR_CHECK_NEAR(events, 1.0, 1e-6);
        }
    }
    // Their size by its pace, (v / 0.1 m/s)^0.22.
    RR_CHECK_NEAR(FxTrailPace(0.1f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxTrailPace(0.4f), std::pow(4.0, 0.22), 1e-5);
    RR_CHECK_NEAR(FxTrailPace(0.001f), std::pow(0.05, 0.22), 1e-5);
    // A texel half of which a runner has just left at 0.1 m/s, on dry glass, TrailDroplets 1, nothing gating: droplets of the classic's
    // size, as many as its 45 % of 1.8 mm cells at a patch of 1 (the cap on this lattice), in places of their own, marked as the runner's.
    FxMicroRates k = NoRates();
    k.trailSize = kFxTrailDropletSize;
    k.trailGate = 1.0f;
    FxMicroHere left = FxMicroHereEmpty(0.3f, 1.0f, dt);
    for (int i = 0; i < 2; ++i) FxMicroChild(left, 0.9f, 0.9f, 0.0f, 0.0f, 0.0f, 1.0f, 0.1f);
    for (int i = 0; i < 2; ++i) FxMicroChild(left, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    RR_CHECK_NEAR(left.runner, 0.5, 1e-6);
    const FxMicroTexel laid = FxMicroStep(Texel(0.0f, 0.4f, 7u), left, k);
    RR_CHECK_NEAR(laid.cover, std::min(kFxTrailDropletCover, kFxMicroCap), 1e-5);
    RR_CHECK_NEAR(laid.radius, kFxTrailDropletSize, 1e-4);
    RR_CHECK_EQ(laid.gen, 8u);
    RR_CHECK_EQ(laid.trail, 1u);
    // ... fewer in a thinner patch, larger behind a faster runner.
    FxMicroHere patchy = left;
    patchy.trailPatch = 0.5f;
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f, 7u), patchy, k).cover, 0.5 * kFxTrailDropletCover, 1e-5);
    FxMicroHere fast = FxMicroHereEmpty(0.3f, 1.0f, dt);
    for (int i = 0; i < 2; ++i) FxMicroChild(fast, 0.9f, 0.9f, 0.0f, 0.0f, 0.0f, 1.0f, 0.4f);
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f, 7u), fast, k).radius, kFxTrailDropletSize * std::pow(4.0, 0.22), 1e-3);
    // The frames after: its places stay, its fresh trail's film does not take them up (they are that film broken up), and the trail's
    // drying does not bead them a second time.
    FxMicroHere after = FxMicroHereEmpty(0.3f, 1.0f, dt);
    for (int i = 0; i < 4; ++i) FxMicroChild(after, 0.9f, 0.9f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    const FxMicroTexel kept = Run(laid, after, k, 60);
    RR_CHECK_EQ(kept.gen, 8u);
    RR_CHECK_EQ(kept.trail, 1u);
    RR_CHECK_NEAR(kept.cover, laid.cover, 1e-5);
    FxMicroRates beads = k;
    beads.beadGain = 0.9f;
    RR_CHECK_NEAR(FxMicroStep(laid, Glass(dt, 0.2f, 0.21f, 0.0f, 0.0f, 0.01f), beads).cover, laid.cover, 1e-6);
    // ... but a film that comes over them later - a trail rising - takes them up like any micro droplets, and their mark (the review,
    // finding 6): a second of it leaves e^-4.
    FxMicroHere film = FxMicroHereEmpty(0.3f, 1.0f, dt);
    for (int i = 0; i < 4; ++i) FxMicroChild(film, 0.9f, 0.2f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    RR_CHECK_NEAR(film.mergeNew, 1.0, 1e-6);
    const FxMicroTexel flooded = FxMicroStep(laid, film, k);
    RR_CHECK_EQ(flooded.trail, 0u);
    RR_CHECK_NEAR(flooded.cover / laid.cover, std::exp(-dt * kFxMicroFilmMerge), 1e-4);
    RR_CHECK_NEAR(Run(laid, film, k, 60).cover / laid.cover, std::exp(-4.0), 2e-3);
    // Only where its droplets make the most of the texel's are they dealt places of their own: a runner clipping a corner of a texel
    // already holding droplets adds some and leaves those standing beside its path where they are; a texel already full is neither
    // marked nor dealt anew (finding 5).
    FxMicroHere clip = FxMicroHereEmpty(0.3f, 1.0f, dt);
    FxMicroChild(clip, 0.9f, 0.9f, 0.0f, 0.0f, 0.0f, 1.0f, 0.1f);
    for (int i = 0; i < 3; ++i) FxMicroChild(clip, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    const FxMicroTexel beside = FxMicroStep(Texel(0.4f, 0.4f, 7u), clip, k);
    RR_CHECK_EQ(beside.gen, 7u);
    RR_CHECK_EQ(beside.trail, 0u);
    const double c1 = 0.4 * std::exp(-dt * kFxMicroFilmMerge * 0.25); // (its own fresh quarter's film first)
    RR_CHECK_NEAR(beside.cover, c1 + (kFxMicroCap - c1) * 0.5, 1e-5);
    const FxMicroTexel full = FxMicroStep(Texel(kFxMicroCap, 0.4f, 7u), left, k);
    RR_CHECK_EQ(full.gen, 7u);
    RR_CHECK_EQ(full.trail, 0u);
    RR_CHECK_NEAR(full.cover, kFxMicroCap, 1e-6);
    // None where the trails round make a film, on a gated pane (the lamellae, the air at speed), nor at TrailDroplets 0.
    FxMicroHere wet = left;
    wet.wetAround = 0.8f;
    const FxMicroTexel onFilm = FxMicroStep(Texel(0.0f, 0.4f, 7u), wet, k);
    RR_CHECK_NEAR(onFilm.cover, 0.0, 1e-7);
    RR_CHECK_EQ(onFilm.trail, 0u);
    RR_CHECK_EQ(onFilm.gen, 7u);
    FxMicroRates gated = k;
    gated.trailGate = 0.0f;
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f, 7u), left, gated).cover, 0.0, 1e-7);
    FxMicroRates none = k;
    none.trailSize = 0.0f;
    RR_CHECK_NEAR(FxMicroStep(Texel(0.0f, 0.4f, 7u), left, none).cover, 0.0, 1e-7);
    // The next runner over all of it takes them (its body) and their mark; leaving, it lays its own, in new places.
    FxMicroHere over = FxMicroHereEmpty(0.3f, 1.0f, dt);
    for (int i = 0; i < 4; ++i) FxMicroChild(over, 0.9f, 0.9f, 1.0f, 0.0f, 0.0f, 1.0f, 0.1f);
    const FxMicroTexel taken = Run(laid, over, k, 3);
    RR_CHECK_EQ(taken.trail, 0u);
    RR_CHECK(taken.cover < 0.3f * laid.cover);
    const FxMicroTexel again = FxMicroStep(taken, left, k);
    RR_CHECK_EQ(again.trail, 1u);
    RR_CHECK_EQ(again.gen, (taken.gen + 1u) & 255u);
    // A blade's pass takes them - the classic's 3 % - and their mark.
    const FxMicroTexel wipedOff = FxMicroStep(laid, Glass(dt, 0.0f, 0.0f, 0.0f, 1.0f), NoRates());
    RR_CHECK_NEAR(wipedOff.cover, laid.cover * kFxMicroWipeLeft, 1e-5);
    RR_CHECK_EQ(wipedOff.trail, 0u);
    // The mark rides in the packed texel's bit 30, apart from the rest.
    const uint v = FxMicroPack(0.3f, 0.6f, 200u, 0.0f, 0.0f);
    RR_CHECK(!FxMicroTrail(v));
    RR_CHECK(FxMicroTrail(FxMicroMarkTrail(v, 1u)));
    RR_CHECK_EQ(FxMicroMarkTrail(FxMicroMarkTrail(v, 1u), 0u), v);
    RR_CHECK_EQ(FxMicroGeneration(FxMicroMarkTrail(v, 1u)), 200u);
    RR_CHECK_NEAR(FxMicroCover(FxMicroMarkTrail(v, 1u)), FxMicroCover(v), 1e-7);
    RR_CHECK_NEAR(FxMicroRadius(FxMicroMarkTrail(v, 1u)), FxMicroRadius(v), 1e-7);
    // Drawn by the classic's radius rule, (z - 0.12 u) (0.45 + 1.1 s^2): at z 0.66 mm from 0.30 to 0.84 mm, a mean near 0.49; at most
    // 0.9 mm; none where z is spent.
    RR_CHECK_NEAR(FxTrailDropletRadius(0.66f, 0.0f, 0.0f), 0.66 * 0.45, 1e-6);
    RR_CHECK_NEAR(FxTrailDropletRadius(0.66f, 1.0f, 1.0f), 0.54 * 1.55, 1e-5);
    RR_CHECK_NEAR(FxTrailDropletRadius(0.8f, 0.0f, 1.0f), 0.9, 1e-6);
    RR_CHECK(FxTrailDropletRadius(0.05f, 1.0f, 0.0f) <= 0.0f);
    double mean = 0.0;
    for (int a = 0; a < 100; ++a)
        for (int b = 0; b < 100; ++b) mean += FxTrailDropletRadius(0.66f, (a + 0.5f) / 100.0f, (b + 0.5f) / 100.0f);
    RR_CHECK_RANGE(mean / 10000.0, 0.45, 0.50);
}
