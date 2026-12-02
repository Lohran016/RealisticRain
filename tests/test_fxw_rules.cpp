// The rules of the reference water (shaders/common/fxw_rules.hlsli): the numbers the study of the user's reference gives, held
// here so that a change of a rule shows.

#include <cmath>

#include "common/fxw_rules.hlsli"
#include "test_framework.h"

using namespace rr;
using namespace rr::hlsl;

RR_TEST(Fxw_ADropLivesAboutTwentyFiveSecondsAndFadesInItsLast) {
    float life = kFxLifeBorn, t = 0.0f;
    const float dt = 1.0f / 60.0f;
    while (life > 0.0f && t < 100.0f) {
        life -= FxAgeing(life, dt);
        t += dt;
    }
    RR_CHECK_NEAR(t, 25.0, 0.1); // 6 units at a quarter of the time, the last at the time itself
    // Its radius: grown in from nothing, and shrinking with the last unit of life only.
    RR_CHECK_NEAR(FxRadius(0.0f, 1.0f, 7.0f, 0.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxRadius(0.75f, 1.0f, 3.0f, 0.0f), 0.75 * 0.0028, 1e-7);
    RR_CHECK_NEAR(FxRadius(0.75f, 1.0f, 0.5f, 0.0f), 0.5 * 0.75 * 0.0028, 1e-7);
    // A fresh hit is larger: by 1.6 of its impact, which is gone in a few tenths of a second.
    RR_CHECK_NEAR(FxRadius(0.75f, 0.0f, 7.0f, 2.0f) / FxRadius(0.75f, 0.0f, 7.0f, 0.0f), 4.2, 1e-4);
    float impact = 3.0f;
    for (int i = 0; i < 18; ++i) impact *= FxImpactKeep(dt); // 0.3 s
    RR_CHECK(impact < 0.2f);
}

RR_TEST(Fxw_StickingIsABudgetSpentByForceFlowAndCrowd) {
    // Born stuck with between a fifth and all of the budget.
    RR_CHECK_NEAR(FxStickBorn(0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxStickBorn(1.0f), 0.2, 1e-6);
    // Time alone takes a fiftieth a second: a drop on a standing vehicle's glass sits for most of its life.
    float stick = 1.0f;
    for (int i = 0; i < 600; ++i) stick = FxStick(stick, 1.0f / 60.0f, FxSizeTerm(0.5f), 0.0f, 0.0f);
    RR_CHECK_NEAR(stick, 0.8, 1e-3);
    // A film flowing past takes it at once, by the drop's size.
    RR_CHECK(FxStick(1.0f, 1.0f / 60.0f, FxSizeTerm(1.0f), 0.1f, 0.0f) < 0.6f);
    RR_CHECK_NEAR(FxStick(1.0f, 1.0f / 60.0f, FxSizeTerm(0.0f), 0.1f, 0.0f), 1.0, 1e-3); // (a small one in the same flow: none)
    // The force: nothing under a thousandth, three times the rest a step of the reference's.
    RR_CHECK_NEAR(FxStickSpent(0.0009f, 0.0f, 1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxStickSpent(0.0110f, 0.0f, 1.0f), 0.03, 1e-6);
    RR_CHECK_NEAR(FxStickSpent(0.0110f, 0.0f, 2.0f), 0.06, 1e-6); // (a frame twice as long: twice)
    // The budget never goes far below nothing, nor above all.
    RR_CHECK_NEAR(FxStick(-0.2f, 1.0f, 2.0f, 1.0f, 1.0f), -0.2, 1e-6);
    // At speed fewer drops are born stuck: all of them standing, none from 200 km/h.
    RR_CHECK_NEAR(FxStickChance(0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxStickChance(25.0f), 0.61, 1e-5);
    RR_CHECK_NEAR(FxStickChance(60.0f), 0.0, 1e-6);
}

RR_TEST(Fxw_TheGlassPushesADropAsideOnlyInAFewPlaces) {
    RR_CHECK_NEAR(FxKick(0.5f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxKick(-0.69f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxKick(0.8f), 0.5, 1e-5);
    RR_CHECK_NEAR(FxKick(-0.95f), -1.0, 1e-6);
    // A drop steers by trail that holds no drop.
    RR_CHECK_NEAR(FxSteerWater(0.6f, 0.0f), 0.6, 1e-6);
    RR_CHECK_NEAR(FxSteerWater(0.6f, 0.3f), 0.0, 1e-6);
    // In a wet place a drop running across the force is turned; along it, or on dry glass, it is not.
    RR_CHECK_NEAR(FxTurnKeep(1.0f / 60.0f, 1.0f, 1.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxTurnKeep(1.0f / 60.0f, 0.1f, 0.0f), 1.0, 1e-6);
    RR_CHECK(FxTurnKeep(1.0f / 60.0f, 1.0f, 0.0f) < 0.76f);
    // Near the edge of the glass the force counts for less, and at the very edge the drop dries.
    RR_CHECK_NEAR(FxEdge(1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxEdge(0.7f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxForceGain(FxEdgeSlow(1.0f)), 12.0, 1e-5);
    RR_CHECK_NEAR(FxEdgeDrain(0.8f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxEdgeDrain(1.0f), 1.2, 1e-5);
}

RR_TEST(Fxw_AStampIsAMesaAndAFreshHitARing) {
    // At rest: flat to half the radius, a straight fall to a floor of a fifth, which holds to the outline.
    RR_CHECK_NEAR(FxProfile(0.0f, 1.0f, 0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxProfile(0.5f, 1.0f, 0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxProfile(0.75f, 1.0f, 0.0f), 0.5, 1e-6);
    RR_CHECK_NEAR(FxProfile(0.95f, 1.0f, 0.0f), 0.2, 1e-6);
    RR_CHECK_NEAR(FxProfile(1.0f, 1.0f, 0.0f), 0.2, 1e-6);
    // Moving (a wake of 2): a core half as wide in a soft wake that ends at the quad's edge.
    RR_CHECK_NEAR(FxWake(0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxWake(0.5f), 2.0, 1e-6);
    RR_CHECK_NEAR(FxProfile(0.25f, 2.0f, 0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxProfile(0.75f, 2.0f, 0.0f), 0.1, 1e-6);
    RR_CHECK_NEAR(FxProfile(1.0f, 2.0f, 0.0f), 0.0, 1e-6);
    // A strong fresh hit: the middle hollow, a ring from six tenths of the radius, no floor.
    RR_CHECK_NEAR(FxFresh(1.5f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxFresh(4.5f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxProfile(0.3f, 1.0f, 1.0f), 0.0, 1e-6);
    RR_CHECK(FxProfile(0.8f, 1.0f, 1.0f) > 0.9f);
    RR_CHECK_NEAR(FxProfile(1.0f, 1.0f, 1.0f), 0.0, 1e-6);
    // The stamp reaches ahead by the drop's speed, twice its radius at most; a pushed drop leaves no trail.
    RR_CHECK_NEAR(FxStretch(0.002f, 0.13f), 0.002, 1e-6);
    RR_CHECK_NEAR(FxStretch(0.002f, 1.0f), 0.004, 1e-6);
    RR_CHECK_NEAR(FxTrailStamp(0.5f, false), 0.99, 1e-6);
    RR_CHECK_NEAR(FxTrailStamp(0.5f, true), 0.0, 1e-6);
}

RR_TEST(Fxw_TheTrailDriesInPatchesAndABladeWipesIt) {
    RR_CHECK_NEAR(FxDryPatch(0.30f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxDryPatch(0.40f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxTrailAfter(0.5f, 0.1f, 0.0f, 0.0f), 0.4, 1e-6);
    RR_CHECK_NEAR(FxTrailAfter(0.05f, 0.1f, 0.0f, 0.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxTrailAfter(0.5f, 0.0f, 1.0f, 0.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxTrailAfter(0.9f, 0.0f, 0.33f, 0.0f), 0.603, 1e-5); // (the edge beside a rubber: a third a frame)
    // How lately a blade passed: all of it under the blade, falling by the slow drying after.
    RR_CHECK_NEAR(FxWipedLately(0.0f, 1.0f, 0.01f), 0.99, 1e-6);
    RR_CHECK_NEAR(FxWipedLately(0.5f, 0.0f, 0.01f), 0.49, 1e-6);
    RR_CHECK_NEAR(FxWipedLately(0.005f, 0.0f, 0.01f), 0.0, 1e-6);
    // The surface: trail and drops as one body, its slope stored about a half.
    RR_CHECK_NEAR(FxHeight(0.3f, 0.7f), 0.7, 1e-6);
    RR_CHECK_NEAR(FxSlopeStored(0.5f, 0.5f), 0.5, 1e-6);
    RR_CHECK_NEAR(FxSlopeStored(0.7f, 0.5f), 0.28, 1e-6);
}

RR_TEST(Fxw_ThickWaterSettlesNearOneAndAHalfTimesTheCover) {
    // (around = three times the mean cover; it grows only while that is more than twice the scalar)
    const float cover = 0.2f, dt = 1.0f / 60.0f;
    float fog = 0.0f;
    for (int i = 0; i < 3600; ++i) fog = FxFog(fog, 3.0f * cover, dt, 0.0f, 0.0f);
    RR_CHECK(fog > 1.2f * cover && fog < 1.5f * cover + 0.01f);
    // A blade takes it; no water around lets it fall.
    RR_CHECK_NEAR(FxFog(fog, 3.0f * cover, dt, 1.0f, 0.0f), 0.0, 1e-6);
    float falling = fog;
    for (int i = 0; i < 600; ++i) falling = FxFog(falling, 0.0f, dt, 0.0f, 0.0f);
    RR_CHECK_NEAR(falling, 0.0, 1e-6);
}

RR_TEST(Fxw_TheGlassMaterialsRules) {
    // A drop's body from the map's w: none under 0.45, all of it from 0.75; heavy rain lowers both by a fifth.
    RR_CHECK_NEAR(FxBody(0.45f, 0.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxBody(0.75f, 0.0f), 1.0, 1e-3);
    RR_CHECK(FxBody(0.45f, 1.0f) > 0.6f);
    // Thin water bends a tenth of what a drop does.
    RR_CHECK_NEAR(FxNormalStrength(0.0f), 0.1, 1e-6);
    RR_CHECK_NEAR(FxNormalStrength(1.0f), 1.0, 1e-6);
    // The bend: a quarter of the picture for a unit of the normal in light rain, half in the heaviest.
    RR_CHECK_NEAR(FxRefraction(0.0f), 0.25, 1e-6);
    RR_CHECK_NEAR(FxRefraction(1.0f), 0.5, 1e-6);
    // The scene is read sharp on clear glass and soft in thick water, softer where drops sit on it.
    RR_CHECK_NEAR(FxBlurBias(0.0f, 0.0f), -2.0, 1e-6);
    RR_CHECK_NEAR(FxBlurBias(1.0f, 0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxBlurBias(1.0f, 1.0f), 3.0, 1e-6);
    // The mirror by the tilt: a fifth in a drop's flat middle, up to seven tenths on its rim; none on flat thin water.
    RR_CHECK_NEAR(FxFresnel(1.0f, 0.0f), 0.2, 1e-6);
    RR_CHECK_NEAR(FxFresnel(0.0f, 0.0f), 0.7, 1e-6);
    RR_CHECK_NEAR(FxFresnel(1.0f, 1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxNoBody(0.0f, 0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxNoBody(1.0f, 0.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxNoBody(1.0f, 0.25f), 1.0, 1e-6); // (a drop on a trail: thin water again)
    // A drop's middle is mostly clear, thin water opaque - with its own, barely bent picture; half a cover shows nothing yet.
    RR_CHECK_NEAR(FxWaterAlpha(0.0f, 0.2f, 1.0f), 0.2, 1e-6);
    RR_CHECK_NEAR(FxWaterAlpha(1.0f, 0.0f, 1.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxWaterAlpha(1.0f, 0.0f, 0.5f), 0.0, 1e-6);
    // The final alpha's curve lifts the low ones.
    RR_CHECK_NEAR(FxAlphaCurve(0.2f), 0.2759, 1e-3);
    RR_CHECK_NEAR(FxAlphaCurve(0.5f), 0.7071, 1e-3);
    RR_CHECK_NEAR(FxAlphaCurve(1.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxAlphaCurve(0.0f), 0.0, 1e-6);
    // The thick-water layer: none under a tenth of the scalar, six tenths at most on bare glass, less under water, none where a
    // blade has just passed.
    RR_CHECK_NEAR(FxBlurLayer(0.1f, 0.0f, 0.0f, 0.0f, 1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxBlurLayer(0.5f, 0.0f, 0.0f, 0.0f, 1.0f), 0.6, 1e-6);
    RR_CHECK_NEAR(FxBlurLayer(0.5f, 1.0f, 0.0f, 0.0f, 1.0f), 0.4, 1e-6);
    RR_CHECK_NEAR(FxBlurLayer(0.5f, 0.0f, 1.0f, 0.0f, 1.0f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxBlurLayer(0.5f, 0.0f, 0.0f, 0.0f, 0.0f), 0.4, 1e-6);
    // Micro droplets: on glass whose surroundings are dry, and everywhere in thick water.
    RR_CHECK_NEAR(FxMicroDry(0.3f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxMicroDry(0.4f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxMicroInFog(0.5f), 0.0, 1e-6);
    RR_CHECK(FxMicroInFog(1.0f) > 1.0f);
    // A lamp's lobe on a rim: only the steepest part answers.
    RR_CHECK(FxLampLobe(0.8f) < 0.03f);
    RR_CHECK(FxLampLobe(0.95f) > 0.35f);
}

RR_TEST(Fxw_UnderABlade) {
    // Two drops in a thousand are carried hidden, two in a thousand feed the blade's load; the rest follow at 5 to 25 % of the blade.
    int riders = 0, loads = 0;
    float least = 1.0f, most = 0.0f;
    const int n = 200000;
    for (int i = 0; i < n; ++i) {
        const float seed = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
        riders += FxRider(seed) ? 1 : 0;
        loads += FxLoads(seed) ? 1 : 0;
        least = std::min(least, FxPushShare(seed));
        most = std::max(most, FxPushShare(seed));
    }
    RR_CHECK(riders > n / 1000 && riders < n * 4 / 1000);
    RR_CHECK(loads > n / 1000 && loads < n * 4 / 1000);
    RR_CHECK(least >= 0.05f && least < 0.06f);
    RR_CHECK(most <= 0.25f && most > 0.24f);
    RR_CHECK_NEAR(FxLoad(0.05f), 0.0, 1e-6);
    RR_CHECK_NEAR(FxLoad(1.0f), 0.25, 1e-6);
}

RR_TEST(Fxw_DropsThatJoinKeepTheirWaterAndRunFaster) {
    // A drop's water and size go both ways, and two drops of one size make one of a quarter more radius (the cube root of two).
    for (float s = 0.0f; s <= 1.8f; s += 0.3f) RR_CHECK_NEAR(FxSizeOfVolume(FxDropVolume(s)), s, 1e-4);
    const float joined = FxSizeOfVolume(2.0f * FxDropVolume(1.0f));
    RR_CHECK_NEAR(FxDropRadius(joined) / FxDropRadius(1.0f), std::cbrt(2.0), 1e-4);
    // The largest joined drop holds some four drops of size 1; its water stays inside the fixed-point sums of a cluster of twenty.
    RR_CHECK(FxDropVolume(kFxSizeMost) > 4.0f * FxDropVolume(1.0f) && FxDropVolume(kFxSizeMost) < 5.0f * FxDropVolume(1.0f));
    RR_CHECK(20.0 * FxDropVolume(kFxSizeMost) * kFxVolumeFixed < 4294967295.0);
    RR_CHECK(20.0 * 0.03 * FxDropVolume(kFxSizeMost) * kFxOffsetFixed < 2147483647.0);
    // Runs: 1 at the mean size of birth, more than twice as fast at the largest.
    RR_CHECK_NEAR(FxSizeSpeed(0.5f), 1.0, 1e-6);
    RR_CHECK(FxSizeSpeed(kFxSizeMost) > 2.0f && FxSizeSpeed(0.0f) > 0.5f);
}

RR_TEST(Fxw_ADropsShapeAtRest) {
    // The axis and the elongation packed in one float come back (the axis to a thousandth of a turn).
    const float a = 0.7f;
    const float packed = FxPackShape(float2(std::cos(a), std::sin(a)), 0.4f);
    RR_CHECK_NEAR(FxShapeElongation(packed), 0.4, 1e-3);
    const float2 axis = FxShapeAxis(packed);
    RR_CHECK(std::fabs(axis.x * std::cos(a) + axis.y * std::sin(a)) > 0.9999f);
    // An axis has no head: the opposite axis is the same shape.
    const float2 q1 = FxShapeDoubled(float2(0.0f, 1.0f), 0.3f), q2 = FxShapeDoubled(float2(0.0f, -1.0f), 0.3f);
    RR_CHECK_NEAR(q1.x, q2.x, 1e-6);
    RR_CHECK_NEAR(q1.y, q2.y, 1e-6);
    RR_CHECK_NEAR(FxShapeElongation(FxPackDoubled(q1)), 0.3, 1e-3);
    RR_CHECK_NEAR(FxPackDoubled(float2(0.0f, 0.0f)), 0.0, 1e-6);
    // Drawn longer under more force and the larger it is, never more than 0.7; a small drop on upright glass barely.
    RR_CHECK(FxRestElongation(1.0f, 1.0f) > 0.2f && FxRestElongation(1.0f, 1.0f) < 0.3f);
    RR_CHECK(FxRestElongation(1.0f, 0.1f) < 0.08f);
    RR_CHECK_NEAR(FxRestElongation(20.0f, 2.0f), 0.7, 1e-6);
    RR_CHECK_NEAR(FxRestElongation(0.0f, 1.0f), 0.0, 1e-6);
    // A thin sheet dries twice as fast in 40 m/s of air; at 90 km/h (some 22 m/s over the glass) about one and a half times.
    RR_CHECK_NEAR(FxDryByAir(0.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(FxDryByAir(40.0f), 2.0, 1e-6);
    RR_CHECK(FxDryByAir(22.0f) > 1.5f && FxDryByAir(22.0f) < 1.6f);
}

RR_TEST(Fxw_TheReturningBladeTakesADropRunningUpTheGlass) {
    // The user's ATS drive (2026-11-16): "na volta ela nao empurra a agua ... na ida funciona normal". At speed the air drives the
    // drops UP the glass; the blade on its way back down meets them. Atlas units a second, y down the glass.
    const float dt = 1.0f / 90.0f;
    const float2 runningUp(0.0f, -0.3f);                        // 45 cm/s up the glass
    const float2 counted = float2(0.0f, 1.2f) * kFxBladeShare;  // the blade going down at 1.8 m/s (mid-blade, speed 2)
    const float2 target = counted * FxPushShare(0.0f);          // the least share of it
    // First contact: the drop takes the blade's push outright ...
    const float2 v = FxPushedVelocity(runningUp, target, dt, true);
    RR_CHECK_NEAR(v.x, target.x, 1e-6);
    RR_CHECK_NEAR(v.y, target.y, 1e-6);
    // ... so the frame after it is not taken for a drop the blade turned on, and it is pushed on with the blade.
    RR_CHECK(!FxBladeTurnedOnIt(1.0f, v, counted));
    const float2 next = FxPushedVelocity(v, target, dt, false);
    RR_CHECK(dot(next, counted) > 0.0f);
    // The rule before: eased from the way it ran, still pointed up the glass the frame after - taken for a turned blade, left behind.
    const float2 eased = FxPushedVelocity(runningUp, target, dt, false);
    RR_CHECK(FxBladeTurnedOnIt(1.0f, eased, counted));
    // At the stroke's end the blade does turn: a drop it pushed is not pushed back.
    RR_CHECK(FxBladeTurnedOnIt(1.0f, next, -counted));
    RR_CHECK(FxBladeTurnedOnIt(0.5f, next, -counted));
    // A drop the blade has not pushed is pushed whatever its way.
    RR_CHECK(!FxBladeTurnedOnIt(0.0f, runningUp, counted));
}
