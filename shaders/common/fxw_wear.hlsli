#ifndef RR_FXW_WEAR_HLSLI
#define RR_FXW_WEAR_HLSLI
// What a worn blade does on the reference water (Config::waterLook = Reference; round 10, 2026-11-16). The user: "melhore o realismo
// de como essas falhas do desgaste são representadas, ao invés de riscos, gerar o mesmo comportamento que na vida real". Nothing here
// is drawn as a line: a worn blade REMOVES LESS where its rubber fails and LEAVES WATER behind, and from then on that water is water -
// a film that clears and breaks into droplets, rivulets that break into rows of beads, drops the rubber never touched.
//
// The modes (the study's notes the wipe grades of a rubber lab, ARDL, for the sizes and times):
//  R1 smear film: a rounded, hardened edge rides on a wedge of water and leaves a film thicker than a sharp edge's few micrometres,
//     in bands along the rubber (fixed for the blade, drifting slowly), more on the stroke the rubber set to one side pushes wrong;
//     it clears in seconds, the thin bands first, and breaks into fine droplets as it goes.
//  R2 rivulets: a nick or a grain of grit opens a gap in the contact; the water passing through it is a rivulet at that radius,
//     which breaks into a train of beads within a few tenths of a second and dries or is taken by a running drop.
//  R3 chatter: on near-dry glass the rubber sticks and slips (22-40 Hz) and hops; each hop leaves a band of untouched water parallel
//     to the blade, spaced by the blade's own angular speed over the frequency - crowded near the reversals, none at the ends.
//  R4 tip and claws: a tired spring lifts the tip off the glass (more at speed over the upper sweep: the air's lift); between the
//     claws the pressure is low and a little more film stays (thicker bands of R1 - not whole drops: six rings of them every pass
//     read as lines of drops, the round's review, 3rd finding).
//  R5 torn piece: at high wear one stretch of the lip is missing: a band 5-25 mm wide the blade never wipes, rivulets at its edges.
// The blades' map pass (shaders/fxw_wipers.hlsl) writes per texel what this pass removes (P) and what it lays (film, rivulets);
// the drops, the trail and the thick water obey P (fxw_sim.hlsl, fxw_water.hlsl); the traces map keeps the film, its droplets
// and the rivulets (fxw_water.hlsl PSFxTraces); the glass material draws them as water (composite.hlsl FxWear*).
// Residue 0 and wear 0 leave nothing: P = 1 everywhere, no film, no rivulet (tests/test_fxw_wear.cpp).
// Shared by the shaders and the unit tests.
#include "common/compat.hlsli"
#include "common/random.hlsli"
#include "common/streaks.hlsli"

// (the loops below kept as loops by fxc: unrolled, the glass material's shader grew by a sixth)
#ifdef __cplusplus
#define RR_WEAR_LOOP
#else
#define RR_WEAR_LOOP [loop]
#endif

RR_NAMESPACE_BEGIN

RR_CONST float kFxFilmMostUm = 16.0f;     // the quality record's film channel: 0..1 for 0..16 um
RR_CONST float kFxDewetUm = 2.0f;         // a film thinner than this breaks into droplets (a few micrometres on partly wetting glass)
RR_CONST float kFxDropletLife = 1.2f;     // s: the droplets a film broke into, in the air over the glass (fitted)
RR_CONST float kFxSmearSeenUm = 2.5f;     // the film over a sound blade's that starts to show (below it: invisible, as a new blade's)
RR_CONST float kFxSmearSeenSpan = 6.0f;   // ... and how much more until it shows fully (um)
// The share of the light through a fully seen smear that its bands and droplets scatter by more than a couple of degrees (the haze a
// windscreen's smear measures: a clean screen about 1 %, a smeared one 5-15 %): the bright parts of the view round the point - the sky, the
// sun, lamps - come through it toward the eye, and over a dark thing it reads milky (2026-11-17, the user: "a manchinha deixada pela palheta
// do parabrisa não é aquele branco").
RR_CONST float kFxSmearHaze = 0.25f;
RR_CONST float kFxSweepDefault = 1.75f;   // rad: a sweep's amplitude before one has been measured (some 100 degrees)
RR_CONST float kFxPeakSpeedDefault = 4.0f; // rad/s: the blade's speed at the middle of its sweep before one has been measured
RR_CONST float kFxClaws = 6.0f;           // claws of a bracket blade (generic)
RR_CONST float kFxClawWidth = 0.004f;     // m: the low-pressure stretch between two claws
RR_CONST float kFxTracesPeriod = 64.0f;   // s: when a rivulet was laid is kept modulo this (the traces map's 16-bit float)
RR_CONST float kFxRowTakenFrom = 0.1f;    // the water map's flow (10 x the drops' velocity) from which a running drop takes a bead row ...
RR_CONST float kFxRowTakenSpan = 0.3f;    // ... all of it this much faster
RR_CONST float kFxMetAhead = 0.015f;      // m: the water the rubber meets is read this far ahead of its strip (not yet wiped there)
RR_CONST float kFxSmearWetFrom = 0.1f;    // the edge's water (FxWetEdge) from which a worn edge lays all of its own film
RR_CONST float kFxDewetSpan = 0.5f;       // um: a band beads over kFxDewetUm +- this (no pop from film to droplets)
RR_CONST float kFxRivuletDroplets = 0.5f; // Low and Medium: the rivulets' water as more of the micro droplets (no rows drawn)
// What the modes' bits are (FxStep::wearModes, 'override wearmodes'): all on as built.
RR_CONST uint kFxWearSmear = 1u, kFxWearRivulets = 2u, kFxWearChatter = 4u, kFxWearTip = 8u, kFxWearTorn = 16u, kFxWearAll = 31u;

// ---- Small helpers --------------------------------------------------------------------------------------------------------------

// A smooth 1D pattern 0..1 (x in cells).
RR_FN float FxArcPattern(float x, uint salt) {
    float i = floor(x), f = x - i;
    f = f * f * (3.0f - 2.0f * f);
    uint k = (uint)((int)i + 1048576);
    return lerp(rr_unorm(rr_hash2(k, salt)), rr_unorm(rr_hash2(k + 1u, salt)), f);
}
// An angle into [-pi, pi).
RR_FN float FxWrapPi(float a) { return a - 6.2831853f * floor((a + 3.14159265f) / 6.2831853f); }
// The share of its sweep a blade has gone through to reach a point: 0 at the park, 1 at the stroke's far end (the angle FROM THE PARK:
// a sweep across the arm's +-pi has no seam).
RR_FN float FxSweepShare(float angHere, float park, float amplitude) {
    return saturate(abs(FxWrapPi(angHere - park)) / max(amplitude, 0.2f));
}
// The water at the rubber's edge (0..1), from the water map of the frame before read over some 15 mm: the drops' cover and the trail.
RR_FN float FxWetEdge(float drops, float trail) { return saturate(2.5f * max(drops, 0.0f) + 1.2f * max(trail, 0.0f)); }
// Seconds since `laidAt` (both modulo kFxTracesPeriod).
RR_FN float FxAge(float now, float laidAt) {
    float a = now - laidAt;
    return a - kFxTracesPeriod * floor(a / kFxTracesPeriod);
}

// ---- R4: the tip and the claws ----------------------------------------------------------------------------------------------------

// How much of the blade's tip misses the glass at sweep share u (m): the tired spring's part at rest, the air's lift over the upper
// sweep (a window round u 0.6: lift-off is reported at 30-40 degrees of blade angle), never more than a third of the rubber. The lift
// is counted once: BladeCondition gives the two parts apart.
RR_FN float FxTipMiss(float tipRest, float tipLift, float u, float bladeLength) {
    float x = (u - 0.6f) / 0.18f;
    return clamp(max(tipRest, 0.0f) + max(tipLift, 0.0f) * exp(-x * x), 0.0f, max(bladeLength, 0.0f) / 3.0f);
}
// The pass at arm-space radius `rad` of a blade reaching `full` whose tip misses `miss`: 1 inside, 0 in the wedge, a soft edge of up to
// 2 cm (the rubber lifts gradually).
RR_FN float FxTipPass(float rad, float full, float miss) {
    float e1 = full - max(miss, 0.0f);
    float e0 = e1 - max(min(0.02f, miss), 1e-4f);
    return miss <= 0.0f ? 1.0f : 1.0f - smoothstep(e0, e1, rad);
}
// How near `rad` lies to the middle of a low-pressure stretch between two claws (1 there, falling over kFxClawWidth): more film there
// (FxSmearProfile), the pass itself is whole.
RR_FN float FxClawBump(float rad, float inner, float full) {
    float seg = max(full - inner, 0.05f) / kFxClaws;
    float k = clamp(floor((rad - inner) / seg), 0.0f, kFxClaws - 1.0f);
    float d = (rad - (inner + (k + 0.5f) * seg)) / kFxClawWidth;
    return exp(-d * d);
}

// ---- R5: a torn piece -----------------------------------------------------------------------------------------------------------

// Where along the rubber the torn piece of arm `arm` is (m in arm space), fixed for the truck's blade; a flapping strip's edges wander a
// few millimetres from stroke to stroke.
RR_FN float FxTornCentre(uint arm, uint truck, uint stroke, float inner, float full, float tear) {
    float h1 = rr_unorm(rr_hash3(arm + 201u, truck, 7u));
    float flap = rr_unorm(rr_hash2(arm + 203u, truck)) > 0.5f ? 0.003f * tear * (2.0f * rr_unorm(rr_hash3(arm + 205u, truck, stroke)) - 1.0f) : 0.0f;
    return inner + (0.2f + 0.6f * h1) * (full - inner) + flap;
}
RR_FN float FxTornWidth(float tear) { return lerp(0.005f, 0.025f, saturate(tear)); }
// The pass there: 0 in the missing piece, 1 outside it.
RR_FN float FxTornPass(float rad, float centre, float width, float tear) {
    return tear <= 0.0f ? 1.0f : smoothstep(0.5f * width - 0.002f, 0.5f * width, abs(rad - centre));
}
// The rivulets the water running along the torn piece's edges leaves (0..1).
RR_FN float FxTornRivulet(float rad, float centre, float width, float tear, float wetEdge) {
    float x = (abs(rad - centre) - 0.5f * width) / 0.0015f;
    return tear <= 0.0f ? 0.0f : 0.7f * saturate(wetEdge) * tear * exp(-x * x);
}

// ---- R3: chatter --------------------------------------------------------------------------------------------------------------

// The stick-slip's frequency of arm `arm`'s blade (Hz): heavy truck arms below the cars' 30-50 Hz.
RR_FN float FxChatterFreq(uint arm, uint truck) { return lerp(22.0f, 40.0f, rr_unorm(rr_hash3(arm + 3u, truck, 5u))); }
// The stroke a rubber set to one side pushes wrong (0: the angle shrinking, 1: growing) - the classic look's own rule.
RR_FN uint FxBadStroke(uint arm, uint truck) { return rr_hash2(arm + 11u, truck) & 1u; }
// The share of each stick-slip cycle the rubber is off the glass: only on near-dry glass (the water lubricates it), on the set stroke
// below chatter 0.7 and on both above it (the good one half), more for a rubber set harder.
RR_FN float FxChatterDuty(float chatter, float wetEdge, uint dir, uint bad, float setStrength) {
    float dirGate = chatter >= 0.7f ? (dir == bad ? 1.0f : 0.5f) : (dir == bad ? 1.0f : 0.0f);
    float dry = 1.0f - smoothstep(0.15f, 0.55f, wetEdge);
    return 0.45f * saturate(chatter) * dry * dirGate * (0.6f + 0.4f * saturate(setStrength));
}
// The time (s, from the sweep's middle) a crank-driven blade takes to reach sweep share u: its angular speed falls as sin(pi u) toward
// both ends of a sweep of `amplitude` rad from `peakSpeed` rad/s at the middle. A function of the PLACE alone: every frame of a pass
// and every texel under the rubber see the same hop (the review's must-fix 2), and the hops' spacing is the local speed over the
// frequency.
RR_FN float FxChatterTime(float u, float amplitude, float peakSpeed) {
    float v = clamp(u, 0.02f, 0.98f);
    return max(amplitude, 0.2f) / (3.14159265f * max(peakSpeed, 0.05f)) * log(tan(1.5707963f * v));
}
// Along the blade the hop is stronger in places: a smooth profile over some 8 cm, re-drawn every stroke (the classic look's).
RR_FN float FxChatterAlong(float rad, uint arm, uint truck, uint stroke) {
    uint h = rr_hash3(arm + 7u, stroke, truck);
    float u = rad / 0.08f + 7.3f * rr_unorm(rr_hash(h + 1u));
    float t = frac(u);
    uint i0 = (uint)(u - t + 4096.0f);
    float a0 = rr_unorm(rr_hash3(i0, h, 3u)), a1 = rr_unorm(rr_hash3(i0 + 1u, h, 3u));
    return lerp(a0, a1, t * t * (3.0f - 2.0f * t));
}
// How much of the water a hop left untouched here (0 wiped .. 1 a band's middle). `segJitter` 0..1: the claw segment's own phase
// (the segments of a bracket blade hop a little out of step); `along`: FxChatterAlong.
RR_FN float FxChatterSkip(float u, float amplitude, float peakSpeed, float freq, float duty, float segJitter, float along) {
    float phase = frac(freq * FxChatterTime(u, amplitude, peakSpeed) + 0.18f * segJitter);
    float e = max(0.3f * duty, 1e-4f);
    float band = smoothstep(0.0f, e, phase) * (1.0f - smoothstep(duty - e, duty, phase));
    float slowStop = smoothstep(0.15f, 0.30f, sin(3.14159265f * saturate(u)));
    return duty <= 0.01f ? 0.0f : band * slowStop * smoothstep(0.15f, 0.55f, along);
}

// ---- R1: the smear film -------------------------------------------------------------------------------------------------------

// The film's profile along the rubber (mean about 1): bands of some 6 mm drifting from stroke to stroke (eased over 8 strokes) and of
// some 25 mm fixed for the truck's blade, with more contrast the more worn (bands of 1.5-25 mm and wider: the lab's grades), and more
// film in the low-pressure stretches between the claws. Drawn where it is seen (composite.hlsl): the traces map keeps its mean.
RR_FN float FxSmearProfile(float rad, uint arm, uint truck, uint stroke, float damage, float clawBump, float clawGap) {
    uint epoch = stroke / 8u;
    float ease = (float)(stroke % 8u) / 8.0f;
    float n1 = lerp(FxArcPattern(rad / 0.006f, rr_hash3(arm + 301u, truck, epoch)), FxArcPattern(rad / 0.006f, rr_hash3(arm + 301u, truck, epoch + 1u)), ease);
    float n2 = FxArcPattern(rad / 0.025f, rr_hash2(arm + 307u, truck));
    float b = 0.55f * n1 + 0.45f * n2;
    float g = lerp(1.0f, 3.0f, saturate(damage));
    return min(0.3f + 0.7f * (g + 1.0f) * pow(max(b, 1e-4f), g), 3.0f) + 2.0f * saturate(clawGap) * clawBump;
}
// The most FxSmearProfile reaches (its thickest band over the mean film).
RR_FN float FxSmearMost(float damage, float clawGap) { return min(0.3f + 0.7f * (2.0f + 2.0f * saturate(damage)), 3.0f) + 2.0f * saturate(clawGap); }
// The residue's own bands along the rubber (BladeCondition::smear: a blade that no longer scrapes the film thin, nothing broken in it),
// 0..1: smooth bands of three sizes - some 6 mm drifting from stroke to stroke (eased over 8 strokes), 25 and 80 mm fixed for the truck's
// blade - stronger and fainter, none missing. The user, 2026-11-17: first "aquela faixa branca que fica para trás fica com uns pedaços
// faltando" (the film laid only where the edge met water, in 15 mm squares: FxSmearLaid now), then, an even band built for it, "quero
// aquelas faixas com diferentes intensidades de forma natural também, só pedi pra tirar aqueles cortes".
RR_FN float FxResidueBands(float rad, uint arm, uint truck, uint stroke) {
    uint epoch = stroke / 8u;
    float ease = (float)(stroke % 8u) / 8.0f;
    float n1 = lerp(FxArcPattern(rad / 0.006f, rr_hash3(arm + 313u, truck, epoch)), FxArcPattern(rad / 0.006f, rr_hash3(arm + 313u, truck, epoch + 1u)), ease);
    float n2 = FxArcPattern(rad / 0.025f, rr_hash2(arm + 317u, truck));
    float n3 = FxArcPattern(rad / 0.08f, rr_hash2(arm + 331u, truck));
    // (the sum of three smooth patterns lies mostly round the middle: spread over the whole range, its ends held)
    return saturate((0.4f * n1 + 0.35f * n2 + 0.25f * n3 - 0.2f) / 0.6f);
}
// The residue's film along the rubber: +-20 % in its bands (its thin bands clear a little sooner) ...
RR_FN float FxSmearEven(float rad, uint arm, uint truck, uint stroke) { return 0.8f + 0.4f * FxResidueBands(rad, arm, truck, stroke); }
RR_CONST float kFxSmearEvenMost = 1.2f; // the most FxSmearEven reaches
// ... and how strongly each band shows (of what its film shows): its faintest bands at kFxSmearShadeLeast of its strongest - different
// strengths at every residue, the top of the slider included (a film thicker than kFxSmearSeenUm + kFxSmearSeenSpan shows whole, so
// thickness alone gave one flat band at Residue 1), and never none.
RR_CONST float kFxSmearShadeLeast = 0.35f;
RR_FN float FxSmearShade(float rad, uint arm, uint truck, uint stroke) {
    return kFxSmearShadeLeast + (1.0f - kFxSmearShadeLeast) * FxResidueBands(rad, arm, truck, stroke);
}
// The film's profile of a pass whose film is the wear's for the share `wearShare` (BladeCondition::smearBeads) and the residue's for the
// rest: the rubber's bands (FxSmearProfile at the cabin's damage) over the even band, as much as the wear laid.
RR_FN float FxSmearProfileMix(float rad, uint arm, uint truck, uint stroke, float damage, float clawBump, float clawGap, float wearShare) {
    return lerp(FxSmearEven(rad, arm, truck, stroke), FxSmearProfile(rad, arm, truck, stroke, damage, clawBump, clawGap), saturate(wearShare));
}
// ... and how strongly it shows there (the wear's bands show by their thickness alone, the residue's by FxSmearShade too).
RR_FN float FxSmearShadeMix(float rad, uint arm, uint truck, uint stroke, float wearShare) {
    return lerp(FxSmearShade(rad, arm, truck, stroke), 1.0f, saturate(wearShare));
}
// ... and the most it reaches (an upper bound: the lerp of the two most).
RR_FN float FxSmearMostMix(float damage, float clawGap, float wearShare) { return lerp(kFxSmearEvenMost, FxSmearMost(damage, clawGap), saturate(wearShare)); }
// The film's share on the stroke a set rubber pushes wrong (a sound blade's own asymmetry lies in the contact film nobody sees).
RR_FN float FxSmearDir(uint dir, uint bad, float setStrength) { return dir == bad ? 1.0f + 2.0f * saturate(setStrength) : 1.0f; }
// The film a pass lays over a sound blade's (um, the mean along the rubber): the worn edge's own, more where it pushed water, more on the
// set stroke, more between the hops of a chattering pass. All of it is the water the rubber met, spread thin: none on dry glass (the
// round's review, 1st finding: the worn edge's own part laid a film on dry glass too).
RR_FN float FxSmearDeposit(float filmExcessUm, float filmWetUm, float wetEdge, float dirShare, float duty) {
    return max(filmExcessUm * saturate(wetEdge / kFxSmearWetFrom) + filmWetUm * saturate(wetEdge), 0.0f) * dirShare * (1.0f + 0.5f * duty);
}
// The film a pass lays (um over a sound blade's) when the share `wearShare` of it is the wear's (BladeCondition::smearBeads) and the rest
// the residue's: the wear's where its edge met water (FxSmearDeposit), the residue's over the whole of the glass the rain wets (`glassWet`
// 0..1) - read where the edge met water it was laid in patches of the water map's 15 mm reading, a band with pieces missing in moderate
// rain (the user, 2026-11-17: "aquela faixa branca que fica para trás fica com uns pedaços faltando"). Dry glass (no rain reaching it, no
// water at the edge) still takes none.
RR_FN float FxSmearLaid(float filmExcessUm, float filmWetUm, float wetEdge, float glassWet, float wearShare, float dirShare, float duty) {
    float s = saturate(wearShare);
    return FxSmearDeposit(filmExcessUm * s, filmWetUm * s, wetEdge, dirShare, duty) +
           FxSmearDeposit(filmExcessUm * (1.0f - s), filmWetUm * (1.0f - s), max(wetEdge, saturate(glassWet)), dirShare, duty);
}
// The droplets a film of `filmUm` will break into, armed (negative) until it thins under kFxDewetUm: a thin film leaves none (the
// review's must-fix 10: the default blades - Residue 0.5, wear 0 - leave no droplet field).
RR_FN float FxSmearArmed(float filmUm) { return -saturate((filmUm - 1.5f) / 4.0f); }
// How much of a film of `filmUm` (um over a sound blade's) shows (0..1).
RR_FN float FxSmearSeen(float filmUm) { return saturate((filmUm - kFxSmearSeenUm) / kFxSmearSeenSpan); }
// How much of a band of `filmUm` has beaded into its droplets (0..1): each band on its own as it thins through kFxDewetUm, softly (the
// round's review, 4th finding: all the bands and their glare went in one frame when the MEAN film crossed 2 um). A band starts to bead
// where it stops showing (kFxSmearSeenUm = kFxDewetUm + kFxDewetSpan).
RR_FN float FxDewetShare(float filmUm) { return 1.0f - smoothstep(kFxDewetUm - kFxDewetSpan, kFxDewetUm + kFxDewetSpan, filmUm); }
// How fast a worn blade's film clears (um/s while it is thin): drainage, dewetting and evaporation together, fitted to the lab's
// grades (not evaporation alone: in rain the air is near saturated) - faster in the air over the glass, slower while the rain keeps it
// wet (the review's should-fix 6: a fitted clearing rate).
RR_FN float FxClearingRate(float airSpeed, float rain) {
    return clamp((0.8f + 0.12f * max(airSpeed, 0.0f)) * (1.0f - 0.5f * saturate(rain)), 0.4f, 4.0f);
}
// The film after `dt` s of clearing at `rate`: a thick film clears faster (its drainage grows with it - a time constant of 3 / rate s),
// so its visible life grows as the logarithm of how much the pass laid. At rate 1 (parked, drizzle): 3.7 um shows for half a second,
// 7.4 um for two, 16 um for nearly four (the lab's grades 7 .. 3) and breaks into droplets after four.
RR_FN float FxFilmCleared(float filmUm, float dt, float rate) { return max(filmUm - dt * rate * (1.0f + max(filmUm, 0.0f) / 3.0f), 0.0f); }

// ---- R2: the rivulets ---------------------------------------------------------------------------------------------------------

// The rivulet water a pass lays at arm-space radius `rad` (0..1): the rubber's defects (common/streaks.hlsli StreakDefectAt - nicks that
// stay where they are, truck by truck, and grit that comes and goes with the REAL strokes), each as much as its depth and the edge's
// water let through, over the map's texel at least. Grit sits on a blade with no wear at all too (0.4 % of its sites): not here - a
// new blade leaves nothing. The pass is NOT lowered at a nick: a notch a fraction of a millimetre wide holds back no drop.
RR_FN float FxStreakDeposit(uint arm, float rad, uint stroke, uint dir, float wear, uint truck, float texel, float wetEdge) {
    int cell = (int)floor(rad / kStreakCell);
    float ld = 0.0f;
    for (int k = -1; k <= 1; ++k) {
        BladeDefect d = StreakDefectAt(arm, cell + k, stroke, dir, wear, truck);
        bool counted = d.kind > 0.0f && !(d.kind > 1.5f && wear < 0.02f);
        float shown = max(d.width, 1.2f * texel);
        float onLine = saturate((0.5f * shown - abs(rad - d.s)) / max(0.5f * texel, 1e-5f) + 0.5f);
        ld = max(ld, counted ? onLine * StreakStrength(d, wetEdge) : 0.0f);
    }
    return saturate(ld);
}
// A rivulet's width as it lies on the glass (m): the defect's own, wider the more the lip is worn (0.25-3 mm).
RR_FN float FxRivuletWidth(float defectWidth, float damage) { return clamp(defectWidth * (1.0f + 3.0f * saturate(damage)), 0.00025f, 0.003f); }

// One row of the beads a rivulet breaks into, at a pixel `across` m from the rivulet's line and `along` m along it; `width` the
// rivulet's (m), `water` its amount (0..1), `age` s since it was laid, `salt` the pass's own (the same beads all along a pass, others the
// next), `footprint` the pixel on the glass (m). The rivulet stays a line for its first 0.15-0.5 s (`strip`: a thin cylinder of water,
// its share and tilt the lens's), then beads of about its width, spaced 4-5 widths apart (a filament's break-up), shrink as they dry
// over 2-6 s.
struct FxBead {
    float share;  // of the pixel under a bead (or under the line, while it is one)
    float2 tilt;  // that water's surface tilt (x across the line, y along it)
    float strip;  // 0..1: the line itself, while it lasts
};
RR_FN FxBead FxBeadRow(float across, float along, float width, float water, float age, uint salt, float footprint) {
    FxBead o;
    o.share = 0.0f;
    o.tilt = float2(0.0f, 0.0f);
    o.strip = 0.0f;
    float w = max(width, 1e-5f);
    float tBreak = 0.15f + 0.35f * saturate(water);
    float life = 2.0f + 4.0f * saturate(water);
    float aa = max(footprint, 1e-5f);
    if (age < tBreak) {
        // (a line wider than the pixel covers it; a narrower one lays its share of it)
        float onLine = saturate((0.5f * max(w, aa) - abs(across)) / aa + 0.5f) * saturate(w / aa);
        o.strip = onLine * saturate(2.0f * water - 0.2f) * (1.0f - age / tBreak);
        o.share = o.strip;
        o.tilt = float2(clamp(across / (0.5f * w), -1.0f, 1.0f) * 0.8f, 0.0f);
    } else {
        float rbMost = 1.17f * w; // (0.9 x 1.3 of the width)
        float cell = max(4.5f * w, 2.6f * rbMost);
        float j0 = floor(along / cell);
        float shrink = sqrt(saturate(1.0f - age / life));
        RR_WEAR_LOOP for (int k = -1; k <= 1; ++k) {
            float j = j0 + (float)k;
            uint h = rr_hash3((uint)((int)j + 1048576), salt, 0xBEADu);
            uint h1 = rr_hash(h), h2 = rr_hash(h1), h3 = rr_hash(h2);
            float rb = 0.9f * w * (0.7f + 0.6f * rr_unorm(h1)) * shrink;
            float2 rel = float2(across - (rr_unorm(h3) - 0.5f) * 0.6f * w, along - (j + 0.25f + 0.5f * rr_unorm(h2)) * cell);
            bool here = rr_unorm(h) < saturate(1.5f * water) && rb > 1e-6f;
            float share = here ? saturate((rb - length(rel)) / aa + 0.5f) * saturate(rb / aa) : 0.0f;
            if (share > o.share) {
                o.share = share;
                o.tilt = float2(clamp(rel.x / max(rb, 1e-6f), -1.0f, 1.0f), clamp(rel.y / max(rb, 1e-6f), -1.0f, 1.0f)) * 0.8f;
            }
        }
    }
    return o;
}

// ---- The drops under a worn pass ------------------------------------------------------------------------------------------------

// A free drop the rubber did not touch, where this pass removes the share `pass` of the water: decided by the drop's own seed, the same
// on every frame of the pass. Riding beads (state > 0) never: what the blade carries stays with it.
RR_FN bool FxUntouched(float state, float removed, float seed) { return state == 0.0f && removed < 0.999f && (1.0f - removed) > frac(seed * 911.737f); }

// ---- The traces map: what a worn blade left, after a frame ----------------------------------------------------------------------

// The blades' quality records of the 2 x 2 texels under a traces texel (PSFxTraces) as one: laid when any of the four was laid this
// frame - a frame's line splits blocks two and two, and the mean of a half laid nothing on either frame: radial lines with no film's
// droplets nor beads (the round's review, 2nd finding) -; what was laid the laid texels' own (the film their mean, the rivulets their
// most: a line a texel wide is not thinned away) and the share removed theirs; elsewhere the share removed of all four.
// (any w is a pass: since round 11's review the record's w fades over the rubber's last 2 cm for the micro map - at least 1/255 where the
// line passed, 0 elsewhere)
RR_FN float4 FxTracesGather(float4 q0, float4 q1, float4 q2, float4 q3) {
    float l0 = q0.w > 0.0f ? 1.0f : 0.0f, l1 = q1.w > 0.0f ? 1.0f : 0.0f, l2 = q2.w > 0.0f ? 1.0f : 0.0f, l3 = q3.w > 0.0f ? 1.0f : 0.0f;
    float n = l0 + l1 + l2 + l3;
    float4 o = float4(0.25f * (q0.x + q1.x + q2.x + q3.x), 0.0f, 0.0f, 0.0f);
    if (n > 0.5f) {
        o.x = (l0 * q0.x + l1 * q1.x + l2 * q2.x + l3 * q3.x) / n;
        o.y = (l0 * q0.y + l1 * q1.y + l2 * q2.y + l3 * q3.y) / n;
        o.z = max(max(l0 * q0.z, l1 * q1.z), max(l2 * q2.z, l3 * q3.z));
        o.w = 1.0f;
    }
    return o;
}

// `before` the traces of the frame before (x the film, um over a sound blade's - its mean: the bands are drawn from the blade's profile,
// composite.hlsl -; y its droplets - negative: armed, each band beads as it thins through kFxDewetUm (FxDewetShare), positive: all of
// them have, 0..1 -; z rivulet water 0..1; w when the rivulets were laid, s modulo kFxTracesPeriod). `q` the blades' quality record
// of this frame over the texel (FxTracesGather: x the share removed, y the film laid / kFxFilmMostUm, z the rivulets laid, w 1: laid
// this frame); `flow` the water map's flow there (a running drop's); `clearing` FxClearingRate; `now` the time modulo
// kFxTracesPeriod; `bandsMost` FxSmearMost (the thickest band over the mean); `beads` the share of the film laid that breaks into droplets
// as it clears (BladeCondition::smearBeads: the wear's share - the residue's own film, the white smear, clears without beading; the
// user, 2026-11-17: the residue must leave "só aquele rastro branco", the failures are the wear's).
RR_FN float4 FxTracesStep(float4 before, float4 q, float flow, float dt, float clearing, float now, float bandsMost, float beads) {
    float s = max(before.x, 0.0f), m = before.y, l = max(before.z, 0.0f), laidAt = before.w;
    // Only on the frame the rubber's line passes: it takes the old traces and lays its own, both as much as it removes (where it lifts
    // off the old ones stay). Under its strip before and after that frame nothing changes - one pass, one decision (the round's review,
    // 6th finding; what it laid is not taken again on the next frame: the first review's must-fix 3).
    float lay = saturate(q.w) * saturate(q.x);
    float filmLaid = kFxFilmMostUm * max(q.y, 0.0f);
    float rivuletLaid = saturate(q.z);
    // R1: the film clears; this pass's is laid where the rubber passed, armed with the droplets it will break into
    s = FxFilmCleared(s, dt, clearing);
    s = lerp(s, filmLaid, lay);
    m = lay > 0.5f ? FxSmearArmed(filmLaid) * saturate(beads) : m * (1.0f - lay);
    if (m < 0.0f && s * max(bandsMost, 1.0f) < kFxDewetUm - kFxDewetSpan) {
        // (its thickest band has beaded too: every band is droplets now, carrying the water the film had left - none of it showed
        // any more, the film goes without a seam)
        m = -m;
        s = 0.0f;
    } else if (m > 0.0f) {
        m *= exp(-dt / kFxDropletLife);
    }
    // R2: a pass lays its rivulets afresh (where it lifted off, the old ones stay as much); they thin and drain, a wide one more slowly
    if (lay > 0.5f) {
        l = rivuletLaid;
        laidAt = now;
    } else {
        l = max(l * (1.0f - lay) - dt / (2.0f + 4.0f * l), 0.0f);
    }
    // A drop running over them takes them (one water: moving water only - a standing drop keeps the row beside it); not in the first
    // tenths of a second, while the beads the rubber pushed still pass by.
    float taken = FxAge(now, laidAt) > 0.15f ? saturate((flow - kFxRowTakenFrom) / kFxRowTakenSpan) : 0.0f;
    l *= 1.0f - taken;
    s *= 1.0f - taken;
    m *= 1.0f - taken;
    return float4(s, m, l, laidAt);
}

RR_NAMESPACE_END

#endif
