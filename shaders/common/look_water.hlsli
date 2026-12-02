#ifndef RR_LOOK_WATER_HLSLI
#define RR_LOOK_WATER_HLSLI
// The water's material after the user's reference for the rain's look (the user's reference look; the design notes
// section 7, the design notes 5.0, stage N1): the rules that turn a pane's water - ONE height of 0..1 for drops, trails
// and film alike - into what a pixel shows. Written from the study of that reference's numbers, in our own code.
//
// The composite's LookWater (shaders/composite.hlsl) reads the maps and the scene and applies these; they stand here so that the
// unit tests hold them (tests/test_look_water.cpp). Compiled by fxc for the composite and by the C++ compiler for the tests.
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kLookMesaFloor = 0.2f;  // the mesa's floor over a drop's whole footprint
RR_CONST float kLookBodyFrom = 0.45f;  // the mesa height from which water counts as a drop's body ...
RR_CONST float kLookBodyGain = 3.333f; // ... all of it 0.3 above
RR_CONST float kLookBodyRain = 0.2f;   // the heaviest rain lowers both by this
RR_CONST float kLookSoftMost = 0.6f;   // the thick-water layer's opacity on glass between the drops ...
RR_CONST float kLookSoftOnWater = 0.2f; // ... less this under water, and less this again where the glass around is not dry
RR_CONST float kLookSteepFrom = 0.6f;  // 1 - nz from which the picture can no longer answer for what a rim shows ...
RR_CONST float kLookSteepFull = 0.7f;  // ... and from here it shows it dimmed
RR_CONST float kLookSteepDim = 0.7f;
RR_CONST float kLookThinMm = 0.06f;    // water under this mean depth is thin water - an impact's sheet -, not a drop's body
RR_CONST float kLookWideDim = 0.85f;   // what a lens the picture cannot resolve lets through of the outside it gathers

// A drop's height in the surface, 0..1, from how deep into its body a point lies (`core`: 1 at its middle, 0 at its contact line;
// times its `cover`, the contact line's antialiasing). The reference stamps a drop as a mesa over the whole of its quad - flat to
// half the radius, a straight fall to nothing at the radius, a floor of kLookMesaFloor - and what shows of it as a drop ends where
// that mesa passes 0.6 to 0.75, at seven tenths of the radius: the rest is a foot that only shapes the slope. Our drops end at
// their contact line, which the simulation moves, merges and wipes by: `outline` (0.7) lays that line on the reference's visible
// outline - the mesa stands 0.6 there and is flat from seven tenths of the drop's radius inward. With `outline` 1 the contact
// line is the quad's edge, and every drop shows three tenths smaller than it is simulated.
RR_FN float LookMesaHeight(float core, float cover, float outline) {
    float c = saturate(cover);
    return max(saturate((2.0f - 2.0f * outline) * c + 2.0f * outline * core), kLookMesaFloor * c);
}

// What thin water keeps of a mesa's height (`thin` .. 1): the sheet a hard impact leaves is water tens of micrometres deep over a
// centimetre - a mesa as high as a drop's drew each one as an outlined blob (bench, 2026-11-15) -, a drop's body is tenths of a
// millimetre. `depthMm`: the water's mean depth where the mesa is read.
RR_FN float LookThin(float depthMm, float thin) { return lerp(thin, 1.0f, saturate(depthMm / kLookThinMm)); }

// A trail's plateau, 0..1, from what the field holds where a drop ran (the size of the droplets it left, mm - it shrinks as the
// glass dries, in patches): `gain` times it. The reference keeps a trail as water of its own for seconds, and few of its drops
// run at a time; ours run by the dozen, and every trail drawn as a plateau made a bar code of the pane (bench, 2026-11-15) - so
// the gain is low (only the widest fresh trails show as water) and the rest shows as the droplets it is (LookSmall).
RR_FN float LookTrail(float trail, float gain) { return saturate(trail * gain); }

// How little of its lens the picture resolves of a drop of contact radius `radiusMm` (1 none of it, 0 all), where the slope's
// reads resolve one of `resolveMm` and more: a drop under half of that. The slope comes from a level of the height map a few
// pixels wide; a drop narrower than it leaves next to nothing there, and by the slope alone it showed the glass behind it
// unbent - a drop one could not see (bench, 2026-11-15). What it shows instead: LookLensless.
RR_FN float LookUnresolved(float radiusMm, float resolveMm) {
    return 1.0f - saturate((radiusMm - 0.5f * resolveMm) / max(0.5f * resolveMm, 1e-6f));
}

// How much of a drop's body water of mesa height `mesa` is (0..1), in rain of 0..1: none under 0.45, all of it from 0.75; the
// heaviest rain takes lower water for a body (0.25 to 0.55).
RR_FN float LookBody(float mesa, float rain) { return saturate((mesa + kLookBodyRain * rain - kLookBodyFrom) * kLookBodyGain); }

// The share of its slope the surface shows: `filmShare` (a tenth) on a film or a trail, all of it on a drop's body.
RR_FN float LookSlopeShare(float body, float filmShare) { return filmShare + (1.0f - filmShare) * body; }

// 1 where the water is a trail or lies on one, 0 on a drop's body over dry glass. `surface`: the trail's plateau there, or the
// drop's own mesa where it has laid its trail under itself (every drop but one a blade has just pushed).
RR_FN float LookOnTrail(float mesa, float surface) { return saturate(1.0f - 4.0f * mesa * saturate(1.0f - 4.0f * surface)); }

// The mirror's share of what the water shows, by its tilt and not by the view's angle (`nz`: the normal's part along the glass's
// own, 1 flat, 0 on edge): `byTilt` times (1 - nz)^3, plus `base` on a drop's body over dry glass.
RR_FN float LookMirrorShare(float nz, float onTrail, float base, float byTilt) {
    float t = 1.0f - nz;
    return saturate(base + byTilt * t * t * t - base * onTrail);
}

// How much of the pixel is water (0..1): `amount` of drop, trail or film, and the micro droplets where there is none of those.
RR_FN float LookCover(float microCover, float amount) { return microCover * (1.0f - amount) + amount; }

// What shows of water of that amount at ONE point of the glass: an outline that is crisp - nothing under half, all of it from a
// whole one. The reference reads its water map a texel a pixel; a pixel of ours spans several points of the map, and this rule is
// taken at each of them and the results averaged (LookShownAll) - taken once of their mean, every drop narrower than a pixel
// fell under the half and was gone (bench, 2026-11-15).
RR_FN float LookShown(float amount) { return saturate(2.0f * amount - 1.0f); }

// The share of the pixel under droplets far smaller than it, on glass with no other water (`amount`, the mean over the pixel's
// points): those a running drop left behind (`leftCover`) and the rain's mist (`microCover`), each by its own share.
RR_FN float LookSmall(float leftCover, float microCover, float amount) {
    float l = saturate(leftCover);
    return saturate(l + saturate(microCover) * (1.0f - l)) * (1.0f - saturate(amount));
}

// All the water that shows in the pixel: `shown`, the mean of LookShown over its points, and those droplets beside it.
RR_FN float LookShownAll(float shown, float small) { return saturate(shown + saturate(small) * (1.0f - saturate(shown))); }

// ... and the two shares of that water whose lens the picture cannot resolve.
// The drops narrower than the slope's reads (`unresolved`: the mean over the pixel's points of what shows there times
// LookUnresolved): each is a lens all the same, and shows what such a lens shows on the whole - the outside around it, far and
// wide, dimmed (kLookWideDim).
RR_FN float LookUnresolvedShare(float unresolved, float shownAll) { return shownAll > 1e-4f ? saturate(saturate(unresolved) / shownAll) : 0.0f; }
// The droplets (LookSmall): a quarter of the glass can lie under them, so what they show stays the scene right behind them -
// softened and a little darker (kLookSmallDim) -, as the look until 2026-11-15 draws its micro droplets (a read a few radii
// away). A far-and-wide average over that much of the glass would be the veil the user rejected as "condensation on the outside"
// on 2026-11-13. (A choice by that rule, not by a measured fault: the pale pane of session e422 that I first took for such a
// veil was a lightning flash in the game - the user's catch; every other pair of that session has the same brightness in both
// looks.)
RR_CONST float kLookSmallDim = 0.9f;
RR_CONST float kLookSmallLod = 2.5f;
RR_FN float LookSmallShare(float small, float shown, float shownAll) {
    return shownAll > 1e-4f ? saturate(saturate(small) * (1.0f - saturate(shown)) / shownAll) : 0.0f;
}

// The water's opacity before the thick-water layer: whole on a trail (it shows the scene through itself), the mirror's share on
// a body over dry glass; times what shows of it (LookShownAll).
RR_FN float LookAlpha(float onTrail, float mirror, float shownAll) { return max(onTrail, mirror) * saturate(shownAll); }

// The heavy-rain scalar, 0..1: `gain` times the water's mean cover over a hand's width (the reference holds 1.5 x the mean of its
// mesas over a few centimetres, which is 1.8 x the cover of what shows of them, and builds it up over time; here it is this
// frame's, over a wider patch). `depthMm`: the water's mean depth over the same patch - thin water (impact sheets) counts `thin`
// of its cover.
// (The first build added the rain's film, from 20 um: the film stands on the glass in any steady rain and is drained in stripes
// by every trail, and the whole pane read as ribbed frosted glass within 15 s of moderate rain - bench, 2026-11-15.)
RR_FN float LookHeavy(float coverWide, float depthMm, float gain, float thin) {
    float c = saturate(coverWide);
    return saturate(gain * c * LookThin(depthMm / max(c, 1e-3f), thin));
}
// ... and only in heavy rain (`rain` 0..1): none up to 0.55, all of it from 0.85. At 90 km/h in moderate rain the impacts' sheets
// alone cover enough of the glass to bring the layer on, in patches a hand wide: a pale blotch here and there (bench, 2026-11-15).
RR_FN float LookHeavyRain(float rain) { return smoothstep(0.55f, 0.85f, rain); }

// How dry the glass right here is (0..1): no drop within a few millimetres (`mesaAround`, the mesas' mean there) and no trail.
RR_FN float LookDry(float mesaAround, float surface) { return saturate(2.5f - 10.0f * mesaAround) * saturate(1.0f - 5.0f * surface); }

// The thick-water layer's opacity: where drops stand close (the heavy-rain scalar from 0.1, whole at 0.225) the view behind the
// glass goes soft - six tenths between the drops, four under water -, less where the glass right here is under a drop or a trail.
RR_FN float LookSoft(float cover, float heavy, float gain, float dry) {
    return saturate((kLookSoftMost - kLookSoftOnWater * cover) * saturate(8.0f * heavy - 0.8f) * gain - kLookSoftOnWater * (1.0f - dry));
}

// The share of the micro droplets' cells that hold one: what the field's mist asks for where the glass around is dry (no drop
// within a few millimetres, no trail) and this point is no water, and nearly all of them under a heavy sheet.
RR_FN float LookMicroDensity(float micro, float trailPlateau, float mesaAround, float surface, float heavy) {
    float dryAround = saturate(4.0f - 10.0f * max(0.9f * trailPlateau, mesaAround));
    return max(saturate(micro / 0.55f) * 0.9f * dryAround * saturate(1.0f - surface), 1.15f * saturate(2.0f * heavy - 1.0f));
}

// The levels of blur added to what the water shows through: two levels sharper than the bend's own change asks for on light
// glass, one softer under a full sheet and three where a drop stands on it.
RR_FN float LookBlurBias(float heavy, float mesa) { return heavy * heavy * (3.0f + 2.0f * mesa) - 2.0f; }

// What a rim steeper than the picture can answer for lets through (1 .. kLookSteepDim).
RR_FN float LookSteepDim(float nz) { return lerp(1.0f, kLookSteepDim, smoothstep(kLookSteepFrom, kLookSteepFull, 1.0f - nz)); }

// ---- the drops' answer to the lights (the reference video, a night drive: every drop is a spark in the colour of the lamp it
// catches, and next to nothing where no light is around; the session's notes,.
// The game gives no list of lights and its picture ends at white: a lamp is a few pixels of 1.0, and averaged over the wide patch
// of scene a drop's rim gathers it is a hundredth of that - nothing. A lamp in the world is hundreds of times brighter than the
// white of the picture, and that is why a real drop shows it as a spark. So the picture's lights are taken out of it once a frame
// into a map of their own with that missing brightness put back (LookLampBoost), mipped like the scene, and a drop adds what it
// gathers of THAT map (shaders/composite.hlsl PSLights, LookWater).
RR_CONST float kLookLampGain = 400.0f; // what a clipped lamp is taken to be, in whites of the picture
RR_CONST float kLookLampBand = 0.3f;   // a pixel is a lamp from its threshold to this much above it

// The brightest channel from which a pixel counts as a light, by the frame's mean luminance: 0.45 at night (a sodium lamp, a
// tail light and a lit sign pass, the road under the headlights does not), rising with the daylight to 1 - by day nothing is a
// lamp, or the whole sky would be one and every drop a white dot.
RR_FN float LookLampFrom(float frameLuma) { return clamp(8.0f * frameLuma, 0.45f, 1.0f); }

// What a pixel of the picture is multiplied by in the lights' map: none under that threshold, kLookLampGain a band above it.
RR_FN float LookLampBoost(float peak, float frameLuma) {
    float from = LookLampFrom(frameLuma);
    return kLookLampGain * smoothstep(from, from + kLookLampBand, peak);
}

// How much of the lights it gathers a point of the water adds: a rim by its tilt (a flat middle looks straight through and
// adds nothing - the lamp behind it shows as it is), all of it from a quarter of the full tilt on.
RR_FN float LookSparkShare(float tiltLen) { return saturate(4.0f * tiltLen); }

// A lamp is a SMALL bright thing: how much brighter a pixel's brightest channel is than the mean of the patch around it (some
// sixteen pixels). A pale sky at dusk passes the frame's threshold too, and without this every rim under it turned white.
RR_CONST float kLookLampLocalFrom = 0.25f;
RR_CONST float kLookLampLocalFull = 0.6f;
RR_FN float LookLampSmall(float peak, float meanLuma) {
    return smoothstep(kLookLampLocalFrom, kLookLampLocalFull, 1.0f - meanLuma / max(peak, 1e-3f));
}
// A lamp's core is clipped to the picture's white whatever its colour; its halo keeps the hue. How clipped a pixel is, by its
// lowest channel: the core then takes the hue of the patch around it.
RR_FN float LookLampClipped(float minChannel) { return smoothstep(0.85f, 0.98f, minChannel); }
// The sparks are many times the picture's white and an 8-bit picture clips each channel on its own: an orange spark of
// (7, 3.9, 1) came out white. Scaled by this (of their brightest channel) they keep their colour and stay under the white.
RR_FN float LookSparkToneScale(float peak) { return peak > 1e-5f ? (1.0f - exp(-peak)) / peak : 1.0f; }
// The mist's droplets take only `mist` of the sparks the small drops take: over a quarter of the glass, all of it would be a
// glow around every lamp - a veil again.
RR_FN float LookSmallSparkShare(float wideShare, float smallShare, float mist) { return saturate(wideShare + mist * smallShare); }

// ---- dark beads against a bright background (the reference's side window in the tunnel: small round DARK beads on the lit wall).
// By night and in a tunnel the cabin is dark, and what a steep rim and a drop without a lens of its own turn toward the eye is
// mostly that dark. How much it is night: all at a frame luminance of 0.05 and under, none from 0.10 (daylight 0.15, overcast
// rain 0.09).
RR_FN float LookDusk(float frameLuma) { return saturate((0.10f - frameLuma) / 0.05f); }
// By day the dark is there too, a little less (kLookDayDark of the night's): a drop that showed only the bent scene vanished
// wherever the scene behind it was even - the sky, a wall, the road - and looking that way the rain seemed to have stopped (the
// user driving with the new look, 2026-11-16: "dependendo do ângulo que eu olho a chuva para"). A drop must show whatever lies
// behind it: its rim is dark, by total reflection, in any light.
RR_CONST float kLookDayDark = 0.65f;
RR_FN float LookDarkShare(float dusk) { return lerp(kLookDayDark, 1.0f, saturate(dusk)); }
// The share of the cabin's dark a rim shows: by its steepness (from 0.45 of the full tilt's turn, all at 0.8), by the light.
RR_FN float LookRimDark(float nz, float dusk, float amount) { return LookDarkShare(dusk) * amount * smoothstep(0.45f, 0.8f, 1.0f - nz); }
// ... and a drop without a lens of its own.
RR_FN float LookLensRing(float dusk, float amount) { return saturate(LookDarkShare(dusk) * amount); }
// ... and a droplet of the mist or of a trail: far under a pixel, it is its dark rim more than anything (kLookSmallDark of the
// cabin's dark, by the same light).
RR_CONST float kLookSmallDark = 0.4f;
RR_FN float LookSmallDark(float dusk) { return kLookSmallDark * LookDarkShare(dusk); }

// ---- thick water as ripples (the reference's unswept corner: wavy bands that bend the lights, the scene sharp inside each).
// The relief's slope is turned into the surface's tilt by a gain that makes its FOLD - how many pixels of picture the bend
// changes by across one pixel - `foldPx` where the ripples curve as they do on the whole (kLookReliefCurvRef): the same look at
// any size of picture and on glass seen at any angle. A plain gain of 2 folded the picture 140 pixels a pixel: noise.
RR_CONST float kLookReliefCurvRef = 0.03f; // 1/mm
RR_FN float LookReliefGain(float foldPx, float mmPerPx, float scale, float screenPx) {
    return foldPx / max(kLookReliefCurvRef * mmPerPx * scale * screenPx, 1e-6f);
}
RR_FN float LookReliefFold(float curv, float gain, float mmPerPx, float scale, float screenPx) { return curv * gain * mmPerPx * scale * screenPx; }
// With the ripples drawn, the heavy-rain scalar gives them the blur it added to every read: a quarter of it stays.
RR_FN float LookBlurBiasRelief(float heavy, float mesa, float reliefOn) { return LookBlurBias(heavy * (1.0f - 0.75f * saturate(reliefOn)), mesa); }
// Behind a blade the thick water is gone and comes back as the glass fills: `joined` 0 right after a pass, 1 once the water has
// joined again (the composite's sheetJoined), `gate` how much of that rule applies.
RR_FN float LookWipeGate(float joined, float gate) { return lerp(1.0f, saturate(joined), saturate(gate)); }
// How far off the picture a mirrored direction lands (0 inside, 1 a quarter of the picture past its edge): there the mirror shows
// the outside's mean light, not the picture's edge column (on a door window every drop mirrored that one column).
RR_FN float LookMirrorOffPicture(float atX, float atY) { return saturate((max(abs(atX - 0.5f), abs(atY - 0.5f)) - 0.48f) / 0.25f); }

// The final opacity's curve: thin water counts for a little more (0.2 gives 0.28, 0.5 gives 0.71), none and all stay.
RR_FN float LookAlphaCurve(float alpha) {
    float a = saturate(alpha);
    return pow(a, 1.0001f - a);
}

RR_NAMESPACE_END

#endif
