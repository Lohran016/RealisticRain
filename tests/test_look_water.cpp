#include "test_framework.h"

// The water's material after the user's reference for the rain's look (shaders/common/look_water.hlsli; the design notes
// 5.0, stage N1): the numbers of the study of that reference (the design notes section 7), as targets - a drop is a
// mesa that shows to its contact line, flat water mirrors nothing and a steep rim half, a trail is opaque and nearly flat, the
// thick-water layer comes with a few percent of drops, thin water counts for a little more.

#include "common/look_water.hlsli"

#include <cmath>

using namespace rr;
using namespace rr::hlsl;

RR_TEST(LookWater_ADropIsAMesaThatShowsToItsContactLine) {
    // Our contact line on the reference's visible outline (0.7): flat from seven tenths of the radius inward, 0.6 at the line,
    // nothing past it.
    RR_CHECK_NEAR(LookMesaHeight(1.0f, 1.0f, 0.7f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookMesaHeight(0.3f, 1.0f, 0.7f), 1.0f, 1e-6f);  // three tenths in: on the flat
    RR_CHECK_NEAR(LookMesaHeight(0.15f, 1.0f, 0.7f), 0.81f, 1e-5f); // on the fall
    RR_CHECK_NEAR(LookMesaHeight(0.0f, 1.0f, 0.7f), 0.6f, 1e-6f);  // the contact line
    RR_CHECK_NEAR(LookMesaHeight(0.0f, 0.5f, 0.7f), 0.3f, 1e-6f);  // ... half covered (its antialiasing)
    RR_CHECK_NEAR(LookMesaHeight(0.0f, 0.0f, 0.7f), 0.0f, 1e-6f);
    // The reference's own stamp (1): flat to half the radius, a straight fall, the floor of 0.2 over the footprint.
    RR_CHECK_NEAR(LookMesaHeight(0.5f, 1.0f, 1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookMesaHeight(0.25f, 1.0f, 1.0f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookMesaHeight(0.05f, 1.0f, 1.0f), kLookMesaFloor, 1e-6f);
    // It never falls as a point goes deeper into the drop.
    for (float outline : {0.5f, 0.7f, 1.0f}) {
        float last = 0.0f;
        for (int k = 0; k <= 100; ++k) {
            const float m = LookMesaHeight(0.01f * k, 1.0f, outline);
            RR_CHECK(m >= last - 1e-6f && m <= 1.0f);
            last = m;
        }
    }
    // What shows as a drop (light rain): a fifth of it at the contact line, all of it a tenth of the radius inside; with the
    // reference's stamp the same two at 0.7 and 0.625 of the radius, and the foot beyond shows nothing.
    const auto shows = [](float core, float outline, float rain) {
        const float mesa = LookMesaHeight(core, 1.0f, outline);
        const float amount = std::max(mesa, LookBody(mesa, rain));
        return LookAlpha(LookOnTrail(mesa, mesa), 0.0f, LookShownAll(LookShown(amount), 0.0f));
    };
    RR_CHECK_NEAR(shows(0.0f, 0.7f, 0.0f), 0.2f, 1e-5f);
    RR_CHECK_NEAR(shows(0.11f, 0.7f, 0.0f), 1.0f, 1e-5f);
    RR_CHECK_NEAR(shows(0.3f, 1.0f, 0.0f), 0.2f, 1e-5f);
    RR_CHECK_NEAR(shows(0.375f, 1.0f, 0.0f), 1.0f, 1e-3f);
    RR_CHECK_NEAR(shows(0.2f, 1.0f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(shows(0.05f, 1.0f, 1.0f), 0.0f, 1e-6f); // (the floor, in the heaviest rain too)
}

RR_TEST(LookWater_ADropNarrowerThanAPixelStillShows) {
    // What shows at one point of the glass: nothing under half, all of it from a whole one.
    RR_CHECK_NEAR(LookShown(0.5f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookShown(0.75f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookShown(1.0f), 1.0f, 1e-6f);
    // A pixel with a drop over two of its four points: half of it shows. The same rule taken once of the points' mean shows
    // nothing - the drop narrower than a pixel that the first build lost.
    const float points[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    float mean = 0.0f, shown = 0.0f;
    for (float a : points) {
        mean += 0.25f * a;
        shown += 0.25f * LookShown(a);
    }
    RR_CHECK_NEAR(shown, 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookShown(mean), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookShownAll(shown, 0.0f), 0.5f, 1e-6f);
    // The droplets far under a pixel - a running drop's, the mist's - count by their own share of the pixel where there is no
    // other water, and not at all under it.
    RR_CHECK_NEAR(LookSmall(0.0f, 0.3f, 0.0f), 0.3f, 1e-6f);
    RR_CHECK_NEAR(LookSmall(0.2f, 0.0f, 0.0f), 0.2f, 1e-6f);
    RR_CHECK_NEAR(LookSmall(0.2f, 0.3f, 0.0f), 0.44f, 1e-6f);
    RR_CHECK_NEAR(LookSmall(0.0f, 0.3f, 0.5f), 0.15f, 1e-6f);
    RR_CHECK_NEAR(LookSmall(1.0f, 1.0f, 1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookShownAll(0.0f, 0.3f), 0.3f, 1e-6f);
    RR_CHECK_NEAR(LookShownAll(0.5f, 0.3f), 0.65f, 1e-6f);
    RR_CHECK_NEAR(LookShownAll(1.0f, 0.3f), 1.0f, 1e-6f);
    // A drop narrower than the slope's reads leaves no lens there: none of it resolved under half the width those reads resolve,
    // all of it from that width on. A sheet (the map gives it a radius of 15 mm) is always resolved.
    RR_CHECK_NEAR(LookUnresolved(0.5f, 1.8f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookUnresolved(0.9f, 1.8f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookUnresolved(1.35f, 1.8f), 0.5f, 1e-5f);
    RR_CHECK_NEAR(LookUnresolved(1.8f, 1.8f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookUnresolved(15.0f, 1.8f), 0.0f, 1e-6f);
    // The shares of the water shown that have no lens of their own: the unresolved drops' (they show the outside far and wide)
    // and the droplets' (they show the scene right behind them) - all of it where only they show, none where a resolved drop
    // does, in proportion between.
    RR_CHECK_NEAR(LookUnresolvedShare(0.5f, 0.5f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookUnresolvedShare(0.25f, 0.5f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookUnresolvedShare(0.0f, 1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookUnresolvedShare(0.0f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookSmallShare(0.3f, 0.0f, LookShownAll(0.0f, 0.3f)), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookSmallShare(0.3f, 0.5f, LookShownAll(0.5f, 0.3f)), 0.15f / 0.65f, 1e-5f);
    RR_CHECK_NEAR(LookSmallShare(0.3f, 1.0f, 1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookSmallShare(0.0f, 0.0f, 0.0f), 0.0f, 1e-6f);
    // What the droplets show stays near the scene behind them: dimmed by a tenth, never the far-and-wide outside (the veil of
    // session e422).
    RR_CHECK(kLookSmallDim >= 0.85f && kLookSmallDim < 1.0f && kLookSmallLod <= 3.0f);
    // A trail's plateau by the size of the droplets the field holds there (mm): only a wide fresh trail shows as water.
    RR_CHECK_NEAR(LookTrail(0.5f, 0.6f), 0.3f, 1e-6f);
    RR_CHECK_NEAR(LookTrail(1.0f, 0.6f), 0.6f, 1e-6f);
    RR_CHECK_NEAR(LookTrail(2.0f, 0.6f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookShown(LookTrail(0.8f, 0.6f)), 0.0f, 1e-6f);
    RR_CHECK(LookShown(LookTrail(1.0f, 0.6f)) > 0.0f);
    // Thin water keeps `thin` of a mesa's height, water kLookThinMm deep and more all of it.
    RR_CHECK_NEAR(LookThin(0.0f, 0.45f), 0.45f, 1e-6f);
    RR_CHECK_NEAR(LookThin(kLookThinMm, 0.45f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookThin(0.5f, 0.45f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookThin(0.016f, 1.0f), 1.0f, 1e-6f);
}

RR_TEST(LookWater_BodyAndSlopeShareByTheMesasHeight) {
    RR_CHECK_NEAR(LookBody(0.45f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookBody(0.60f, 0.0f), 0.5f, 1e-3f);
    RR_CHECK_NEAR(LookBody(0.75f, 0.0f), 1.0f, 1e-3f);
    RR_CHECK_NEAR(LookBody(1.0f, 0.0f), 1.0f, 1e-6f);
    // The heaviest rain takes lower water for a body: 0.25 to 0.55.
    RR_CHECK_NEAR(LookBody(0.25f, 1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookBody(0.55f, 1.0f), 1.0f, 1e-3f);
    RR_CHECK_NEAR(LookBody(kLookMesaFloor, 1.0f), 0.0f, 1e-6f); // (the floor is never a body)
    // A film or a trail shows a tenth of its slope, a drop's body all of it.
    RR_CHECK_NEAR(LookSlopeShare(0.0f, 0.1f), 0.1f, 1e-6f);
    RR_CHECK_NEAR(LookSlopeShare(0.5f, 0.1f), 0.55f, 1e-6f);
    RR_CHECK_NEAR(LookSlopeShare(1.0f, 0.1f), 1.0f, 1e-6f);
}

RR_TEST(LookWater_TheMirrorGoesByTheTilt) {
    // On a trail (or a drop over its own): flat water mirrors nothing, water on edge half.
    RR_CHECK_NEAR(LookMirrorShare(1.0f, 1.0f, 0.2f, 0.5f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookMirrorShare(0.0f, 1.0f, 0.2f, 0.5f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookMirrorShare(0.5f, 1.0f, 0.2f, 0.5f), 0.0625f, 1e-6f); // the cube of the tilt
    // A drop's body over dry glass (one a blade has just pushed): a fifth where flat, seven tenths on edge.
    RR_CHECK_NEAR(LookMirrorShare(1.0f, 0.0f, 0.2f, 0.5f), 0.2f, 1e-6f);
    RR_CHECK_NEAR(LookMirrorShare(0.0f, 0.0f, 0.2f, 0.5f), 0.7f, 1e-6f);
    // On a trail: nothing of a drop (its mesa 0), a drop over its own trail, any water on a trail of a quarter and more.
    RR_CHECK_NEAR(LookOnTrail(0.0f, 0.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookOnTrail(1.0f, 1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookOnTrail(0.6f, 0.6f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookOnTrail(1.0f, 0.25f), 1.0f, 1e-6f);
    // ... and off it: a body (a quarter and more) with no trail under it.
    RR_CHECK_NEAR(LookOnTrail(1.0f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookOnTrail(0.25f, 0.0f), 0.0f, 1e-6f);
    // The opacity: a trail is opaque where it shows, such a pushed drop as opaque as it mirrors.
    RR_CHECK_NEAR(LookAlpha(1.0f, 0.0f, 1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookAlpha(1.0f, 0.0f, 0.5f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookAlpha(1.0f, 0.0f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookAlpha(0.0f, 0.2f, 1.0f), 0.2f, 1e-6f);
    RR_CHECK_NEAR(LookAlpha(0.0f, 0.7f, 1.0f), 0.7f, 1e-6f);
    // What a rim steeper than the picture can answer for lets through.
    RR_CHECK_NEAR(LookSteepDim(1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookSteepDim(0.4f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookSteepDim(0.3f), kLookSteepDim, 1e-6f);
    RR_CHECK_NEAR(LookSteepDim(0.0f), kLookSteepDim, 1e-6f);
    RR_CHECK(LookSteepDim(0.35f) < 1.0f && LookSteepDim(0.35f) > kLookSteepDim);
}

RR_TEST(LookWater_TheThickWaterLayerComesWithAFewPercentOfDrops) {
    // The heavy-rain scalar: 1.8 x the water's mean cover where that water is drops (a mean depth of tenths of a millimetre
    // where it lies) ...
    RR_CHECK_NEAR(LookHeavy(0.0f, 0.0f, 1.8f, 0.45f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookHeavy(0.1f, 0.1f * 0.3f, 1.8f, 0.45f), 0.18f, 1e-6f);
    RR_CHECK_NEAR(LookHeavy(0.7f, 0.7f * 0.3f, 1.8f, 0.45f), 1.0f, 1e-6f);
    // ... and less where it is thin: impact sheets 16 um deep over a fifth of the glass count 0.6 of their cover.
    RR_CHECK_NEAR(LookThin(0.016f, 0.45f), 0.45f + 0.55f * 0.016f / kLookThinMm, 1e-6f);
    RR_CHECK_NEAR(LookHeavy(0.2f, 0.2f * 0.016f, 1.8f, 0.45f), 1.8f * 0.2f * LookThin(0.016f, 0.45f), 1e-5f);
    RR_CHECK(LookHeavy(0.2f, 0.2f * 0.016f, 1.8f, 0.45f) < 0.6f * LookHeavy(0.2f, 0.2f * 0.3f, 1.8f, 0.45f) + 0.01f);
    // Only heavy rain brings the layer: none of the scalar up to a rain of 0.55, all of it from 0.85.
    RR_CHECK_NEAR(LookHeavyRain(0.5f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookHeavyRain(0.7f), 0.5f, 1e-5f);
    RR_CHECK_NEAR(LookHeavyRain(0.85f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookHeavyRain(1.0f), 1.0f, 1e-6f);
    // The layer on dry glass between the drops: none up to a scalar of 0.1 (drops over 5.6 % of the glass), six tenths from
    // 0.225 (12.5 %).
    RR_CHECK_NEAR(LookSoft(0.0f, 0.1f, 1.0f, 1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookSoft(0.0f, LookHeavy(0.056f, 0.056f * 0.3f, 1.8f, 0.45f), 1.0f, 1.0f), 0.0f, 0.01f);
    RR_CHECK_NEAR(LookSoft(0.0f, 0.225f, 1.0f, 1.0f), kLookSoftMost, 1e-5f);
    RR_CHECK_NEAR(LookSoft(0.0f, LookHeavy(0.125f, 0.125f * 0.3f, 1.8f, 0.45f), 1.0f, 1.0f), kLookSoftMost, 1e-5f);
    RR_CHECK_NEAR(LookSoft(0.0f, 1.0f, 1.0f, 1.0f), kLookSoftMost, 1e-6f);
    // Under water, and where the glass right here is not dry: a fifth less each. A test's gain of 0 takes the layer off.
    RR_CHECK_NEAR(LookSoft(1.0f, 1.0f, 1.0f, 1.0f), 0.4f, 1e-6f);
    RR_CHECK_NEAR(LookSoft(1.0f, 1.0f, 1.0f, 0.0f), 0.2f, 1e-6f);
    RR_CHECK_NEAR(LookSoft(0.0f, 1.0f, 0.0f, 1.0f), 0.0f, 1e-6f);
    // Dry: no drop within a few millimetres and no trail.
    RR_CHECK_NEAR(LookDry(0.0f, 0.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookDry(0.15f, 0.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookDry(0.25f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookDry(0.0f, 0.2f), 0.0f, 1e-6f);
    // The blur's bias (levels): two sharper on light glass, one softer under a full sheet, three where a drop stands on it.
    RR_CHECK_NEAR(LookBlurBias(0.0f, 0.0f), -2.0f, 1e-6f);
    RR_CHECK_NEAR(LookBlurBias(0.0f, 1.0f), -2.0f, 1e-6f);
    RR_CHECK_NEAR(LookBlurBias(1.0f, 0.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookBlurBias(1.0f, 1.0f), 3.0f, 1e-6f);
}

RR_TEST(LookWater_TheMicroDropletsKeepToDryGlassAndToAHeavySheet) {
    // The field's mist on dry glass: nine tenths of the cells at a cover of 0.55 and more, in proportion below.
    RR_CHECK_NEAR(LookMicroDensity(0.55f, 0.0f, 0.0f, 0.0f, 0.0f), 0.9f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(1.0f, 0.0f, 0.0f, 0.0f, 0.0f), 0.9f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(0.11f, 0.0f, 0.0f, 0.0f, 0.0f), 0.18f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(0.0f, 0.0f, 0.0f, 0.0f, 0.0f), 0.0f, 1e-6f);
    // None by a drop (the mesas' mean within a few millimetres from 0.4), by a trail, or on water.
    RR_CHECK_NEAR(LookMicroDensity(0.55f, 0.0f, 0.4f, 0.0f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(0.55f, 0.0f, 0.3f, 0.0f, 0.0f), 0.9f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(0.55f, 0.45f, 0.0f, 0.45f, 0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(0.55f, 0.0f, 0.0f, 1.0f, 0.0f), 0.0f, 1e-6f);
    // Under a heavy sheet: everywhere, from a scalar of a half on, whatever the mist.
    RR_CHECK_NEAR(LookMicroDensity(0.0f, 0.0f, 1.0f, 1.0f, 0.5f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookMicroDensity(0.0f, 0.0f, 1.0f, 1.0f, 0.75f), 0.575f, 1e-6f);
    RR_CHECK(LookMicroDensity(0.0f, 0.0f, 1.0f, 1.0f, 1.0f) >= 1.0f);
    // The pixel's cover: the micro droplets only where there is no other water.
    RR_CHECK_NEAR(LookCover(0.5f, 0.0f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookCover(0.5f, 1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookCover(0.0f, 0.3f), 0.3f, 1e-6f);
}

RR_TEST(LookWater_ADropAnswersTheLampsAtNightAndNotTheSkyByDay) {
    // What counts as a lamp, by the frame's mean luminance: from 0.45 at night (0.005), nothing by day (0.15: the threshold is
    // the picture's white), in between at dusk.
    RR_CHECK_NEAR(LookLampFrom(0.005f), 0.45f, 1e-6f);
    RR_CHECK_NEAR(LookLampFrom(0.03f), 0.45f, 1e-6f);
    RR_CHECK_NEAR(LookLampFrom(0.08f), 0.64f, 1e-6f);
    RR_CHECK_NEAR(LookLampFrom(0.15f), 1.0f, 1e-6f);
    // At night: a clipped lamp, a sodium lamp and a tail light (their brightest channel at the white) take the whole gain; the
    // road under the headlights (0.3) and a dim sign (0.45) none.
    RR_CHECK_NEAR(LookLampBoost(1.0f, 0.005f), kLookLampGain, 1e-3f);
    RR_CHECK_NEAR(LookLampBoost(0.75f, 0.005f), kLookLampGain, 1e-3f);
    RR_CHECK_NEAR(LookLampBoost(0.6f, 0.005f), 0.5f * kLookLampGain, 1e-2f);
    RR_CHECK_NEAR(LookLampBoost(0.45f, 0.005f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookLampBoost(0.3f, 0.005f), 0.0f, 1e-6f);
    // By day nothing is a lamp: the sky at the picture's white would make every drop a white dot.
    RR_CHECK_NEAR(LookLampBoost(1.0f, 0.15f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookLampBoost(1.0f, 0.3f), 0.0f, 1e-6f);
    // A lamp of 80 pixels gathered over the patch a small drop's lens sees (a quarter of a 1080p picture's height across) still
    // adds a visible share of its colour: 0.2 to 1 of the picture's white.
    const float gathered = 80.0f * kLookLampGain / (270.0f * 270.0f);
    RR_CHECK(gathered > 0.2f && gathered < 1.0f);
    // A rim adds what it gathers by its tilt: none on a flat middle, all from a quarter of the full tilt.
    RR_CHECK_NEAR(LookSparkShare(0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookSparkShare(0.125f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookSparkShare(0.25f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookSparkShare(1.0f), 1.0f, 1e-6f);
}

RR_TEST(LookWater_ALampIsSmallKeepsItsColourAndTheMistTakesAQuarter) {
    // Small against its surroundings: a lamp over a dark patch counts whole, a pixel of a pale sky (as bright as all around it)
    // not at all, a bright sign that fills most of its patch in part.
    RR_CHECK_NEAR(LookLampSmall(1.0f, 0.05f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookLampSmall(0.8f, 0.7f), 0.0f, 1e-6f);
    RR_CHECK(LookLampSmall(1.0f, 0.6f) > 0.2f && LookLampSmall(1.0f, 0.6f) < 0.6f);
    // A clipped core (every channel near the white) takes its halo's hue; a coloured pixel keeps its own.
    RR_CHECK_NEAR(LookLampClipped(1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookLampClipped(0.5f), 0.0f, 1e-6f);
    // The tone scale keeps a spark's colour and holds its brightest channel under the white: orange (7, 3.9, 1.05) stays orange.
    const float scale = LookSparkToneScale(7.0f);
    RR_CHECK(7.0f * scale < 1.0f && 7.0f * scale > 0.99f);
    RR_CHECK_NEAR((3.9f * scale) / (7.0f * scale), 3.9f / 7.0f, 1e-6f);
    RR_CHECK_NEAR(LookSparkToneScale(0.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(0.1f * LookSparkToneScale(0.1f), 0.0952f, 1e-3f); // (faint sparks pass nearly as they are)
    // The mist takes a quarter of the small drops' sparks.
    RR_CHECK_NEAR(LookSmallSparkShare(0.0f, 1.0f, 0.25f), 0.25f, 1e-6f);
    RR_CHECK_NEAR(LookSmallSparkShare(0.5f, 0.4f, 0.25f), 0.6f, 1e-6f);
    RR_CHECK_NEAR(LookSmallSparkShare(1.0f, 1.0f, 0.25f), 1.0f, 1e-6f);
}

RR_TEST(LookWater_DarkBeadsByNightRipplesByTheirFoldAndACleanFan) {
    // Night: all at a frame luminance of 0.05, none by day (0.15), a fifth in overcast rain (0.09).
    RR_CHECK_NEAR(LookDusk(0.15f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookDusk(0.09f), 0.2f, 1e-5f);
    RR_CHECK_NEAR(LookDusk(0.075f), 0.5f, 1e-5f);
    RR_CHECK_NEAR(LookDusk(0.02f), 1.0f, 1e-6f);
    // A steep rim shows the cabin's dark - all of its share by night, kLookDayDark of it by day (a drop must show against the
    // sky, a wall, the road: by its bent view alone it vanished there) -, a flat middle none.
    RR_CHECK_NEAR(LookRimDark(0.2f, 1.0f, 0.8f), 0.8f, 1e-6f);
    RR_CHECK_NEAR(LookRimDark(1.0f, 1.0f, 0.8f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookRimDark(0.2f, 0.0f, 0.8f), 0.8f * kLookDayDark, 1e-6f);
    RR_CHECK_NEAR(LookRimDark(1.0f, 0.0f, 0.8f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookLensRing(1.0f, 0.45f), 0.45f, 1e-6f);
    RR_CHECK_NEAR(LookLensRing(0.0f, 0.45f), 0.45f * kLookDayDark, 1e-6f);
    // A drop without a lens of its own on an even sky of 0.8: its wide read is the sky too (x 0.95 x 0.85 = 0.646); with the
    // cabin's dark (0.027) it stands at 0.46 by day - 0.57 of the sky, where 0.81 could hardly be seen.
    const float skyDrop = 0.8f * 0.95f * kLookWideDim;
    const float seen = skyDrop + (0.027f - skyDrop) * LookLensRing(0.0f, 0.45f);
    RR_CHECK(seen / 0.8f < 0.62f && seen / 0.8f > 0.5f);
    RR_CHECK(LookSmallDark(0.0f) > 0.2f && LookSmallDark(1.0f) <= 0.4f + 1e-6f);
    // The ripples' gain gives the fold asked for at the reference curvature, on any picture: 1.5 px a pixel at 1080p on a truck's
    // windshield (1.28 mm a pixel, a bend of 0.46 of the picture) - a gain of 0.0442 - and the same fold at 4K.
    const float gain = LookReliefGain(1.5f, 1.28f, 0.46f, 1920.0f);
    RR_CHECK_NEAR(gain, 0.0442f, 2e-4f);
    RR_CHECK_NEAR(LookReliefFold(kLookReliefCurvRef, gain, 1.28f, 0.46f, 1920.0f), 1.5f, 1e-4f);
    const float gain4k = LookReliefGain(1.5f, 0.64f, 0.46f, 3840.0f);
    RR_CHECK_NEAR(LookReliefFold(kLookReliefCurvRef, gain4k, 0.64f, 0.46f, 3840.0f), 1.5f, 1e-4f);
    RR_CHECK_NEAR(LookReliefGain(0.0f, 1.28f, 0.46f, 1920.0f), 0.0f, 1e-9f);
    // With the ripples drawn the heavy-rain blur keeps a quarter of its scalar: -1.8125 and -1.6875 levels where it was +1 and +3.
    RR_CHECK_NEAR(LookBlurBiasRelief(1.0f, 0.0f, 1.0f), -1.8125f, 1e-5f);
    RR_CHECK_NEAR(LookBlurBiasRelief(1.0f, 1.0f, 1.0f), -1.6875f, 1e-5f);
    RR_CHECK_NEAR(LookBlurBiasRelief(1.0f, 0.0f, 0.0f), 1.0f, 1e-6f);
    // Behind a blade: no thick water right after the pass, all of it once the water has joined again; the rule off: always.
    RR_CHECK_NEAR(LookWipeGate(0.0f, 1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookWipeGate(0.5f, 1.0f), 0.5f, 1e-6f);
    RR_CHECK_NEAR(LookWipeGate(1.0f, 1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookWipeGate(0.0f, 0.0f), 1.0f, 1e-6f);
    // A mirrored direction inside the picture shows the picture; a quarter of the picture past its edge, the mean light.
    RR_CHECK_NEAR(LookMirrorOffPicture(0.5f, 0.5f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookMirrorOffPicture(0.98f, 0.5f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookMirrorOffPicture(1.105f, 0.5f), 0.5f, 1e-4f);
    RR_CHECK_NEAR(LookMirrorOffPicture(0.5f, -0.3f), 1.0f, 1e-6f);
}

RR_TEST(LookWater_ThinWaterCountsForALittleMore) {
    RR_CHECK_NEAR(LookAlphaCurve(0.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookAlphaCurve(1.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(LookAlphaCurve(0.2f), 0.276f, 1e-3f);
    RR_CHECK_NEAR(LookAlphaCurve(0.5f), 0.707f, 1e-3f);
    RR_CHECK_NEAR(LookAlphaCurve(-1.0f), 0.0f, 1e-6f);
    RR_CHECK_NEAR(LookAlphaCurve(2.0f), 1.0f, 1e-6f);
    float last = 0.0f;
    for (int k = 1; k <= 100; ++k) {
        const float a = LookAlphaCurve(0.01f * k);
        RR_CHECK(a > last && a >= 0.01f * k - 1e-6f); // rising, and never under the opacity given
        last = a;
    }
}
