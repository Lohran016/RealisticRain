#ifndef RR_FXW_RULES_HLSLI
#define RR_FXW_RULES_HLSLI
// The rules of the "reference" water (Config::waterLook = Reference): the user's reference for windscreen rain,
// built in our own code - its drops as particles that stick, let go, steer by the water already
// on the glass and lose their water along their path; its water map (drops stamped anew every frame, a trail that stays and
// dries in patches); its thick-water scalar; its glass material. The user, 2026-11-16: "faça um rebuild exato da
// referência, que funcione da exata mesma forma, mesmo visual". The behaviour is written down in the study's notes
// the design notes) and these functions are written
// from those notes. What the reference sets from its CPU side is not known and is fitted on the bench: marked "fitted".
//
// Lengths are in the reference's atlas units: one unit is the reference windscreen's atlas across (kFxUnitMetres of glass for
// an eye at the reference's distance; a pane seen from farther is simulated larger by that ratio, so that the PICTURE is the
// reference's - the skill's lesson 72). Compiled by fxc for shaders/fxw_*.hlsl and by the C++ compiler for the unit tests
// (tests/test_fxw_rules.cpp).
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kFxUnitMetres = 1.5f; // fitted: the reference's atlas across, in metres of glass
// (this plugin's own) The places of the drops' ring a new drop may take: a candidate looks at this many, takes a free one, or with
// none the most faded drop's. With one place the full glass of a long rain without wipers took no more drops at all - "novas gotas
// param de bater no parabrisa" (the user, 2026-11-16).
RR_CONST uint kFxBirthTries = 8u;

// ---- Drops that join, and a drop's shape (this plugin's own: shaders/fxw_sim.hlsl CSFxMerge*) ---------------------------------

// A drop's radius term (atlas units) by its size, and its water by that radius (a cap of one contact angle: the cube).
RR_FN float FxDropRadius(float size) { return 0.0006f + 0.0022f * size; }
RR_FN float FxDropVolume(float size) {
    float r = FxDropRadius(max(size, 0.0f));
    return r * r * r * 1e9f;
}
RR_FN float FxSizeOfVolume(float volume) { return (pow(max(volume, 0.0f) * 1e-9f, 1.0f / 3.0f) - 0.0006f) / 0.0022f; }
RR_CONST float kFxJoinReach = 0.9f;    // two drops join when their stamps come this close to touching
RR_CONST float kFxSizeMost = 1.8f;     // a joined drop's size at most (a rivulet's head: some four drops of size 1)
RR_CONST float kFxJoinedStick = 0.25f; // a joined drop's stick budget at most: joining shakes its contact line loose
// The sums of water, momentum and place in fixed point (CSFxMergeApply): a drop's water is at most some 100 (size 1.8), its speed
// half an atlas unit a second, its offset from the drop it joins 0.03 - a cluster of twenty stays inside 32 bits.
RR_CONST float kFxVolumeFixed = 1e6f;
RR_CONST float kFxMomentumFixed = 1e6f;
RR_CONST float kFxOffsetFixed = 3e7f;
// A drop's shape at rest: the axis it is drawn longer along and by how much (0..0.999), kept in one float (FxDrop::spare) - the
// axis to a thousandth of a turn in the whole part, the elongation in the fraction.
RR_FN float FxPackShape(float2 axis, float elongation) {
    float turn = atan2(axis.y, axis.x) * 0.15915494f;
    turn = turn - floor(turn);
    return min(floor(turn * 1000.0f), 999.0f) + clamp(elongation, 0.0f, 0.999f);
}
RR_FN float FxShapeElongation(float packed) { return packed - floor(packed); }
RR_FN float2 FxShapeAxis(float packed) {
    float a = floor(packed) * 0.001f * 6.2831853f;
    return float2(cos(a), sin(a));
}
// (an axis has no head: the shape eased toward another as a vector of twice its angle, so a turn of half a circle is no turn)
RR_FN float2 FxShapeDoubled(float2 axis, float elongation) {
    return float2(axis.x * axis.x - axis.y * axis.y, 2.0f * axis.x * axis.y) * elongation;
}
RR_FN float FxPackDoubled(float2 q) {
    float e = length(q);
    if (e < 1e-5f) return 0.0f;
    float a = 0.5f * atan2(q.y, q.x);
    return FxPackShape(float2(cos(a), sin(a)), e);
}
// How long a drop at rest is drawn along the force on it (in g, along the glass), by its size: a large pendant drop on upright glass
// a quarter longer downward (its lower rim bulges: Bond number 0.5 at 2 mm), more under the air's drag at speed, at most 0.7; a small
// drop barely at all (shaders/fxw_water.hlsl VSFxSplat draws it).
RR_FN float FxRestElongation(float forceG, float size) { return min(saturate(0.35f * forceG - 0.1f) * (0.2f + 0.8f * saturate(size)), 0.7f); }
// How fast a drop that has let go runs, by its size: a joined drop is heavier and runs faster - 1 for the drops' mean size at birth
// (0.5), 2.2 at the largest joined.
RR_FN float FxSizeSpeed(float size) { return 0.55f + 0.9f * min(max(size, 0.0f), kFxSizeMost); }

// ---- A drop's life ---------------------------------------------------------------------------------------------------------

RR_CONST float kFxLifeBorn = 7.0f;        // a drop's life at birth ...
RR_CONST float kFxLifeBornSliding = 7.5f; // ... or born already sliding (spray at a grazing angle)
RR_CONST float kFxLifeFresh = 7.0f;       // above it the drop is in its first instants: it takes the force undamped

// What a step takes of a free drop's life: a quarter of the time while it has more than its last second (about 24 s on the glass),
// then the time itself - its radius shrinks with that last second (FxRadius).
RR_FN float FxAgeing(float life, float dt) { return life < 1.0f ? dt : 0.25f * dt; }

// How crowded the place is, from the drops' cover read wide (the water map's w at LOD 3): above 0.6, all of it at 1.
RR_FN float FxWet(float crowd) { return saturate(2.5f * crowd - 1.5f); }

// ---- Sticking ---------------------------------------------------------------------------------------------------------------

// A drop born stuck holds a budget (FxStickBorn) that is spent by time, by the film flowing past (`flow`: the water map's
// velocity-times-cover, a tenth of its xy at LOD 2), by a crowded place and by the force on it (FxStickSpent); it moves once
// the budget is gone. `sizeTerm`: FxSizeTerm.
RR_FN float FxSizeTerm(float size) { return 0.1f + 1.7f * size; }
RR_FN float FxStickBorn(float pick) { return 1.0f - 0.8f * pick * pick; }
RR_FN float FxStick(float stick, float dt, float sizeTerm, float flow, float wet) {
    return clamp(stick - 0.02f * dt - saturate(3.0f * sizeTerm * flow - 0.1f) - 0.02f * sizeTerm * wet, -0.2f, 1.0f);
}
// What the force along the glass (`acc`) and a flowing film (`flowSq`, its speed squared) take of the budget in a step of the
// reference's 60 a second (`steps`: this step in such steps - the reference takes it per frame).
RR_FN float FxStickSpent(float acc, float flowSq, float steps) {
    return 3.0f * steps * (max(acc - 0.001f, 0.0f) + max(flowSq - 0.001f, 0.0f));
}
// The chance of a drop being born stuck, by the vehicle's speed (m/s).
RR_FN float FxStickChance(float speed) { return saturate(1.11f - 0.02f * speed); }

// ---- Moving -----------------------------------------------------------------------------------------------------------------

// The glass's unevenness: a signed noise acts only where it is strong (past 0.7 of its range, all of it at 0.9), so that most of
// the glass lets a drop run straight and a few places push it aside - the zigzag.
RR_FN float FxKick(float noise) {
    float a = saturate(5.0f * abs(noise) - 3.5f);
    return noise < 0.0f ? -a : a;
}
// How much a moving drop turns toward the force in a step: none on dry glass, strongly where the place is wet (`crowd`: the
// map's w at LOD 3) and the drop runs across the force (`along`: the cosine between its velocity and the force).
RR_FN float FxTurnKeep(float dt, float crowd, float along) {
    return 1.0f / (1.0f + 20.0f * dt * saturate(2.5f * crowd - 0.5f) * saturate(1.0f - along));
}
// How much of its own direction a drop keeps in a film that flows (the rest takes the film's direction, the speed kept).
RR_FN float FxFlowKeep(float dt, float flowSq) { return 1.0f / (1.0f + 1000.0f * dt * flowSq); }
// The gain of the force on a drop that has let go (near the glass's edge it is weaker).
RR_FN float FxForceGain(float edgeSlow) { return 30.0f - 20.0f * edgeSlow; }
// Near the edge of the glass (`mask`: the glass's own outline read wide, 1 inside): the drop slows and, at the very edge, dries.
RR_FN float FxEdge(float mask) { return saturate(5.0f * (0.9f - mask)); }
RR_FN float FxEdgeSlow(float edge) { return 0.9f * edge; }
RR_FN float FxEdgeDrain(float edge) { return 2.0f * max(3.6f * edge - 3.0f, 0.0f); }
RR_CONST float kFxStepMost = 0.008f;  // a step's length at most (atlas units)
RR_CONST float kFxSteerAhead = 0.02f; // where a drop looks for water: this far ahead ...
RR_CONST float kFxSteerSide = 0.01f;  // ... and this far to either side of that point
RR_CONST float kFxSteerGain = 0.003f;
// What a drop steers by: trail that holds no drop (the map's z less twice its w, read at LOD 2.5).
RR_FN float FxSteerWater(float trail, float drops) { return saturate(trail - 2.0f * drops); }

// ---- A drop's stamp in the water map ----------------------------------------------------------------------------------------

// Its radius (atlas units): by its size, grown in after birth (`grown`: 0 to about 0.75), shrinking in its last second, and
// larger while its impact lasts (`impact` decays with a tenth of a second: FxImpactKeep).
RR_FN float FxRadius(float grown, float size, float life, float impact) {
    return grown * (0.0006f + 0.0022f * size) * saturate(life) * (1.0f + 1.6f * impact);
}
RR_FN float FxImpactKeep(float dt) { return 1.0f / (1.0f + 10.0f * dt); }
RR_FN float FxGrownKeep(float dt) { return 1.0f / (1.0f + 10.0f * dt); }
RR_FN float FxGrownTarget(float headwind) { return 0.75f - 0.2f * headwind; }
// How much longer the stamp is along the drop's way, at each end, by its speed (atlas units a second).
RR_FN float FxStretch(float radius, float speed) { return min(2.0f * radius, speed / 65.0f); }
RR_CONST float kFxQuad = 0.715f; // the stamp's quad: this share of the radius to each side (its outline lies inside it: FxOutline)
// A moving drop's stamp is a small core in a soft wake: the quad grows by this and the profile shrinks by it.
RR_FN float FxWake(float speed) { return 1.0f + min(5.0f * speed, 1.0f); }
// A fresh, strong hit (0: none; 1: a crown).
RR_FN float FxFresh(float impact) { return saturate(impact / 3.0f - 0.5f); }
// The stamp's outline: the local radius is scaled by this (`noise` 0..1 from a pattern of the drop's own), ragged for a fresh hit.
RR_FN float FxOutline(float noise, float fresh) { return 0.8f + noise * (0.6f + fresh); }
RR_FN float FxOutlineScale(float fresh) { return 0.1f + 0.4f * fresh; }
// The profile at `d` (0 the middle, 1 the outline, already scaled by FxOutline) of a drop with wake `k` and freshness `s`:
// a mesa - flat to half the radius, a straight fall to the outline -, a floor of 0.2 over the whole footprint, and for a fresh
// hit a ring: the middle hollow.
RR_FN float FxProfile(float d, float k, float s) {
    float a = 0.5f - 0.3f * s;
    float core = saturate((1.0f - d * k) / a);
    float halo = 0.2f * (1.0f - s) * saturate(2.0f - d * k);
    float ring = lerp(1.0f, saturate((d * k - 1.0f + 2.0f * a) / a), s);
    return max(core, halo) * ring;
}
// What the trail takes of a stamp (nothing from a drop a blade has just pushed).
RR_FN float FxTrailStamp(float size, bool pushed) { return pushed ? 0.0f : 0.98f + 0.02f * size; }

// ---- The trail's drying -----------------------------------------------------------------------------------------------------

RR_CONST float kFxDryFast = 0.4f;  // a second: in the patches ...
RR_CONST float kFxDrySlow = 0.05f; // ... and elsewhere (fitted: the study's two rates)
RR_CONST float kFxDryAirRef = 40.0f; // m/s of air over a sheet that dries it twice as fast (this plugin's own; round 10b: was 10,
                                     // and at 90 km/h a film went in ~3 s - e437 - where the reference, with no air term, keeps it
                                     // up to 10 s: a thin film lingers, the air's push on it goes with its thickness squared)
RR_FN float FxDryByAir(float airSpeed) { return 1.0f + max(airSpeed, 0.0f) / kFxDryAirRef; }
// Which patch a texel lies in (`noise` 0..1, a pattern 2.2 across the atlas): 1 dries fast.
RR_FN float FxDryPatch(float noise) { return saturate(30.0f * noise - 10.0f); }
// The trail after a step: dried, wiped by a blade's cover, never above the cap.
RR_FN float FxTrailAfter(float trail, float dried, float wiperCover, float cap) {
    return min(max(trail - dried, 0.0f) * (1.0f - wiperCover), 1.0f - cap);
}

// ---- The surface ------------------------------------------------------------------------------------------------------------

// The height the slope is taken from: trail and drops as one body.
RR_FN float FxHeight(float trail, float drops) { return max(trail, drops); }
RR_CONST float kFxSlopeStep = 0.0005f; // the central difference's half step (atlas units), on the map read at LOD 1.5
RR_CONST float kFxSlopeLod = 1.5f;
// The stored slope (0..1, 0.5 flat) from the heights either side.
RR_FN float FxSlopeStored(float hPlus, float hMinus) { return 0.5f - 1.1f * (hPlus - hMinus); }

// ---- Thick water (the fog scalar) -------------------------------------------------------------------------------------------

RR_CONST float kFxFogRate = 1.0f;   // a second (fitted)
RR_CONST float kFxFogDecay = 0.15f; // a second (fitted)
RR_CONST float kFxFogRadius = 0.015f; // the taps' radius (atlas units), on the map's w at LOD 4.5
// `around`: three times the mean drop cover around; it grows only while that is more than twice the scalar: it settles near
// one and a half times the cover.
RR_FN float FxFog(float fog, float around, float dt, float wiperCover, float cap) {
    float next = fog - kFxFogDecay * dt + kFxFogRate * dt * around * saturate(4.0f * (around - 2.0f * fog));
    return clamp(next * (1.0f - wiperCover), 0.0f, 1.0f - cap);
}

// How lately a blade passed a place (1: now), falling by `dried` a frame (the trail's slow drying: FxWater's ticker).
RR_FN float FxWipedLately(float before, float bladeCover, float dried) { return saturate(max(bladeCover, before) - dried); }

// ---- The glass material -----------------------------------------------------------------------------------------------------

// How much of a drop's body stands at a texel (`drops`: the map's w; `rain` 0..1 lowers the threshold).
RR_FN float FxBody(float drops, float rain) { return saturate((drops + 0.2f * rain - 0.45f) * 3.333f); }
RR_FN float FxAmount(float trail, float body) { return max(trail, body); }
// The slope's strength: a tenth on thin water, all of it in a drop.
RR_FN float FxNormalStrength(float body) { return 0.1f + 0.9f * body; }
// Micro-droplets show where the glass around is dry (`near`: max(0.9 trail, drops) read at LOD 2.5).
RR_FN float FxMicroDry(float nearWater) { return saturate(4.0f - 10.0f * nearWater); }
// In thick water the micro-droplets show everywhere.
RR_FN float FxMicroInFog(float fog) { return 1.15f * saturate(2.0f * fog - 1.0f); }
// Coverage from the water amount and the micro-droplets; what the alpha takes of it; the soft version.
RR_FN float FxCover(float micro, float amount) { return micro * (1.0f - amount) + amount; }
RR_FN float FxCoverAlpha(float cover) { return saturate(2.0f * cover - 1.0f); }
RR_FN float FxCoverSoft(float cover) { return saturate(2.0f * cover); }
// The refraction's offset in screen UV for a unit of the normal, and the blur's LOD bias.
RR_FN float FxRefraction(float rain) { return 0.25f + 0.25f * rain; }
RR_FN float FxBlurBias(float fog, float drops) { return fog * fog * (3.0f + 2.0f * drops) - 2.0f; }
// A rim too steep for the picture to answer for (the normal's z under 0.4, all of it under 0.3) shows the surroundings.
RR_FN float FxSteep(float nz) { return saturate((0.4f - nz) * 10.0f); }
RR_CONST float kFxSteepDim = 0.7f;
// 1 where no drop's body stands (thin water, micro-droplets), 0 inside a drop.
RR_FN float FxNoBody(float drops, float trail) { return saturate(1.0f - 4.0f * drops * saturate(1.0f - 4.0f * trail)); }
// The mirror's share by the surface's tilt, not by the view.
RR_FN float FxFresnel(float nz, float noBody) {
    float t = 1.0f - nz;
    return 0.2f + 0.5f * t * t * t - 0.2f * noBody;
}
RR_FN float FxWaterAlpha(float noBody, float fresnel, float cover) { return max(noBody, fresnel) * FxCoverAlpha(cover); }
RR_CONST float kFxTransmit = 0.95f;
// The thick-water layer's opacity (it REPLACES the view with a blurred one): by the fog scalar, less under water.
RR_FN float FxBlurLayer(float fog, float cover, float justWiped, float forced, float dry) {
    float o = (0.6f - 0.2f * cover) * saturate(8.0f * fog - 0.8f) * (1.0f - justWiped);
    o = lerp(o, 1.0f, forced);
    return saturate(o - 0.2f * (1.0f - dry));
}
RR_FN float FxBlurDry(float nearDrops, float trail) { return saturate(2.5f - 10.0f * nearDrops) * saturate(1.0f - 5.0f * trail); }
// The final alpha's curve: low alphas lifted (0.2 -> 0.28, 0.5 -> 0.71).
RR_FN float FxAlphaCurve(float a) { return a <= 0.0f ? 0.0f : pow(a, 1.0001f - a); }
// The highlight of a lamp (`halfDotN`: the half vector against the normal): the sun's lobe and a lamp's.
RR_FN float FxSunLobe(float halfDotN, float nDotL) { return pow(saturate(halfDotN), 44.0f) * pow(saturate(nDotL), 2.2f) * 1777.78f; }
RR_FN float FxLampLobe(float halfDotN) { return pow(saturate(halfDotN), 17.6f); }

// ---- Wipers -----------------------------------------------------------------------------------------------------------------

RR_CONST float kFxBladeShare = 0.6667f; // fitted: the share of the blade's velocity the rules below count with
// A drop under a moving blade: a few are carried hidden (FxRider), the rest are pushed - they follow at a part of the blade's
// velocity (FxPushShare, by the drop) and are moved with the blade.
RR_FN bool FxRider(float seed) { return frac(seed * 1972.2686f) > 0.998f; }
RR_FN bool FxLoads(float seed) { return frac(seed * 477.2527f + 0.69199f) > 0.998f; }
RR_FN float FxPushShare(float seed) { return 0.05f + 0.2f * frac(seed * 3773.798f); }
RR_FN float FxLoad(float bladeSpeedSq) { return clamp(bladeSpeedSq - 0.1f, 0.0f, 0.25f); }
// (this plugin's own) A drop a blade reaches is put ahead of its rubber and goes with it: at the first contact its velocity is the
// blade's push outright, after that it eases toward it at 40 a second. What it ran with before does not count. At speed the air
// drives the drops UP the glass, against a blade on its way back down; eased from that velocity, a drop still pointed against the
// blade the frame after: it looked for the blade behind itself (shaders/fxw_sim.hlsl, the look-ahead) and was taken for a drop
// the blade had turned on (FxBladeTurnedOnIt), and the rubber passed over it - "na volta ela não empurra a água ... na ida
// funciona normal" (the user, 2026-11-16, ATS, at every wiper speed).
RR_FN float2 FxPushedVelocity(float2 vel, float2 target, float dt, bool firstContact) {
    return firstContact ? target : target + (vel - target) / (1.0f + 40.0f * dt);
}
// A drop the blade pushed (state > 0) that meets it coming the other way: the stroke has turned, and the drop is not pushed back.
RR_FN bool FxBladeTurnedOnIt(float state, float2 vel, float2 counted) { return state > 0.0f && dot(vel, counted) < 0.0f; }

RR_NAMESPACE_END

#endif
