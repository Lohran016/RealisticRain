#ifndef RR_SHEET_SURFACE_HLSLI
#define RR_SHEET_SURFACE_HLSLI
// The water sheet's surface as the eye reads it (the sheet plan, sections 5.1-5.3): its contact line, the rim the water piles up at
// it, the waves that run over it, and the roughness under the height map's texel that its impacts and its flow leave (SheetRoughness).
// shaders/splat.hlsl PSResolveHeight draws it into the water surface from the sheet's state read smooth (common/bspline.hlsli; its depth
// and the depth's gradient as the exact spline, SheetSplineRow); shaders/sheet.hlsl CSSheetWaves keeps the waves' clock;
// shaders/composite.hlsl draws the contact line's dark and bright bands in screen space (SheetLineBands) and spreads each sample of the
// sheet over the directions its sub-texel roughness refracts into (SheetRoughSpread). Compiled by the C++ compiler for the unit tests too
// (tests/test_sheet_surface.cpp). Units: depths and heights in mm, positions on the glass in mm (glass frame: x right, y up),
// velocities in m/s.
//
// A sheet of even depth is invisible: it shows only through its slopes, a deviation of (n - 1) x slope. What reads as water: a sharp
// contact line with a rim (a thin dark line beside a thin bright one, from the steep slope there), waves that run faster than the
// water with their crests across the flow, clear pockets, no grey veil. Still, isotropic noise reads as frosted glass or ice, and an
// even corrugation as reeded glass.
#include "common/compat.hlsli"
#include "common/random.hlsli"

RR_NAMESPACE_BEGIN

// ---- the contact line and its rim (plan 5.2)
RR_CONST float kSheetEdgeMm = 0.030f;          // h_e: the depth at which the sheet's contact line is drawn
RR_CONST float kSheetEdgeAaMm = 0.002f;        // the least half width of the line's antialiasing ramp, in depth
RR_CONST float kSheetRimShare = 0.8f;          // an advancing edge's rim: this share of the depth behind the line (a front's
                                               // capillary ridge stands 1.3-2 times the film's depth) ...
RR_CONST float kSheetRimReachMm = 1.5f;        // ... decaying over this distance from it (the capillary ridge, about 1.3 mm long)
RR_CONST float kSheetRimRecede = 0.25f;        // a receding edge keeps this share of an advancing one's rim
RR_CONST float kSheetRimAdvanceSpeed = 0.005f; // m/s toward thinner water at which an edge advances in full (a still edge recedes)
// How far behind the line the sheet's own depth stands (mm): a sheet cell. The B-spline of a step from a depth H to dry glass crosses
// h_e = 30 um some 4-6 mm out from the last wet cell's centre with a slope of 0.015-0.024 at 0.1-0.3 mm (the sheet's 4.5 mm cells), so
// one cell back along that slope reaches 0.5-1.0 H. A rim's reach (1.5 mm) back reached 0.4 H: the rims stayed a quarter of the depth.
RR_CONST float kSheetRimBehindMm = 4.5f;
// A rim grows on a film: from water this deep behind the line at most (mm, the solver's mobility cap). Deeper water at a line is a
// head or a blade's band, drawn by its own depth; a rim from it stood up to 0.6 mm over 1.5 mm, a lens past total internal reflection.
RR_CONST float kSheetRimFromMaxMm = 0.3f;
// The highest the sheet is drawn (mm): water deeper than about a millimetre does not stand on a windshield raked 12 deg from upright -
// it runs off as a rivulet's head (0.5-1 mm) within a fraction of a second (the solver sheds heads over 0.45 mm into drops). A blade's
// band at a stroke's end, 1.2-7 mm deep in the solver, was drawn 2.26 mm high (a puddle's height) with sides of 0.2-0.5 slope: a glassy
// lens that smeared the scene for 0.1-0.3 s at every stroke end (the review's R2V6). Flattened to this (SheetFlatten) its sides slope
// 0.1-0.2; a film of 0.3 mm is drawn as it is, a head of 0.45 mm at 0.446.
RR_CONST float kSheetDrawCapMm = 1.0f;

// How much of a texel the sheet covers: its contact line is the iso-line h_b = h_e of the smooth depth, antialiased over the depth's
// own change across the texel (hbWidth: fwidth of h_b) - never a threshold on a cell's value, whose square outline would show.
RR_FN float SheetContactCover(float hb, float hbWidth) {
    float w = max(hbWidth, kSheetEdgeAaMm);
    return smoothstep(kSheetEdgeMm - w, kSheetEdgeMm + w, hb);
}

// Distance (mm) from the contact line into the sheet: the depth over the line's, over the depth's slope (mm per mm); negative off it.
RR_FN float SheetEdgeDistance(float hb, float slope) { return (hb - kSheetEdgeMm) / max(slope, 1e-3f); }

// How far an edge advances (0..1): its water moving toward thinner water, down the depth's gradient (glass frame, mm per mm).
RR_FN float SheetAdvancing(float2 u, float2 gradHb) {
    float g = length(gradHb);
    float toward = g > 1e-9f ? -dot(u, gradHb) / g : 0.0f;
    return smoothstep(0.0f, kSheetRimAdvanceSpeed, toward);
}

// The rim (mm) at distance d (mm) from the line: water piled at an advancing front (1.3-2 times the depth there), a smaller one at a
// receding edge. The jump to h_e + rim over the line's antialiasing width is the steep slope the composite turns into the line's dark
// and bright edges. hIn: the sheet's depth behind the line (SheetDepthBehind), not the smooth depth at the line itself: the B-spline
// of 4.5 mm cells is only h_e = 30 um deep where it crosses the line, so a rim taken from it stayed at 15 um and the edge's slope at
// 0.02-0.05 (rain_lab spray_truck_80 and sheet_band_parked, the surface step) - no line to see.
RR_FN float SheetRim(float hIn, float d, float advancing) {
    return hIn * kSheetRimShare * exp(-max(d, 0.0f) / kSheetRimReachMm) * lerp(kSheetRimRecede, 1.0f, advancing);
}

// The sheet's depth (mm) behind the contact line (kSheetRimBehindMm), from the smooth depth hb (mm) d mm into the sheet and its slope
// (mm per mm), at most kSheetRimFromMaxMm: what piles up at the line is the water behind it.
RR_FN float SheetDepthBehind(float hb, float slope) { return min(hb + kSheetRimBehindMm * slope, kSheetRimFromMaxMm); }

// The same, no deeper than the water the spline's own cells hold there (peakMm: the deepest of the 4 x 4 cells it reads): a cell back
// along the slope at the line overshot a thin film's own depth - 54 um behind the edge of a 40 um film -, so the edges of 35-50 um
// films drew nearly full lines with a rim of a water they do not hold (the review's R4S-2).
RR_FN float SheetDepthBehindAt(float hb, float slope, float peakMm) { return min(SheetDepthBehind(hb, slope), max(peakMm, hb)); }

// The highest a body of water stands on the glass (mm) at contact angle theta (rad): a puddle's 2 l_c sin(theta / 2), l_c = 2.7 mm the
// capillary length - 2.26 mm at the glass's 49.5 deg. The drops' surface is flattened to it (shaders/splat.hlsl); so is the sheet's,
// whose bow-wave bands at a blade's stroke end held 6-34 mm in one or two cells (rain_lab spray_truck_80_wipers) and were drawn as
// ridges as tall as that, steeper than total internal reflection (slope 1.13).
RR_FN float SheetPuddleMm(float theta) { return 2.0f * 2.7f * sin(0.5f * theta); }

// Depth h (mm) flattened smoothly to the puddle height (mm): h / (1 + (h / puddle)^4)^(1/4), the drops' own limit. A 1 mm head stays at
// 0.99 mm (puddle 2.26 mm).
RR_FN float SheetFlatten(float h, float puddle) {
    float q = h / max(puddle, 1e-3f);
    return h / sqrt(sqrt(1.0f + q * q * q * q));
}

// ---- the contact line as the eye sees it (plan 5.6: a dark line beside a bright one, no feather; the reviews' R3S-5 and RV4-5)
// Where the water meets the glass its surface falls to the glass over a meniscus some (h_e + rim) / tan(theta) wide, theta the angle at
// which the water leaves the glass: tilted far enough over its outer part to show the dim cabin (total internal reflection from 48.6 deg)
// or a wide, displaced patch of the scene - a dark line. Inside it the rim, a cylindrical lens of the water piled at the line, maps the
// stretch of the scene its slopes sweep into its millimetre (SheetRimSweepPx): a few px of it on a thin film's rim, which then shows its own
// neighbourhood and vanishes, tens of px on a driven sheet's, a soft line of that stretch's average. Both are under a texel of the water surface
// (1.1 mm on High) and mostly under a pixel at 1080p: drawn through the surface alone they were a soft grey band as wide as the resolve's
// antialiasing ramp and the composite's filter (2-5 px, the review's R3S-5). The composite draws them in screen space from the distance
// to the line the resolve hands it (SheetLineCode, in the surface's core channel), measured along the line's normal on screen - on a pane
// seen at 45-60 deg the isotropic footprint put a 1 px band at 0.71-0.84 px and a 2 px band at 2.4-2.8 px across the line (the review's
// R4S-6) -: the dark band from the line inward, the bright one beyond it, each as wide as it is on screen held to 1-2 px and as strong as
// the share of a pixel it covers, box-filtered over the tap's own footprint. A meniscus of a tenth of a millimetre darkens a 1080p pixel
// by a tenth: drawn as 1 px at full strength from every edge of 40 um or more, each thin film's patch got a dark and a bright outline, a
// contour map in light rain (the review's RV4-5).
RR_CONST float kSheetLineRangeMm = 8.0f;       // the distance to the line is handed over within +- this (mm)
RR_CONST float kSheetLinePxMin = 1.0f;         // each band on screen: at least this (px) ...
RR_CONST float kSheetLinePxMax = 2.0f;         // ... and at most this
// tan of the angle the meniscus leaves the glass at: the receding contact angle, 25 deg (common/sheet_flux.hlsli kSheetDewetAngle: a
// draining sheet's edge recedes). A 40 um film's edge with its rim is a meniscus of 0.08-0.13 mm (0.1-0.15 px at 1080p and 1 m), a
// driven sheet's of 0.4-0.5 mm.
RR_CONST float kSheetMeniscusTan = 0.4663077f;

// The distance to the contact line (mm, positive into the sheet) as the resolve writes it into the surface's core channel (times its
// cover): 0.5 at the line, 1 from kSheetLineRangeMm inside on. The composite's edge softness reads the core and leaves water whose core
// is 0.5 or more unfeathered: the sheet's whole cover.
RR_FN float SheetLineCode(float d) { return saturate(0.5f + 0.5f * d / kSheetLineRangeMm); }
RR_FN float SheetLineDistance(float code) { return (2.0f * code - 1.0f) * kSheetLineRangeMm; }

// A line shows where the water ends: where the smooth depth crosses h_e with a slope (mm per mm) of kSheetLineSharpFullMm or more, none
// under kSheetLineSharpFromMm. A sheet that drains to h_e over a broad flat stretch has no edge there - its iso-line wanders through
// water that stands within micrometres of h_e -, and the distance SheetEdgeDistance gives it over its slope's floor (1e-3) put the
// whole stretch within the bands' reach: sheet_uniform_130 at 5.9 s, 275 000 texels in reach, 99 % of them at slopes of 1e-5 - 7e-5
// (2 700 at 4 s, none under 1e-3), a dark and a bright band 25-40 px wide across the pane (rain_lab, fix3b). A pass's edges have
// 85-97 % of their texels in reach at 1e-3 or more (spray_truck_80, pass + 0.12 to + 3 s). The distance the resolve hands over grows
// as the slope falls between the two (SheetLineReach): the bands thin out and vanish where the line stays.
RR_CONST float kSheetLineSharpFromMm = 3e-4f;
RR_CONST float kSheetLineSharpFullMm = 1e-3f;
RR_FN float SheetLineReach(float d, float slope) {
    return d / max(smoothstep(kSheetLineSharpFromMm, kSheetLineSharpFullMm, slope), 1e-3f);
}

// The meniscus's width (mm) where the water rises from the glass to hMeniscus mm (the composite: the sheet's own depth just behind the
// line - a rivulet's 0.3 mm, a thin film's 40 um - or the drawn rim at it, whichever stands higher).
RR_FN float SheetMeniscusMm(float hMeniscus) { return max(hMeniscus, 0.0f) / kSheetMeniscusTan; }

// How far the rim's lens sweeps the scene (px): the steepest slope of a rim of rimMm over the film's edge (the surface's height at the line
// less h_e), over its reach, times the screen's px of refraction per unit of slope (pxPerSlope). Its band shows that stretch averaged.
RR_FN float SheetRimSweepPx(float rimMm, float pxPerSlope) { return max(rimMm, 0.0f) / kSheetRimReachMm * max(pxPerSlope, 0.0f); }

// The dark and the rim's band's weights (x, y: 0..1) over a box of boxPx pixels centred dPx pixels into the sheet from its contact line
// (along the line's normal on screen): the dark band from the line inward, as wide as the meniscus on screen (meniscusPx) held to 1-2 px
// and as strong as the share of a pixel it covers where it is narrower than one; the rim's band beyond it, as wide as the rim's reach on
// screen (rimPx) held to 1-2 px, at rimShare (the composite: 1, its band showing what the rim's lens images, SheetRimSweepPx). Over the
// distance the dark band integrates to min(meniscusPx, 2) px of full darkness: a meniscus a tenth of a pixel wide darkens a tenth of one.
RR_FN float2 SheetLineBands(float dPx, float boxPx, float meniscusPx, float rimPx, float rimShare) {
    float dark = clamp(meniscusPx, kSheetLinePxMin, kSheetLinePxMax);
    float bright = clamp(rimPx, kSheetLinePxMin, kSheetLinePxMax);
    float h = 0.5f * max(boxPx, 0.05f);
    float lo = dPx - h, hi = dPx + h;
    float2 cover = float2(saturate((min(hi, dark) - max(lo, 0.0f)) / (2.0f * h)), saturate((min(hi, dark + bright) - max(lo, dark)) / (2.0f * h)));
    return cover * float2(saturate(meniscusPx), saturate(rimShare));
}

// ---- the waves (plan 5.3): driven, travelling, not decaying
// Crests drawn along fixed directions of the glass, the two nearest the local flow's taking turns (kSheetWaveClasses of them), each set
// carried rigidly along its own direction at one speed over the pane (CSSheetWaves). A pattern turned to every point's own flow, or
// carried at every point's own speed, comes apart: turned about the glass's origin a degree moves crests a metre away by a whole
// wavelength, and the sheet's speed changes by tens of percent per centimetre with its depth. The plan's two-phase advection (period
// 1 s, travel 2.5 times the local speed) would shear the pattern within each period by a displacement gradient T |grad c| of median
// 2.2 / 1.7 / 1.0 / 0.4 at pass + 0.4 / 0.8 / 1.5 / 3 s (rain_lab spray_truck_80, High 60 Hz, the sheet's cells over 0.1 mm; 39-87 %
// of them over 0.5) - crests bunched and torn every second, boiling glass. Every travel repeats after kSheetWaveLoopMm, a whole number
// of each lattice and wavelength below.
RR_CONST float kSheetWaveLoopMm = 8640.0f;
RR_CONST uint kSheetWaveClasses = 24u;         // 15 deg apart
RR_CONST float kSheetWaveSpeedMemory = 0.25f;  // s: the waves' speed follows the sheet's over this
RR_CONST float kSheetWaveEdgeMm = 4.0f;        // the waves fade out within this of the contact line
// The cap on the waves' slope: every crest is held under its share by its own bound (SheetCrestClass, SheetWaveLimit). At 0.2 the
// ripples' 45 um and the highest roll crest of 0.26 mm from trough to crest on its 18 mm wavelength fit together (a supremum their
// steepest points reach only where they meet; 77 px of refraction there at 1080p and 50 deg of vertical field of view, far from total
// internal reflection at 1.13). At 0.12 for the roll waves alone their crests' steepest slopes stood under 0.11, their 95th percentile
// 0.045 (the look step).
RR_CONST float kSheetWaveSlopeCap = 0.2f;
RR_CONST float kSheetRippleCapShare = 0.4f;    // the ripples take at most this share of it, the roll crests the rest

// Roll waves on the deeper sheet (Kapitza waves on a falling film: 20-24 mm at 15 Hz; humps of 0.1-0.3 mm on thicker films; a steep
// front and a long tail), at the kinematic speed of a film, between the 2 u of a shear film and the 3 u of a gravity film. Real roll
// waves are intermittent: humps that form, grow, merge and fade, each crest its own height, with flat film between them - 40-60 % of the
// film where the waves are developed, all of it where the film is thin or still - and their spacing varies (12-25 mm). Drawn as one
// continuous corrugation (every crest 0.35-1.35 of the amplitude, 18 mm +- 10 % apart, the pattern's autocorrelation 0.5-0.6 two
// wavelengths on, no flat film), they were the main thing on the near half: rows of shark-fin teeth 18 mm apart along every sharp edge,
// reeded glass, and they hid the drapes, holes and rivulets the solver makes (the review's RV3-1). (Packets of a few short crests on a
// lattice of sites, tried first, read as scattered stacks of bars - a barcode, not water.)
// Now the film decides first: the drive (the film's Reynolds number and the air's shear, SheetRollDrive) sets the crests' height and the
// share of them that stand at a time (the take), so waves grow where the film is thick and fast and the film between them stays flat.
// Then every crest is its own: it stands in humps along itself that form, taper and fade as it runs (a value noise of it along the crest
// and over its travel, over a threshold the take lowers), its height and its front's steepness are its own, and the phase drifts by most
// of a wavelength over a few centimetres, so that the crests' spacing wanders over 12-25 mm and no row lines up with the next.
// And it is a roll wave's hump, not a bar: drawn as straight, round-ended bars of even width, all locally parallel - length 20-34 mm,
// width 7-10 mm at the median, neighbours aligned 0.75-0.92 - the near half read as combed, and steep-fronted bar ends tore sharp scene
// edges into teeth (the review's RV4-7). Solitary humps on a draining film are horseshoes: their middle, the tallest, runs ahead and their
// wings trail and taper. So each hump tapers over a wavelength or more along the crest (kSheetRollSegmentWidth of the noise), its crest
// moves back along its wings as it lowers (the shape's phase warped as s^q, q from 1 at the hump's middle to 1 + kSheetRollBow at its
// ends: 3.4-3.8 mm back, its front widening there), the crests curve on their own (the phase's two noises vary across them too), and the
// steep fronts are the tallest crests' only (kSheetRollSteepLow .. High by the fourth power of the crest's height).
RR_CONST float kSheetRollLengthMm = 18.0f;     // the mean wavelength: the clock's step and the exposure are reckoned on it
RR_CONST float kSheetRollSpeedGain = 2.5f;     // crest speed over the water's (CSSheetWaves: the pane's water over kSheetRollFromMm,
                                               // its RMS speed weighted by depth)
// Cycles of two slow noises of one lattice that bend and move the crests (SheetCrestPhase): over this along the flow and this across it,
// both varying both ways. Across, neighbouring crests bend apart (over 120 mm some seven crests in a row bent alike: scallops in straight
// columns, the review's V9) and each crest curves on its own; along, their slope (up to 1.5 per lattice cell, typically 0.5-1) changes
// the local wavenumber by up to 0.044 per mm about 1 / 18: crests 12-26 mm apart. (At 1 cycle over 108 mm the spacing stayed within
// +- 10 %, the review's RV3-1.) Two noises from one set of corner hashes: one lattice's hashing, not two (the review's RV4-6).
RR_CONST float kSheetRollBend = 0.25f;
RR_CONST float kSheetRollDrift = 0.8f;
RR_CONST float kSheetRollPhaseAlongMm = 36.0f;
RR_CONST float kSheetRollPhaseAcrossMm = 40.0f;
RR_CONST float kSheetRollLoopCrests = 480.0f;  // crests in kSheetWaveLoopMm (8640 / 18): a crest keeps its own when the travel wraps
// The phase's steepest gradient (cycles per mm): sqrt((1 / 18 + 1.05 x 1.5 / 36)^2 + (1.05 x 1.5 / 40)^2).
RR_CONST float kSheetRollPhaseGrad = 0.1068269f;
RR_CONST float kSheetCrestClassFade = 0.25f;   // a crest of a class drawn at the class's weight w where its own draw u has w - u (1 - this)
                                               // over this: all of a class's crests at w = 1, none at 0, a share w of them between
// A crest's humps along it: a value noise along it over this lattice (mm) and over this travel (mm, 60 in kSheetWaveLoopMm), nothing under
// kSheetRollSegmentFrom (at full take; kSheetRollTakeShift higher per unit of take under 1) and whole kSheetRollSegmentWidth over it -
// humps 2-5 cm long, tapering along most of their length, that form and fade as they run. (On a 40 mm lattice the humps ran 4-10 cm: bars
// with an aspect of 3-4 at the median, the review's RV4-7. One noise for whether a crest stands and for its segments: two lattices, before,
// hashed twice as much.)
RR_CONST float kSheetRollSegmentMm = 18.0f;
RR_CONST float kSheetRollSegmentLifeMm = 144.0f;
RR_CONST float kSheetRollSegmentFrom = 0.30f;
RR_CONST float kSheetRollSegmentWidth = 0.55f;
RR_CONST float kSheetRollTakeShift = 0.60f;
RR_CONST float kSheetRollCrestLow = 0.7f;      // every crest's own height, times the amplitude: between these ...
RR_CONST float kSheetRollCrestHigh = 1.3f;
RR_CONST float kSheetRollSteepLow = 1.15f;     // ... and its shape: nearly a sinusoid on most crests (SheetRollShape's warp; p 1.5 or
RR_CONST float kSheetRollSteepHigh = 1.8f;     // less on six crests in seven), the steep front and long tail (the crest at 0.32 of the
                                               // wavelength) on the tallest
RR_CONST float kSheetRollBow = 0.8f;           // the hump's wings: its shape's phase warp at its ends (SheetCrestClass)
RR_CONST float kSheetCrestOverlap = 1.1892071f; // 2^(1/4): two classes' crests meet in a 4-norm, at most this much steeper than either
                                                // where they meet at their steepest; each crest's cap leaves room for it
// Amplitude (trough to crest of a crest of height 1): this share of the depth times the square root of the drive. Roll waves on a
// falling film stand 1.5-2.2 times its mean depth at their humps over a substrate of 0.6-0.8 times it, 0.7-1.6 times the depth from
// trough to crest at film Reynolds numbers 15-40 (Kapitza's wavy-laminar regime); a thin film the air shears carries waves of an RMS
// height about half its depth. 18 mm waves of h from trough to crest refract a median 4-12 px on 0.1-0.3 mm at 1080p and 50 deg of
// vertical field of view (the look step's physics_offset.py): the plan's 5-15 px for a driven sheet of 0.15-0.3 mm. The driven sheet of
// a pass (drive 0.46 at its median) carries crests of 0.9 h on the median, the close pass's (drive 1) up to the slope cap's.
RR_CONST float kSheetRollShare = 1.8f;
// ... from this depth on, in full from the next: the driven sheet of a pass (wet cells a median 0.095 / 0.125 / 0.113 mm at pass + 0.4 /
// 1.5 / 3 s; the plan's 0.10 / 0.20 mm drew it almost flat, the review's V2).
RR_CONST float kSheetRollFromMm = 0.04f;
RR_CONST float kSheetRollFullMm = 0.10f;
RR_CONST float kSheetRollCapMm = 0.30f;        // ... and at most this
// The share of the crests that stand: from this at the least drive (where the amplitude is nothing yet) to all at full drive, by the
// drive's square root. With the segments' gaps, 0.65-0.8 of the crests standing leave 46-54 % of a uniform sheet's 18 mm boxes flat (their
// peak-to-peak under a quarter of the 90th percentile's), all of them 17 % (patstats.py on the pattern alone, scratch fix3b).
RR_CONST float kSheetRollTakeFloor = 0.4f;
// The drive (0..1): a film that flows fast enough (its Reynolds number q / nu: waves begin on a falling film at a few and are developed
// past about 20, 4 q / nu = 80, Kapitza's wavy-laminar regime) or that the air shears hard enough (wind waves rise on a thin film under a
// skin friction of a few tenths of a pascal and more: the air outside its boundary layer at 10-30 m/s). The pass's driven sheet runs at
// Re 2-19 and 0.17-0.9 Pa (p10-p90 of the cells over 0.1 mm at pass + 1.5 s, rain_lab spray_truck_80, the film's own drive recovered
// from the solver's velocity; the close pass Re 12-83): with these thresholds its drive is a median 0.46 there, the close pass's whole,
// so the drive follows the film. With the look step's (Re 1-5, 0.3-1 Pa) it was whole over every sheet of a pass: one even corrugation.
RR_CONST float kSheetRollReFrom = 1.0f;
RR_CONST float kSheetRollReFull = 15.0f;
RR_CONST float kSheetRollShearFrom = 0.2f;     // Pa
RR_CONST float kSheetRollShearFull = 1.5f;     // Pa
RR_CONST float kSheetWaterNu = 1.0e-6f;        // m^2/s: water's kinematic viscosity
// And they must run: where the air holds the film up against gravity its kinematic waves stand still (common/sheet_flux.hlsli
// SheetWaveSpeedAlong) and their direction, which the crests are drawn across, turns every way over a few centimetres - swirls like a
// fingerprint (look step, rain_lab spray_truck_80). None under the first speed, in full from the second (m/s; the sheet's crests run at
// 0.1-0.2 m/s during a pass).
RR_CONST float kSheetRollRunFrom = 0.01f;
RR_CONST float kSheetRollRunFull = 0.03f;
// Capillary ripples: the capillary trains that run on and ahead of every roll hump's front, and the wind ripples a film the air shears
// carries (1-6 mm; RMS about half the depth on films under 40 um, Leng) - the texture of water streaming over a windshield at speed.
// Drawn over all the driven water, between the humps as on them, they filled the flat film between the humps (its share 0-6 % by the
// review's measure) with straight lines (the review's RV4-7); now they ride the humps' fronts only, from the trough ahead to just past
// the crest (SheetCrestClass's window, kSheetRippleFrontEnd), and the film between the humps stays flat. The shorter wind ripples a
// pixel cannot carry are the sheet's sub-texel roughness (SheetFlowSlope). Crests as the roll waves' (SheetCrestClass), at a capillary
// wavelength, sinusoidal, at the surface speed (twice the mean of a shear film). (A value noise of 4.5 mm cells, before, bent the view
// under 1 px for its height, and at 2 mm cells read as hammered glass: the surface step, the review's F5 and V3.)
RR_CONST float kSheetRippleLengthMm = 6.0f;    // mean wavelength (5.4 height texels on High: at 4 texels the composite's +-1 texel
                                               // differences kept 0.64 of their slope), 4.3-10.7 mm with its drift
RR_CONST float kSheetRippleBend = 0.2f;        // its phase's two noises (cycles) over one lattice along the flow and across it (mm)
RR_CONST float kSheetRippleDrift = 0.6f;
RR_CONST float kSheetRipplePhaseAlongMm = 12.0f;
RR_CONST float kSheetRipplePhaseAcrossMm = 16.0f;
RR_CONST float kSheetRippleLoopCrests = 1440.0f; // crests in kSheetWaveLoopMm (8640 / 6)
// The phase's steepest gradient (cycles per mm): sqrt((1 / 6 + 0.8 x 1.5 / 12)^2 + (0.8 x 1.5 / 16)^2).
RR_CONST float kSheetRipplePhaseGrad = 0.2770128f;
RR_CONST float kSheetRippleSegmentMm = 16.0f;  // its segments: a value noise over this lattice along it and over this travel (mm, 180 in
RR_CONST float kSheetRippleSegmentLifeMm = 48.0f; // the loop), nothing under the first threshold, whole from the width over it -
RR_CONST float kSheetRippleSegmentFrom = 0.30f; // ripples a centimetre or two long that come and go
RR_CONST float kSheetRippleSegmentWidth = 0.35f;
RR_CONST float kSheetRippleCrestLow = 0.8f;    // a ripple crest's own height, times the amplitude
RR_CONST float kSheetRippleCrestHigh = 1.2f;
// The ripples' window on a roll hump (SheetCrestClass): sin^2 from its trough ahead over this share of its wavelength - its front and its
// crest, which stands at 0.32-0.64 of it (the steepest front, the gentlest along a hump's wings) -, so its steepest change along the flow
// is pi over this per wavelength.
RR_CONST float kSheetRippleFrontEnd = 0.8f;
RR_CONST float kSheetRippleSpeedGain = 2.0f;
RR_CONST float kSheetRippleShare = 0.6f;       // amplitude (trough to crest): this share of the depth ...
RR_CONST float kSheetRippleCapMm = 0.045f;     // ... at most this on a sheet of twice kSheetRippleThinMm and more (its crests' bound,
                                               // 1.179 per mm of amplitude, fits the ripples' share of the cap with two classes' room) ...
// ... and on a film under kSheetRippleThinMm at most this: a thin smooth film shows under 2 px of refraction (the plan's 5.6), a slope
// of 0.0064 at 1080p (2 / (0.333 x 935)); 5 um on a ripple crest's steepest bound is 0.0059.
RR_CONST float kSheetRippleThinCapMm = 0.005f;
RR_CONST float kSheetRippleThinMm = 0.05f;
// ... where the air outside the boundary layer runs faster than this (m/s; in full from twice it: capillary wind ripples rise on a water
// film from a few m/s of air, a skin friction of some 0.05 Pa) or the roll waves' drive is up (their capillary trains: SheetRollDrive),
// whichever is more. At 8-10 m/s alone they were off on a fifth of a pass's driven sheet and partly on most of the rest (its recovered
// skin friction 0.17-0.9 Pa, p10-p90 at pass + 1.5 s, an outer air of 7-16 m/s) ...
RR_CONST float kSheetRippleAir = 4.0f;
RR_CONST float kSheetRippleMinSpeed = 0.005f;  // ... and the water moves (m/s; in full from twice this)
// A pattern carried more than half its wavelength in a frame is seen running backward, strobing or boiling, not travelling: the
// ripples' 2 mm cells moved 31 % of their power past that at 60 Hz, the roll waves 0.59 of a wavelength a frame at 15 Hz in slow
// motion (the review's V3). A frame shows a wave kind as its exposure keeps it, a box over the frame's travel D along its direction:
// sinc(pi D / lambda) of a wave of length lambda, 0.86 at kSheetWaveStepMax, faded out from kSheetWaveStrobeFrom to half a wavelength.
// The ripples' clock carries their true travel (SheetRippleFrameStep) and the resolve draws them at what that exposure keeps: capped at
// 1.8 mm a frame they crawled at the cap times the frame rate, 0.027-0.108 m/s at 15-60 Hz, slower than the water they ride (0.11-0.31
// m/s), at 0.858 of their height where the true travel's exposure keeps 0-0.74 (the review's R4S-1); now they fade where a frame cannot
// show them, and what fades is the sheet's sub-texel roughness (SheetRippleFadedSlope), a blur, not a slowed pattern. The roll waves'
// clock carries their true travel, up to
// kSheetRollExposureMax times that, and the resolve draws them at as many times within the frame's travel and averages them: at 15 Hz
// they still outrun the water, smeared along their way instead of slowed down (the review's RV5: capped at 0.3 wavelength a frame they
// ran 0.081 m/s at 15 Hz, slower than the water's 0.12 at pass + 0.4 s). Two samples: 0.16 m/s at 15 Hz, 0.32 at 30 Hz. Up to four, in a
// loop, the resolve held twice the registers (24 against 12 before this step's waves; 17 with the second sample under a branch) and
// cost 0.12-0.22 ms over fix3c's at High 60 where it drew one (rain_lab, fix3b).
RR_CONST float kSheetWaveStepMax = 0.3f;       // of a wavelength per frame (per exposure sample, for the roll waves)
RR_CONST float kSheetWaveStrobeFrom = 0.35f;   // of a wavelength per frame (the fade stays as a guard)
RR_CONST uint kSheetRollExposureMax = 2u;

// A lattice corner's hash for the waves' value noises: the corner mixed by two odd multipliers and the salt, then one xorshift-multiply-
// xorshift round - enough to decorrelate neighbouring corners, two thirds of rr_hash's work on 16 of them a crest class (the review's RV4-6).
RR_FN uint SheetLatticeHash(uint x, uint y, uint salt) {
    uint h = (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ salt;
    h ^= h >> 16u;
    h *= 0x7FEB352Du;
    return h ^ (h >> 15u);
}

// Value noise in 0..1 (Hermite-smooth) on a lattice of unit cells, periodic along x with `period` cells (0: not). p must be positive
// (the callers offset it). Its slope is at most 1.5 per cell along each axis.
RR_FN float SheetNoise(float2 p, uint period, uint salt) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    uint x0 = (uint)i.x, x1 = x0 + 1u, y0 = (uint)i.y, y1 = y0 + 1u;
    if (period > 0u) {
        x0 %= period;
        x1 %= period;
    }
    float a = rr_unorm(SheetLatticeHash(x0, y0, salt));
    float b = rr_unorm(SheetLatticeHash(x1, y0, salt));
    float c = rr_unorm(SheetLatticeHash(x0, y1, salt));
    float d = rr_unorm(SheetLatticeHash(x1, y1, salt));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Two value noises of the same lattice from one set of corner hashes (x from each hash's high half, y from its low half): each in 0..1
// with steps of 1/65536, its slope at most 1.5 per cell along each axis, periodic along x with `period` cells (0: not); p positive.
RR_FN float2 SheetNoisePair(uint h) { return float2((float)(h >> 16u), (float)(h & 0xFFFFu)) * (1.0f / 65536.0f); }
RR_FN float2 SheetNoise2(float2 p, uint period, uint salt) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    uint x0 = (uint)i.x, x1 = x0 + 1u, y0 = (uint)i.y, y1 = y0 + 1u;
    if (period > 0u) {
        x0 %= period;
        x1 %= period;
    }
    float2 a = SheetNoisePair(SheetLatticeHash(x0, y0, salt));
    float2 b = SheetNoisePair(SheetLatticeHash(x1, y0, salt));
    float2 c = SheetNoisePair(SheetLatticeHash(x0, y1, salt));
    float2 d = SheetNoisePair(SheetLatticeHash(x1, y1, salt));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// The roll waves' shape over one wavelength, s in [0, 1): 0 at the trough ahead (s = 0) and behind (s = 1), 1 at the crest. The phase is
// warped as s' = 1 - (1 - s)^p: p = 1 a sinusoid, p = 1.8 a steep front ahead (the crest at s = 0.32) and a long tail. Its slope is 0
// at both troughs and its curvature finite there: the old warp s^0.6 had a corner at every trough (its slope 35 % of its peak 1.8 um past
// it, 55 % at 18 um: through the composite's +-1 texel differences the refracted picture jumped 8-11 px within a texel there, every 18 mm,
// the strongest fold line of the wave; the review's R3S-4).
RR_FN float SheetRollShape(float s, float p) { return 0.5f - 0.5f * cos(6.2831853f * (1.0f - pow(saturate(1.0f - s), p))); }

// The shape's steepest slope per wavelength, bounded: pi p v^(1 - 1/p) |sin 2 pi v|, v = (1 - s)^p, peaks at v = 0.75-0.77 on the front
// for p in [1, 2] (and stays under 0.5^(1 - 1/p) on the tail), so pi p 0.8^(1 - 1/p) holds it: pi at p = 1, 5.12 against 5.00 at 1.8.
RR_FN float SheetRollShapeSlope(float p) { return 3.14159265f * p * pow(0.8f, 1.0f - 1.0f / p); }

// The same for the shape along a hump's wings, its phase warped as s^q (q in [1, 1.8]): the crest moves back (to 0.53 of the wavelength
// at p = 1.8, q = 1.8), the front widens and the tail steepens. For p from 1.5 on the warp leaves the steepest slope under the shape's own
// (0.77-0.98 of it at q 1.2-1.8: the gentler front); toward a sinusoid the tail takes over (1.59 at p = 1, q = 1.8): 1 + 0.75 (q - 1) for
// a sinusoid, nothing from p = 1.5 on, linear between, holds it (warpslope.py, scratch fix4b; the unit tests scan p in [1, 1.8] and q).
RR_FN float SheetRollWarpSlope(float p, float q) {
    return SheetRollShapeSlope(p) * max(1.0f, 1.0f + 0.75f * (q - 1.0f) * saturate((1.5f - p) / 0.5f));
}

// The shape's mean over a wavelength at p = kSheetRollSteepHigh (0.5 at p = 1; the unit tests check it). The drawn humps keep it: they
// stand on the solver's depth, a substrate between them, as the 0.6-0.8 h substrate of real roll waves.
RR_CONST float kSheetRollMean = 0.39996f;

// Direction of class j (unit, glass frame).
RR_FN float2 SheetWaveDirection(uint j) {
    float a = 6.2831853f * (float)j / (float)kSheetWaveClasses;
    return float2(cos(a), sin(a));
}

// The two classes nearest the direction of flow u (m/s; straight down when it has none) and the second one's weight (smooth: the
// first's is 1 minus it): the turn from one class to the next over the middle kSheetWaveTurnShare of the angle between them, so that a
// flow within 3.75 deg of a class's direction - half of all directions - draws that class alone, half the crests' cost there (the review's
// RV4-6); the crests' own bends (+-10-20 deg) hide that they keep its direction.
RR_CONST float kSheetWaveTurnShare = 0.5f;
struct SheetWavePair {
    uint ja;
    uint jb;
    float wb;
};
RR_FN SheetWavePair SheetWaveClassesOf(float2 u) {
    float2 v = dot(u, u) > 1e-18f ? u : float2(0.0f, -1.0f);
    float t = atan2(v.y, v.x) * ((float)kSheetWaveClasses / 6.2831853f) + (float)kSheetWaveClasses; // in [classes / 2, 3 classes / 2]
    float i = floor(t);
    SheetWavePair p;
    p.ja = (uint)i % kSheetWaveClasses;
    p.jb = (p.ja + 1u) % kSheetWaveClasses;
    p.wb = smoothstep(0.5f - 0.5f * kSheetWaveTurnShare, 0.5f + 0.5f * kSheetWaveTurnShare, t - i);
    return p;
}

// How fast a class's weight changes along the glass (per mm) where the crests' direction turns by gradAngle (rad per mm): the smoothstep's
// slope is at most 1.5 over kSheetWaveTurnShare per class, kSheetWaveClasses / 2 pi classes a radian.
RR_FN float SheetWaveWeightGrad(float gradAngle) { return 1.5f / kSheetWaveTurnShare * ((float)kSheetWaveClasses / 6.2831853f) * gradAngle; }

// What makes a kind of crests (SheetCrestClass): its mean wavelength (mm); its phase's two noises (cycles) over one lattice along the flow
// and across it (mm); its crests in kSheetWaveLoopMm; its humps' lattice along a crest and over the travel (mm), their threshold at full
// take, how far the threshold rises per unit of take under 1, and their taper's width (on the value noise); the phase's steepest gradient
// (cycles per mm), for the crests' bounds; its crests' heights and shapes (SheetRollShape's warp); the warp of a hump's wings
// (kSheetRollBow); a salt of its own. Every lattice and life along the flow is a whole number of times in kSheetWaveLoopMm.
struct SheetCrestKind {
    float lengthMm;
    float bend, drift, phaseAlongMm, phaseAcrossMm;
    float loopCrests;
    float segmentMm, segmentLifeMm, segmentFrom, takeShift, segmentWidth;
    float phaseGrad;
    float crestLow, crestHigh, steepLow, steepHigh;
    float bow;
    uint salt;
};
RR_CONST SheetCrestKind kSheetRollKind = {kSheetRollLengthMm, kSheetRollBend, kSheetRollDrift, kSheetRollPhaseAlongMm, kSheetRollPhaseAcrossMm,
                                          kSheetRollLoopCrests, kSheetRollSegmentMm, kSheetRollSegmentLifeMm, kSheetRollSegmentFrom,
                                          kSheetRollTakeShift, kSheetRollSegmentWidth, kSheetRollPhaseGrad, kSheetRollCrestLow, kSheetRollCrestHigh,
                                          kSheetRollSteepLow, kSheetRollSteepHigh, kSheetRollBow, 0x3C6EF372u};
RR_CONST SheetCrestKind kSheetRippleKind = {kSheetRippleLengthMm, kSheetRippleBend, kSheetRippleDrift, kSheetRipplePhaseAlongMm,
                                            kSheetRipplePhaseAcrossMm, kSheetRippleLoopCrests, kSheetRippleSegmentMm, kSheetRippleSegmentLifeMm,
                                            kSheetRippleSegmentFrom, 0.0f, kSheetRippleSegmentWidth, kSheetRipplePhaseGrad, kSheetRippleCrestLow,
                                            kSheetRippleCrestHigh, 1.0f, 1.0f, 0.0f, 0x85EBCA6Bu};

// A class's own salt.
RR_FN uint SheetClassSalt(uint j, SheetCrestKind k, uint salt) { return rr_hash(salt ^ k.salt ^ (j * 0x9E3779B9u + 0x7F4A7C15u)); }

// A crest kind's phase of class j at glass point g (mm), carried `travel` mm along it: whole numbers at the troughs, falling along the
// class's direction (the steep fronts ahead), bent and drifting by its two noises.
RR_FN float SheetCrestPhase(float2 g, uint j, float travel, SheetCrestKind k, uint salt) {
    float2 e = SheetWaveDirection(j);
    float a = dot(g, e) - travel + 2.0f * kSheetWaveLoopMm; // along the class (periodic, carried), kept positive
    float b = dot(g, float2(-e.y, e.x)) + 0.5f * kSheetWaveLoopMm; // across it, kept positive
    uint cs = SheetClassSalt(j, k, salt);
    float2 n = SheetNoise2(float2(a / k.phaseAlongMm, b / k.phaseAcrossMm), (uint)(kSheetWaveLoopMm / k.phaseAlongMm), cs);
    return -a / k.lengthMm + k.bend * n.x + k.drift * n.y + rr_unorm(cs);
}
RR_FN float SheetRollPhase(float2 g, uint j, float travel, uint salt) { return SheetCrestPhase(g, j, travel, kSheetRollKind, salt); }
RR_FN float SheetRipplePhase(float2 g, uint j, float travel, uint salt) { return SheetCrestPhase(g, j, travel, kSheetRippleKind, salt); }

// How fast a hump's progress along its crest (u, SheetCrestClass) changes (per mm) at most: the noise's 1.5 per lattice cell and the
// threshold moving with the take, over the taper's width.
RR_FN float SheetHumpGrad(SheetCrestKind k, float takeGrad) { return (1.5f / k.segmentMm + k.takeShift * takeGrad) / k.segmentWidth; }

// A crest's bound across the flow per mm of amplitude and of its height, from how fast its hump's progress changes (uGrad, per mm): the
// taper's smoothstep (1.5 per unit of progress) and the wings' warp moving the shape under it - the shape's change with q at most its
// steepest slope over e, q changing by 2 bow (1 - u) per unit of progress u, under the taper u^2 (3 - 2u): together at most 0.52 bow
// (kSheetBowEnvelope, the most of 2 u^2 (3 - 2u)(1 - u)).
RR_CONST float kSheetBowEnvelope = 0.51993f;
RR_FN float SheetCrestAcross(SheetCrestKind k, float p, float uGrad) {
    return uGrad * (1.5f + kSheetBowEnvelope * k.bow * SheetRollShapeSlope(p) / 2.7182818f);
}

// A crest kind's crests of class j at glass point g (mm), carried `travel` mm along it: x the fourth power of the height (mm^4) of the crest
// the point lies on, for the 4-norm in which the two classes' crests meet (SheetCrestWaves); y the window in which capillary ripples ride
// its hump's front (0..1: kSheetRippleFrontEnd). amp: the amplitude (mm, from trough to crest of a crest of height 1) and how fast it
// changes along the glass (ampGrad, mm per mm); take: the share of the crests that stand here and how fast it changes (takeGrad, per mm);
// weight: the class's weight in the crests' direction here (kSheetCrestClassFade) and how fast it changes (weightGrad, per mm); slopeCap:
// the slope each crest may take. Every crest is scaled under that by its own bound - its shape's steepest slope with its wings' warp over
// the phase's steepest gradient, its hump's taper and warp along it, the amplitude's and the weight's change along the glass -, so that
// low, gentle crests keep their height and only tall, steep ones are held down; the scale is the crest's own, from trough to trough, where
// its shape and slope are 0.
RR_FN float2 SheetCrestClass(float2 g, uint j, float travel, SheetCrestKind k, float amp, float ampGrad, float take, float takeGrad, float weight,
                             float weightGrad, float slopeCap, uint salt) {
    if (!(amp > 0.0f) || !(take > 0.0f) || !(weight > 0.0f)) return float2(0.0f, 0.0f);
    float2 e = SheetWaveDirection(j);
    float b = dot(g, float2(-e.y, e.x)) + 0.5f * kSheetWaveLoopMm; // across the class, kept positive
    uint cs = SheetClassSalt(j, k, salt);
    float phase = SheetCrestPhase(g, j, travel, k, salt);
    float crest = floor(phase);
    // (the crest's number within the loop: a wrap of the travel moves the phase by exactly the kind's crests in the loop)
    uint n = (uint)(crest - k.loopCrests * floor(crest / k.loopCrests));
    uint hc = rr_hash(n * 0xC2B2AE35u ^ cs ^ 0x3C6EF372u);
    // Its own draws from one hash: whether the class's weight picks it (low half; a hash, so first) and its height (high half).
    float2 draw = SheetNoisePair(hc);
    float picked = saturate((weight - draw.y * (1.0f - kSheetCrestClassFade)) / kSheetCrestClassFade);
    if (!(picked > 0.0f)) return float2(0.0f, 0.0f);
    // Its humps along it: a value noise of its own along it and over its travel (periodic over the loop, so a wrap of the travel keeps
    // them) over a threshold the take lowers; u their progress from an end (0) to whole (1).
    float from = k.segmentFrom + k.takeShift * (1.0f - saturate(take));
    float u = saturate((SheetNoise(float2(travel / k.segmentLifeMm, b / k.segmentMm), (uint)(kSheetWaveLoopMm / k.segmentLifeMm), hc ^ 0x85EBCA77u) -
                        from) / k.segmentWidth);
    if (!(u > 0.0f)) return float2(0.0f, 0.0f);
    float envelope = u * u * (3.0f - 2.0f * u) * picked;
    // Its own height and shape: the steep front only on the tallest crests; the wings' warp moves the crest back as the hump lowers.
    float height = lerp(k.crestLow, k.crestHigh, draw.x);
    float t = draw.x * draw.x;
    float steep = lerp(k.steepLow, k.steepHigh, t * t);
    float q = 1.0f + k.bow * (1.0f - u) * (1.0f - u);
    // Its bound (per mm of amplitude): along the phase's gradient the warped shape's steepest slope, across it the hump's taper and warp
    // (SheetCrestAcross), with the amplitude's and the class weight's change along the glass.
    float wp = SheetRollWarpSlope(steep, 1.0f + k.bow) * k.phaseGrad;
    float across = SheetCrestAcross(k, steep, SheetHumpGrad(k, takeGrad));
    float bound = height * (ampGrad + amp * (weightGrad / kSheetCrestClassFade + sqrt(wp * wp + across * across)));
    float scale = min(1.0f, slopeCap / max(bound, 1e-9f));
    float s0 = phase - crest; // 0..1
    float hump = scale * amp * envelope * height * SheetRollShape(pow(abs(s0), q), steep);
    // The ripples' window: from the trough ahead over the front to past the crest (kSheetRippleFrontEnd of the wavelength).
    float front = sin(3.14159265f * saturate(s0 / kSheetRippleFrontEnd));
    return float2(hump * hump * hump * hump, envelope * front * front);
}

// How fast the ripples' window on the roll humps changes along the glass (per mm) at most, where the roll waves' take changes by takeGrad
// and their class weight by weightGrad (per mm): its sin^2 over the front (pi per kSheetRippleFrontEnd of a wavelength) along the phase's
// gradient, and the hump's envelope along the crest.
RR_FN float SheetRippleWindowGrad(float takeGrad, float weightGrad) {
    return 3.14159265f / kSheetRippleFrontEnd * kSheetRollPhaseGrad + 1.5f * SheetHumpGrad(kSheetRollKind, takeGrad) + weightGrad / kSheetCrestClassFade;
}

// The steepest slope a crest of kind k can have here (per mm of amplitude, before its cap), its tallest at its steepest: the caps'
// budget (SheetWaveLimit).
RR_FN float SheetCrestBound(SheetCrestKind k, float amp, float ampGrad, float takeGrad, float weightGrad) {
    float wp = SheetRollWarpSlope(k.steepHigh, 1.0f + k.bow) * k.phaseGrad;
    float across = SheetCrestAcross(k, k.steepHigh, SheetHumpGrad(k, takeGrad));
    return k.crestHigh * (ampGrad + amp * (weightGrad / kSheetCrestClassFade + sqrt(wp * wp + across * across)));
}

// What drives roll waves (0..1) on depth hb (mm) flowing at `speed` (m/s) under an air shear of `shear` (Pa) with its kinematic waves
// running at `run` (m/s): the film's Reynolds number or the air's shear, whichever drives more, where the waves run.
RR_FN float SheetRollDrive(float hb, float speed, float shear, float run) {
    float re = 1e-3f * hb * speed / kSheetWaterNu;
    float drive = max(smoothstep(kSheetRollReFrom, kSheetRollReFull, re), smoothstep(kSheetRollShearFrom, kSheetRollShearFull, shear));
    return drive * smoothstep(kSheetRollRunFrom, kSheetRollRunFull, run);
}

// Roll-wave amplitude (mm, trough to crest of a crest of height 1) on depth hb (mm) under drive `drive` (SheetRollDrive), d mm from the
// contact line.
RR_FN float SheetRollAmplitude(float hb, float drive, float d) {
    float a = min(kSheetRollShare * hb * smoothstep(kSheetRollFromMm, kSheetRollFullMm, hb), kSheetRollCapMm);
    return a * sqrt(saturate(drive)) * smoothstep(0.0f, kSheetWaveEdgeMm, d);
}

// The share of the roll waves' crests that stand under drive `drive`.
RR_FN float SheetRollTake(float drive) { return lerp(kSheetRollTakeFloor, 1.0f, sqrt(saturate(drive))); }

// Ripple amplitude (mm, trough to crest of a crest of height 1) on depth hb (mm) moving at `speed` (m/s) under air running at `air` (m/s,
// outside the boundary layer) where the roll waves' drive is `rollDrive` (SheetRollDrive), d mm from the contact line.
RR_FN float SheetRippleAmplitude(float hb, float speed, float air, float rollDrive, float d) {
    float cap = lerp(kSheetRippleThinCapMm, kSheetRippleCapMm, smoothstep(kSheetRippleThinMm, 2.0f * kSheetRippleThinMm, hb));
    float drive = max(smoothstep(kSheetRippleAir, 2.0f * kSheetRippleAir, air), saturate(rollDrive));
    return min(kSheetRippleShare * hb, cap) * drive * smoothstep(kSheetRippleMinSpeed, 2.0f * kSheetRippleMinSpeed, speed) *
           smoothstep(0.0f, kSheetWaveEdgeMm, d);
}

// What a frame shows of a wave kind of wavelength `lengthMm` that its clock carried `stepMm` this frame (0..1; kSheetWaveStrobeFrom).
RR_FN float SheetWaveSteady(float stepMm, float lengthMm) {
    float x = abs(stepMm) / max(lengthMm, 1e-3f);
    float px = 3.14159265f * x;
    float exposure = px > 1e-4f ? sin(px) / px : 1.0f;
    return max(exposure, 0.0f) * (1.0f - smoothstep(kSheetWaveStrobeFrom, 0.5f, x));
}

// What the waves at a point need.
struct SheetWaveInput {
    float2 g;           // the glass point (mm)
    float2 u;           // the direction the crests run in (m/s: the film's kinematic waves' velocity, common/sheet_flux.hlsli SheetDriveFlow)
    float ampRoll;      // amplitudes (mm): SheetRollAmplitude (at what the frame's exposure keeps of it), SheetRippleAmplitude
    float ampRipple;
    float gradRoll;     // how fast they change along the glass (|grad|, mm per mm)
    float gradRipple;
    float take;         // the share of the roll waves' crests that stand (SheetRollTake) ...
    float gradTake;     // ... and how fast it changes (per mm)
    float gradAngle;    // how fast the flow's direction turns (|grad theta|, rad per mm)
    float travelRoll;   // how far each kind has run (mm, CSSheetWaves)
    float travelRipple;
    uint salt;
};
struct SheetWaveOut {
    float height;        // mm
    float window;        // where the ripples ride the roll humps' fronts (0..1, SheetCrestClass)
    float rippleCap;     // the slope each ripple crest may take here: their share of the cap, with room for two crests that meet
    float rollCap;       // the slope each roll crest may take here: the cap less what the ripples can take, the same room
    SheetWavePair pair;  // the two classes nearest the crests' direction (the crests take them from here)
};

// The caps (height 0): each kind's crests are held by their own bounds under these (SheetCrestClass) - the ripples under their share of
// kSheetWaveSlopeCap, as their window on the humps can make them at the most, the roll waves under what the ripples can take here leaves
// (all of the cap where a frame shows no ripples). Cheap, from the amplitudes and their gradients, before the waves are drawn.
RR_FN SheetWaveOut SheetWaveLimit(SheetWaveInput w) {
    SheetWaveOut o;
    o.pair = SheetWaveClassesOf(w.u);
    float turn = SheetWaveWeightGrad(w.gradAngle);
    o.rippleCap = kSheetRippleCapShare * kSheetWaveSlopeCap / kSheetCrestOverlap;
    float windowGrad = SheetRippleWindowGrad(w.gradTake, turn);
    float ripples = w.ampRipple > 0.0f ? min(SheetCrestBound(kSheetRippleKind, w.ampRipple, w.gradRipple + w.ampRipple * windowGrad, 0.0f, turn), o.rippleCap)
                                       : 0.0f;
    o.rollCap = (kSheetWaveSlopeCap - kSheetCrestOverlap * ripples) / kSheetCrestOverlap;
    o.height = 0.0f;
    o.window = 0.0f;
    return o;
}

// A crest kind's height (mm, x) and the ripples' window on its humps (y): the two classes c nearest the crests' direction take turns - a
// share of each class's crests by its weight (kSheetCrestClassFade), so that as many crests stand, as high, across the turn and each keeps
// its own direction (blended, the two classes' crests crossed each other at half height: a lattice where they beat) -, their humps merged by
// a 4-norm, their windows by the larger, carried `travel` mm.
RR_FN float2 SheetCrestWaves(SheetWaveInput w, SheetWavePair c, SheetCrestKind k, float amp, float ampGrad, float take, float takeGrad,
                             float slopeCap, float travel) {
    float wa = 1.0f - c.wb, wb = c.wb;
    float turn = SheetWaveWeightGrad(w.gradAngle);
    float2 a = SheetCrestClass(w.g, c.ja, travel, k, amp, ampGrad, take, takeGrad, wa, turn, slopeCap, w.salt);
    float2 b = SheetCrestClass(w.g, c.jb, travel, k, amp, ampGrad, take, takeGrad, wb, turn, slopeCap, w.salt);
    return float2(sqrt(sqrt(a.x + b.x)), max(a.y, b.y));
}

// The roll waves' height (mm) carried `travel` mm and the ripples' window on their humps; the ripples' height at their clock in that
// window (0..1): its change along the glass counts in their bound with their amplitude's.
RR_FN float2 SheetRollWaves(SheetWaveInput w, SheetWaveOut o, float travel) {
    return SheetCrestWaves(w, o.pair, kSheetRollKind, w.ampRoll, w.gradRoll, w.take, w.gradTake, o.rollCap, travel);
}
RR_FN float SheetRippleWaves(SheetWaveInput w, SheetWaveOut o, float window) {
    float windowGrad = SheetRippleWindowGrad(w.gradTake, SheetWaveWeightGrad(w.gradAngle));
    return SheetCrestWaves(w, o.pair, kSheetRippleKind, w.ampRipple * window, w.gradRipple * window + w.ampRipple * windowGrad, 1.0f, 0.0f, o.rippleCap,
                           w.travelRipple).x;
}

// The waves at a point, capped, at the clocks' travels: the roll waves and the ripples on their fronts.
RR_FN SheetWaveOut SheetWaves(SheetWaveInput w) {
    SheetWaveOut o = SheetWaveLimit(w);
    float2 roll = w.ampRoll > 0.0f ? SheetRollWaves(w, o, w.travelRoll) : float2(0.0f, 0.0f);
    o.window = roll.y;
    o.height = roll.x + (w.ampRipple > 0.0f && roll.y > 0.0f ? SheetRippleWaves(w, o, roll.y) : 0.0f);
    return o;
}

// The waves' clock: what a kind has run (mm, kept under kSheetWaveLoopMm) after `stepMm` more.
RR_FN float SheetWaveCarry(float travel, float stepMm) {
    float t = travel + stepMm;
    return t - kSheetWaveLoopMm * floor(t / kSheetWaveLoopMm);
}

// The same after `seconds` more of the sheet's time at `speed` (m/s).
RR_FN float SheetWaveTravel(float travel, float speed, float seconds) { return SheetWaveCarry(travel, 1000.0f * speed * seconds); }

// How far the ripples' clock carries them in a frame of `seconds` of the sheet's time at `speed` (m/s): their true travel (mm); the resolve
// draws them at what a frame's exposure keeps of it (SheetWaveSteady) and spreads what it loses (SheetRippleFadedSlope).
RR_FN float SheetRippleFrameStep(float speed, float seconds) { return 1000.0f * max(speed, 0.0f) * max(seconds, 0.0f); }

// The roll waves' step in a frame (mm): their true travel, up to kSheetRollExposureMax exposure samples of kSheetWaveStepMax of their
// mean wavelength each (0.6 wavelengths: 0.16 m/s at 15 Hz).
RR_FN float SheetRollFrameStep(float speed, float seconds) {
    return min(1000.0f * max(speed, 0.0f) * max(seconds, 0.0f), (float)kSheetRollExposureMax * kSheetWaveStepMax * kSheetRollLengthMm);
}

// The exposure samples a frame's roll step needs (1..kSheetRollExposureMax): each covers at most kSheetWaveStepMax of the mean wavelength.
RR_FN uint SheetRollExposureSamples(float stepMm) {
    return (uint)clamp(ceil(abs(stepMm) / (kSheetWaveStepMax * kSheetRollLengthMm) - 1e-3f), 1.0f, (float)kSheetRollExposureMax);
}

// The travel of exposure sample k of `samples` in a frame whose clock ran `stepMm` up to `travel`: the samples' middles (mm).
RR_FN float SheetRollExposureTravel(float travel, float stepMm, uint k, uint samples) {
    return SheetWaveCarry(travel, -stepMm * ((float)k + 0.5f) / (float)samples);
}

// ---- the impacts of a fresh hit (plan 5.6: 4-8 px of blur for 0.1-0.3 s where the water lands)
// The spray's splash drops (a median 1.2 mm, at 7-30 m/s) spread on impact to 5-9 times their size: craters a few millimetres across
// opened into the sheet within a millisecond or two, which close within some 20 ms (the capillary-inertial time sqrt(rho R^3 / sigma)
// of a 3 mm crater is 19 ms) and leave a rim that dies in a few tens of ms. A flux of 150 um/s of 0.9 uL drops strikes 1.7e5 times per
// m^2 and second: one impact per 10 x 10 mm every 60 ms (impact_visibility.md). Drawn as craters on a lattice of impact sites, each
// taking an impact at the start of some of its cycles - the share of the cycles following the turbidity at the site's centre, the share
// of the water's surface its impacts churned over the last tenths of a second (shaders/sheet.hlsl: the splash, the slaps and the drops
// that join the sheet; the mist adds none) - at its own place and size; the crater opens, its relief grows with it and dies before the
// cycle ends. The relief is the sheet's own water moving: refracted and blurred through WaterColor as any surface (no overlay).
RR_CONST float kSheetImpactCellMm = 12.0f;     // one impact site per cell of this lattice; the 2 x 2 sites nearest a point reach it
                                               // (a crater reaches 2 x 1.3 x 3.2 = 8.3 mm, under the 0.75 cell = 9 mm to the nearest
                                               // site outside them)
RR_CONST float kSheetImpactJitter = 0.25f;     // a crater's centre lies within this share of a cell about its cell's centre
RR_CONST float kSheetImpactRadiusMm = 3.2f;    // a crater's radius when open, 6.4 mm across (a 1.2 mm drop spreads to 5-9 times its
                                               // size; its rim at 1.17 times the radius, nothing past twice) ...
RR_CONST float kSheetImpactRadiusSpread = 0.3f; // ... +- this share
RR_CONST float kSheetImpactCycle = 0.06f;      // s: a site's cycle
RR_CONST float kSheetImpactOpen = 0.004f;      // s: a crater opens over this (its relief grows as its radius squared) ...
RR_CONST float kSheetImpactLife = 0.04f;       // s: ... and its relief falls evenly to nothing this long after the impact (the most
                                               // at 11 ms: 0.64 of the amplitude)
RR_CONST float kSheetImpactLoop = 60.0f;       // s: the impacts' clock wraps here, a whole number of cycles (CSSheetWaves)
RR_CONST float kSheetImpactShare = 1.0f;       // relief: the sheet's depth (a crater in a thin sheet reaches the glass, its rim stands
                                               // half as high again) ...
RR_CONST float kSheetImpactCapMm = 0.25f;      // ... at most this
RR_CONST float kSheetImpactFrom = 0.2f;        // the turbidity at a site's centre from which it takes impacts ...
RR_CONST float kSheetImpactFull = 0.6f;        // ... and from which it takes one every cycle (the core of a hit; one 1.2 uL drop joining
                                               // a cell churns 0.9-0.95 of it)
RR_CONST float kSheetImpactFade = 0.15f;       // a cycle's crater shows where its draw lies under the take, faded in over this: as the
                                               // turbidity falls a crater fades, it does not vanish mid-life
RR_CONST float kSheetImpactEdgeMm = 2.0f;      // they fade out within this of the contact line
// A frame shows what its exposure saw: the craters at kSheetImpactExposureMax sub-times at most, kSheetImpactExposureS apart or less,
// over the frame's sheet time, averaged. A crater lives 40 ms: sampled at one instant per frame the fresh hit was a new random field of
// strong small lenses every frame at 30 Hz (frame-to-frame correlation of the craters' offsets +0.003; +0.316 at 60 Hz) - boiling glass
// (the review's R3S-2). The composite's footprint integration turns what a frame cannot resolve into blur.
RR_CONST float kSheetImpactExposureS = 0.02f;
RR_CONST uint kSheetImpactExposureMax = 4u;
// The steepest slope of the craters per mm of amplitude: the profile's 2.0214 (at x = 0.58) times its life's most of open x fade,
// 0.6936 (at 8.7 ms), over the smallest radius, (1 - 0.3) x 3.2 mm, by 1.5 for two neighbouring craters whose slopes meet. (An average
// over sub-times stays under it.)
RR_CONST float kSheetImpactSlope = 0.93887f;
// The cap on the craters' slope bound: their steepest drawn slope then about 0.08 (30 px of refraction at 1080p and 50 deg of vertical
// field of view; the bound stood 1.3 times over the steepest found, the unit tests).
RR_CONST float kSheetImpactSlopeCap = 0.10f;

// A crater's relief at x = r / R (R its radius): -1 at its centre, a rim of 0.49 at x = 1.17, 0 from x = 2 on - (2 x^2 - 1)(1 - x^2/4)^3,
// smooth (its slope and curvature go to 0 at x = 2, where the next site's crater may begin).
RR_FN float SheetImpactProfile(float x) {
    float q = saturate(1.0f - 0.25f * x * x);
    return (2.0f * x * x - 1.0f) * q * q * q;
}

// The craters' amplitude (mm) on depth hb (mm), d mm from the contact line.
RR_FN float SheetImpactAmplitude(float hb, float d) {
    return min(kSheetImpactShare * hb, kSheetImpactCapMm) * smoothstep(0.0f, kSheetImpactEdgeMm, d);
}

// An impact site's hash: its cell (whole numbers on the lattice, offset to stay positive) and the pattern's salt.
RR_FN uint SheetImpactSite(float2 cell, uint salt) { return SheetLatticeHash((uint)((int)cell.x + 32768), (uint)((int)cell.y + 32768), salt); }

// The lattice cell of the first of the 2 x 2 sites nearest glass point g (mm); site k (0..3) is that cell plus (k & 1, k >> 1), its
// centre (cell + 0.5) x kSheetImpactCellMm. The resolve reads the turbidity at each of their centres (SheetImpacts' siteTurb).
RR_FN float2 SheetImpactBase(float2 g) { return floor(g / kSheetImpactCellMm - 0.5f); }

// How many sub-times (1..kSheetImpactExposureMax) a frame of `seconds` of the sheet's time needs.
RR_FN uint SheetImpactExposureSamples(float seconds) {
    return (uint)clamp(ceil(max(seconds, 0.0f) / kSheetImpactExposureS - 1e-3f), 1.0f, (float)kSheetImpactExposureMax);
}

// The craters at glass point g (mm), averaged over a frame's exposure: `samples` sub-times over the last `seconds` up to the impacts'
// clock `clock` (s, under kSheetImpactLoop). siteTurb: the turbidity at the centres of the 2 x 2 sites nearest g (SheetImpactBase): each
// site decides from its own centre's, so a crater is whole or not - decided at each pixel, a crater whose reach crossed a turbidity
// gradient was cut along an arc, a refraction seam of 10-23 px (the review's RV3-4). Returns their relief per mm of amplitude (-1 ..
// about 1).
RR_FN float SheetImpacts(float2 g, float clock, float seconds, float4 siteTurb, uint samples, uint salt) {
    float2 p = g / kSheetImpactCellMm - 0.5f;       // cell centres at whole numbers
    float2 base = floor(p);
    float relief = 0.0f;
    for (int k = 0; k < 4; ++k) {
        float turb = k == 0 ? siteTurb.x : (k == 1 ? siteTurb.y : (k == 2 ? siteTurb.z : siteTurb.w));
        float take = smoothstep(kSheetImpactFrom, kSheetImpactFull, turb); // the share of its cycles the site takes an impact in
        if (!(take > 0.0f)) continue;
        float2 c = base + float2((float)(k & 1), (float)(k >> 1));
        uint site = SheetImpactSite(c, salt);
        for (uint i = 0u; i < samples; ++i) {
            float at = clock - seconds * ((float)i + 0.5f) / (float)samples;
            at += at < 0.0f ? kSheetImpactLoop : 0.0f;
            float t = at / kSheetImpactCycle + rr_unorm(site); // the site's own phase
            float cycle = floor(t);
            float age = (t - cycle) * kSheetImpactCycle;
            // (the cycle's number within the loop: a wrap of the clock moves t by exactly kSheetImpactLoop / kSheetImpactCycle)
            uint n = (uint)(cycle - (kSheetImpactLoop / kSheetImpactCycle) * floor(cycle / (kSheetImpactLoop / kSheetImpactCycle)));
            uint shot = SheetLatticeHash(site, n, 0x632BE5ABu);
            float weight = saturate((take - rr_unorm(shot)) / kSheetImpactFade);
            if (!(weight > 0.0f) || age >= kSheetImpactLife) continue;
            // (its place and size from one more hash's bytes)
            uint s1 = SheetLatticeHash(shot, 0x9E3779B9u, 0x85EBCA6Bu);
            float3 r = float3((float)(s1 & 255u), (float)((s1 >> 8u) & 255u), (float)((s1 >> 16u) & 255u)) * (2.0f / 255.0f) - 1.0f;
            float2 centre = c + kSheetImpactJitter * float2(r.x, r.y);
            float open = 1.0f - exp(-age / kSheetImpactOpen);
            float radius = kSheetImpactRadiusMm * (1.0f + kSheetImpactRadiusSpread * r.z) * open;
            float fade = 1.0f - age / kSheetImpactLife;
            float x = length(p - centre) * kSheetImpactCellMm / max(radius, 1e-3f);
            relief += weight * open * open * fade * SheetImpactProfile(x);
        }
    }
    return relief / (float)max(samples, 1u);
}

// ---- what the resolved surface cannot carry: the sheet's sub-texel roughness (the review's RV4-1)
// When the spray lands its impacts - Weber numbers of 10^3-10^4 - throw up crowns, craters and capillary rings of 1-3 mm and entrain air,
// and the air shears ripples shorter than the drawn ones into a driven sheet: all of it under the height map's texel (1.1 mm on High, a
// Nyquist wavelength of 2.2 mm) and outside the drawn craters (6.4 mm) and ripples (6 mm). A pixel sees it as a spread of refracted
// directions: on flat glass a surface slope s turns the ray by about (n - 1) s, so a slope spread sigma_s spreads the view over 0.333 sigma_s
// f px (f = 1158 px at 50 deg of vertical field of view and 1080p): the plan's 4-8 px of a fresh hit at sigma_s 0.010-0.021, the 2-4 px of
// its driven sheet at 0.005-0.010. Without it the sheet showed the scene sharper than the rain it fell into: the near half's fine detail
// 0.51-0.68 of the clean scene's against the rain-only control's 0.11-0.17 at pass + 0.1-0.4 s (the review's RV4-1). Here it is the
// water's own: the resolve adds the slope variances of what churns the surface (SheetChurnSlope), of the air's short ripples
// (SheetFlowSlope) and of the drawn ripples a frame cannot show (SheetRippleFadedSlope), hands their root to the composite in the surface's
// radius channel (SheetLensCode), and the composite spreads each sample of the sheet over the directions it refracts into
// (SheetRoughSpread): a blur by refraction alone, in the scene's own colours - no whitening, no veil. (The air the impacts entrain also
// scatters light out of the image, a milky veil: not drawn, by the user's rule.)
// The impacts: a churned surface (the turbidity, shaders/sheet.hlsl and common/sheet_deposit.hlsli SprayTurbidity: the share of the
// water's surface the impacts of the last tenths of a second churned - the splash, the slaps, the drops that join, the rain on the drawn
// sheet) carries sub-texel relief of about kSheetChurnRelief of the craters' amplitude (a crater is no deeper than the film:
// SheetImpactAmplitude, the depth up to 0.25 mm) at kSheetChurnLengthMm [estimate]. Its variance is the churned share's; its time scale the
// turbidity's (e-fold 0.2 s: the stirred surface and its bubbles last 10-300 ms in a 0.3 mm layer, impact_visibility.md 3.3), so it lasts
// the hit and its tenths of a second, then falls to what the rain's own impacts keep churned on the sheet (a steady turbidity of
// (F / 20 um) / (F / 20 um + 5/s), F the striking flux in um/s).
RR_CONST float kSheetChurnRelief = 0.06f;      // amplitude of the churned surface's sub-texel relief, as a share of the craters'
RR_CONST float kSheetChurnLengthMm = 2.0f;     // its wavelength (a crown's debris, capillary rings: 1-3 mm)
// Its RMS slope per mm of the craters' amplitude where all of the surface is churned: 2 pi relief / (length sqrt 2).
RR_CONST float kSheetChurnSlope = 0.1332865f;
RR_FN float SheetChurnSlope(float turbidity, float ampImpactMm) { return sqrt(saturate(turbidity)) * kSheetChurnSlope * max(ampImpactMm, 0.0f); }

// The air's short ripples: wind ripples of 1-4 mm on a sheet the air shears hard (its skin friction from kSheetRollShearFrom to
// kSheetRollShearFull, the roll waves' own thresholds), damped on a thin film - the film's viscous damping of a ripple, about 3 nu / h^2
// (1200 /s at 50 um, 300 /s at 0.1 mm), outruns the air's growth of a 2 mm ripple (150-250 /s under a pascal) under some 0.1 mm -, at an RMS
// slope of kSheetFlowSlope (ripples of about 2 um at 2-3 mm [estimate]). Quasi-steady: they grow and die within tens of milliseconds, as
// fast as the air and the film change. Faded out within kSheetWaveEdgeMm of the contact line, as the waves.
RR_CONST float kSheetFlowSlope = 0.004f;
RR_CONST float kSheetFlowFromMm = 0.07f;
RR_CONST float kSheetFlowFullMm = 0.15f;
RR_FN float SheetFlowSlope(float hb, float shear, float d) {
    return kSheetFlowSlope * smoothstep(kSheetRollShearFrom, kSheetRollShearFull, shear) * smoothstep(kSheetFlowFromMm, kSheetFlowFullMm, hb) *
           smoothstep(0.0f, kSheetWaveEdgeMm, d);
}

// The drawn ripples a frame cannot show: a frame keeps exposure e of them (SheetWaveSteady of their true travel), and the rest of their
// slope variance, 1 - e^2 of it, it sees as a spread (the review's R4S-1). Their RMS slope where a hump's front carries them (window, 0..1):
// a sinusoid's pi A / (lambda sqrt 2) of their amplitude A (trough to crest), their segments standing over about 0.6 of a crest.
RR_CONST float kSheetRippleRmsSlope = 0.2868f;
RR_FN float SheetRippleFadedSlope(float ampRippleMm, float exposure, float window) {
    return sqrt(saturate(1.0f - exposure * exposure)) * kSheetRippleRmsSlope * max(ampRippleMm, 0.0f) * saturate(window);
}

// The sheet's sub-texel slope spread: the three variances added.
RR_FN float SheetRoughness(float churn, float flow, float faded) { return sqrt(churn * churn + flow * flow + faded * faded); }

// The surface's radius channel (shaders/splat.hlsl PSResolveHeight): the sheet's lens radius kSheetLensMm (a tap whose radius is 12 mm or
// more is the sheet's to the composite, its lens its own curvature) and over it the sub-texel roughness sigma, as kSheetRoughCodeMm sigma /
// (sigma + kSheetRoughHalf): at most 5 mm more, so that a drop beside the sheet still reads as a drop where it covers 78 % of a tap
// (69 % beside 15 mm), filtered by the mips as the radius is. SheetRoughOf decodes it: 0 under 15 mm (a blend leaning to a drop).
RR_CONST float kSheetLensMm = 15.0f;
RR_CONST float kSheetRoughCodeMm = 5.0f;
RR_CONST float kSheetRoughHalf = 0.01f;
RR_FN float SheetLensCode(float rough) {
    float s = max(rough, 0.0f);
    return kSheetLensMm + kSheetRoughCodeMm * s / (s + kSheetRoughHalf);
}
RR_FN float SheetRoughOf(float radiusMm) {
    float x = clamp(radiusMm - kSheetLensMm, 0.0f, 0.999f * kSheetRoughCodeMm);
    return kSheetRoughHalf * x / (kSheetRoughCodeMm - x);
}

// The composite's read of a sample of the sheet: its sub-texel slope spread `rough` refracts into an offset spread of rough times the
// lens's d(deviation)/d(tilt) (dDev, 0.333 on a film) times the focal length (focalPx, with the Refraction setting) over cos^2 of the
// deviation - a Gaussian of that many px -, which joins the width the sample's own footprint and the resolved folding give (widthPx, the
// width of the mip it reads) as a variance: the width of a mip whose B-spline read blurs by that sigma (0.64 of its texel; a bilinear read
// 0.5: mipblur.py, scratch fix4b).
RR_CONST float kSheetSpreadPerSigma = 1.6f;
RR_FN float SheetRoughSpread(float widthPx, float rough, float focalPx, float dDev, float cosDev) {
    float w = kSheetSpreadPerSigma * focalPx * dDev * max(rough, 0.0f) / max(cosDev * cosDev, 0.1f);
    return sqrt(widthPx * widthPx + w * w);
}

// ---- what draws: a wave kind that would refract under kSheetDrawnPxMin is not evaluated (the review's RV4-6: the crest fields ran
// wherever any amplitude was over 0, also where the waves draw under a pixel - a lingering 44-48 um film's roll waves of 2 um, at most
// 0.5 px). pxPerSlope: the screen's px of refraction per unit of the surface's slope ((n - 1) x the composite's focal length in px x
// Refraction, SimConstants.view.x; 0 when unknown: everything draws). slopeMax: the kind's steepest drawn slope, its amplitude times its
// bound under its cap.
RR_CONST float kSheetDrawnPxMin = 0.3f;
RR_FN bool SheetDraws(float slopeMax, float pxPerSlope) { return !(pxPerSlope > 0.0f) || slopeMax * pxPerSlope >= kSheetDrawnPxMin; }

// ---- the sheet's depth as the exact cubic B-spline of its cells, and its gradient (shaders/splat.hlsl: four gathers of the 4 x 4 cells'
// depths). The derivatives of a bilinear read are constant over a texel, and those of the pixels (ddx_fine) over each 2 x 2 quad: the crests'
// bound took them, so their height stepped every two texels where the cap binds (the review's R4S-4). The spline's own derivative is smooth.
// The weights of the 4 texels around a point along an axis, the point f past the second texel's centre (0..1), and their derivatives (per
// texel): the uniform cubic B-spline.
RR_FN float4 SheetSplineWeights(float f) {
    float f2 = f * f, f3 = f2 * f;
    float w0 = (1.0f - 3.0f * f + 3.0f * f2 - f3) / 6.0f, w1 = (4.0f - 6.0f * f2 + 3.0f * f3) / 6.0f, w3 = f3 / 6.0f;
    return float4(w0, w1, 1.0f - w0 - w1 - w3, w3);
}
RR_FN float4 SheetSplineSlopes(float f) {
    float g = 1.0f - f;
    return float4(-0.5f * g * g, 1.5f * f * f - 2.0f * f, 0.5f + f - 1.5f * f * f, 0.5f * f * f);
}

RR_NAMESPACE_END

#endif
