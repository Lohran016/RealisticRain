#ifndef RR_SHEET_DEPOSIT_HLSLI
#define RR_SHEET_DEPOSIT_HLSLI
// The hit: what the spray of a vehicle passing the other way lays on the water sheet in a frame (plan section 6, P4). Compiled by
// fxc for the sheet's events pass (shaders/sheet.hlsl CSSheetEvents) and by the C++ compiler for the host (the pattern's norm, the
// slaps' volume: src/simulation/spray_model.cpp) and the unit tests (tests/test_sheet_deposit.cpp), so both sides lay the same water.
//
// The visible sheet is the sum of many impacts, not one splat (each spreads in under a millisecond into a lamella of 12-27 um):
// a flux F (um/s = g/m^2 s) that the glass collects, laid with a structure S(x, t),
//   F(x, t) = G [E_mist LWC_mist v_n,mist + LWC_splash v_n,splash] S(x, t),   S = side(x) uneven(x') sweep(x, t)
//   side    1 at the near edge (the spray's side) to kSprayFarShare at the far one, over its mean;
//   uneven  patches of two scales, drawn out kSprayStretch times along the way the spray runs on the glass, one pattern per pass:
//           the frames of a pass lay the same streaks instead of averaging into an even layer (review M3); mean 1;
//   sweep   the hit starts at the near edge and crosses the glass at the spray's lateral speed (about 0.35 s for a splash at 6.7
//           m/s): where its front has not come yet, nothing has arrived. Averaged over the frame, so that a slow frame lays what a
//           fast one lays over the same time. It is not normalised away: the frame's water over the front's share of the glass
//           piled up without bound at the near edge as the front set off (log of the frame rate: 70-375 % off a 1000 fps profile
//           at 144-15 fps, tests/test_sheet_deposit.cpp).
// So a fully swept glass gets F A dt, up to the pattern's own sample (its mean over a windshield is 1 +- 6 % from pass to pass).
// And at close range on a deep road a few slaps (plan 6.3): boluses of 5-15 mL laid in one frame as an ellipse 0.30-0.50 m long,
// a rim 1.6 times as deep within 15 mm of its torn edge.
// Units: glass space metres (x across, y up), depths in mm where named so, time in s.
#include "common/compat.hlsli"
#include "common/random.hlsli"
#include "common/sheet_flux.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kSprayFarShare = 0.35f;    // the far edge's flux over the near edge's
RR_CONST float kSprayStretch = 2.5f;      // a patch of the pattern is this many times longer along the spray's way than across it
RR_CONST float kSprayPatchLarge = 0.04f;  // m: the two scales of the unevenness, across the way ...
RR_CONST float kSprayPatchSmall = 0.015f; // ... (along it kSprayStretch times longer)
RR_CONST float kSpraySweepEdge = 0.15f;   // m: the hit's front rises over this
RR_CONST float kSprayNoSweep = 1000.0f;   // m: a front this far on stands for no sweep (the whole glass hit at once)
// Turbidity (plan 5.6, 6.6): the air that impacts entrain in the fresh water - bubbles and the churned surface of craters -, as the
// share of a cell's surface they have churned (0 clear .. 1 all of it). Only impacts entrain it: the splash's drops (a median of 1.2 mm,
// Weber numbers in the thousands, each spreading 5-7 times its diameter into a crater and a crown), the slaps, and the drops that join
// the sheet (shaders/sheet.hlsl CSSheetAbsorb: the rain's and the spray's). The mist (Sauter 40 um, Weber numbers of tens) lands
// without a crater: it adds water, not air. A drop of diameter D spreading to D_max churns pi D_max^2 / 4 of the surface for its
// volume pi D^3 / 6, so each micrometre of water striking a cell churns 1.5 (D_max / D)^2 / D of what is still clear: 0.04-0.06 per
// um for mm drops at 5-7 times, an e-folding depth of kSprayTurbidDepthUm. The air leaves over kSprayTurbidSeconds (plan 5.6: 0.1-0.3
// s). The steady state under an impact flux F (um/s) is w = x / (1 + x), x = F kSprayTurbidSeconds / kSprayTurbidDepthUm: 0.5 at 100
// um/s, 0.8 at 400 um/s (a hit's splash at the near side); a 1.2 uL raindrop joining one 4.5 x 4.1 mm cell (65 um) churns 96 % of it.
// Driven by the whole spray flux before (mist included), the turbidity stayed at 0.2-0.6 for 1-2 s after the splash had ended and
// rose no more for the rain landing on the sheet afterwards (rain_lab spray_truck_80, spray_truck_close; the review's RV3-3).
RR_CONST float kSprayTurbidDepthUm = 20.0f;   // um of impacting water that churn all but 1/e of a cell's clear surface
RR_CONST float kSprayTurbidSeconds = 0.2f;    // s: the air leaves the water over this
RR_CONST float kSlapTurbidity = 0.6f;         // a slap churns this share of what it covers at once (its water counts as well)
// A slap's shape.
RR_CONST float kSlapRimGain = 1.6f;       // the rim's depth over the inside's ...
RR_CONST float kSlapRimWidth = 0.015f;    // ... within this of the edge (m)
RR_CONST float kSlapRimBlend = 0.003f;    // m: the rim's inner side blends over +- this
RR_CONST float kSlapTear = 0.12f;         // the torn edge: the radius times 1 + kSlapTear (N - 0.5) ...
RR_CONST float kSlapTearScale = 0.025f;   // ... with N a noise of this scale along the edge (m)

// side(x) over its mean across the glass: 1 at the near edge to kSprayFarShare at the far one (fromNear: 0 near .. 1 far).
RR_FN float SpraySide(float fromNear) {
    return lerp(1.0f, kSprayFarShare, saturate(fromNear)) / (0.5f * (1.0f + kSprayFarShare));
}

// The integral of smoothstep(0, w, s') ds' from -infinity to s (m): w P(s / w), P(u) = u^3 - u^4 / 2 on [0, 1], u - 1/2 beyond.
RR_FN float SpraySmoothStepIntegral(float s, float w) {
    float u = s / w;
    if (u <= 0.0f) return 0.0f;
    if (u >= 1.0f) return w * (u - 0.5f);
    return w * u * u * u * (1.0f - 0.5f * u);
}

// The sweep at xFromNear (m from the near edge), averaged over the frame in which its front (m from the near edge) moved from
// frontPrev to front: the mean of smoothstep(0, kSpraySweepEdge, front' - xFromNear) over the fronts between, in closed form.
RR_FN float SpraySweep(float xFromNear, float front, float frontPrev) {
    float span = front - frontPrev;
    if (span < 1e-4f) return smoothstep(0.0f, kSpraySweepEdge, front - xFromNear);
    return (SpraySmoothStepIntegral(front - xFromNear, kSpraySweepEdge) - SpraySmoothStepIntegral(frontPrev - xFromNear, kSpraySweepEdge)) / span;
}

// uneven(x') = 0.3 + 1.4 smoothstep(0.3, 0.7, 0.6 N(x' / 4 cm) + 0.4 N(x' / 1.5 cm)) at glass point g: x' is g in the spray's frame,
// along its way (dir, unit) shrunk by the stretch, so a patch is kSprayStretch times as long as wide. Its mean is 1: the noise is
// symmetric about 0.5 and the smoothstep odd about it.
RR_FN float SprayUneven(float2 g, float2 dir, uint seed) {
    float2 p = float2(dot(g, dir) / kSprayStretch, dot(g, float2(-dir.y, dir.x)));
    float n = 0.6f * SheetValueNoise(p / kSprayPatchLarge, seed) + 0.4f * SheetValueNoise(p / kSprayPatchSmall, seed + 7u);
    return 0.3f + 1.4f * smoothstep(0.3f, 0.7f, n);
}

// The turbidity after a frame of dt (0..1), the exact solution over the frame of dw/dt = (1 - w) F / kSprayTurbidDepthUm -
// w / kSprayTurbidSeconds with the frame's impacts spread over it (impactUm = F dt: the splash's part of the flux laid, the slaps'
// water and the drops that joined, in um of depth), plus what a slap that covers the cell (cover, 0..1) churns at once. Under a steady
// flux it does not depend on the frame rate; an impact in a frame churns 1 - exp(-impactUm / kSprayTurbidDepthUm) of the clear surface,
// less what leaves within the frame.
RR_FN float SprayTurbidity(float w, float impactUm, float cover, float dt) {
    float churn = max(impactUm, 0.0f) / kSprayTurbidDepthUm; // e-folds of clear surface the impacts churn over the frame
    float clear = max(dt, 0.0f) / kSprayTurbidSeconds;       // e-folds of air that leave over it
    float held = churn / max(churn + clear, 1e-12f);         // what a steady flux like this frame's holds
    return saturate(held + (w - held) * exp(-(churn + clear)) + kSlapTurbidity * saturate(cover));
}

// A slap's shape at glass point g (no unit: its depth over the depth inside): an ellipse centred at c with the semi-axes `along`
// (on its way dir, unit) and `across` (m). Its edge is torn: the radius varies by +-6 % over 2-3 cm of edge (a noise around the
// unit circle, seamless, from the seed). Its rim stands kSlapRimGain times as deep within kSlapRimWidth of the edge, and the
// edge's cell is covered in proportion (cell: the sheet's cell size, m), so the laid water follows the torn line between cells.
RR_FN float SpraySlapShape(float2 g, float2 c, float2 dir, float along, float across, uint seed, float cell) {
    float2 q = g - c;
    float a = dot(q, dir) / along;
    float b = dot(q, float2(-dir.y, dir.x)) / across;
    float r = sqrt(a * a + b * b); // 1 on the untorn edge
    if (r > 1.0f + 0.5f * kSlapTear + cell / min(along, across)) return 0.0f;
    float ca = r > 1e-6f ? a / r : 1.0f;
    float sa = r > 1e-6f ? b / r : 0.0f;
    // The noise on a circle whose circumference is the edge's length in steps of kSlapTearScale.
    float ring = sqrt(0.5f * (along * along + across * across)) / kSlapTearScale;
    float edge = 1.0f + kSlapTear * (SheetValueNoise(float2(ca, sa) * ring, seed) - 0.5f);
    // Metres to the edge along the ray from the centre: the ellipse's radius in this direction per unit of r.
    float dist = (edge - r) * sqrt(ca * ca * along * along + sa * sa * across * across);
    float cover = saturate(dist / cell + 0.5f);
    float rim = lerp(kSlapRimGain, 1.0f, smoothstep(kSlapRimWidth - kSlapRimBlend, kSlapRimWidth + kSlapRimBlend, dist));
    return cover * rim;
}

RR_NAMESPACE_END

#endif
