#ifndef RR_SHEET_FLUX_HLSLI
#define RR_SHEET_FLUX_HLSLI
// Numerical core of the water sheet (solver v2): the face fluxes, the contact-line rules and the time-step rule of a lubrication
// film on the glass. Compiled by fxc for the GPU kernel and by the C++ compiler for the CPU reference
// (src/simulation/sheet_reference.*) and the unit tests (tests/test_sheet_flux.cpp), so both sides run the same equations.
// It follows the numpy prototype the plan was checked with (scratchpad sheet_research/proto/sheet_v2.py).
//
// Units are SI: depths in metres, times in seconds, shear and pressure in Pa, a face flux in m^2/s (volume per second per metre of
// face). Glass frame: x right, y up. A face has a lower cell L (its -x or -y side) and an upper cell R (+x or +y side); a face flux
// F > 0 carries water from L to R. A cell off the glass is empty (h = 0) and dry.
//
// One substep (plan section 4.4): the kinematic flux q(h) = a h^2 + b h^3 (linear above the mobility cap) by Engquist-Osher on
// minmod MUSCL states, held by a gate where it would enter dry glass; the capillary-hydrostatic flux with the entropy mobility on
// wet-wet faces; the retraction of thin edges and hole sites; the Courant cap where a cell's rate outran the step rule; a donor-based
// positivity limiter; then h -= dt div F. Every face flux is computed once and given to one cell as it is taken from the other, so
// water is conserved exactly, and the limiter keeps every depth >= 0 without a clamp. Film-level water (under the wet depth) flows
// by the kinematic flux alone from kSheetPrewetSheetDepth on (a face whose cells are both thinner carries nothing: trail films and
// mist stay put); it has no capillary flux and no contact line of its own, and the gate holds it where it would enter drier glass.
#include "common/compat.hlsli"
#include "common/drop_physics.hlsli"
#include "common/random.hlsli"

RR_NAMESPACE_BEGIN

// ---- fixed constants (plan section 4.3)
RR_CONST float kSheetViscosity = 1.0e-3f;       // Pa s, water
RR_CONST float kSheetDensity = 998.0f;          // kg/m^3, water
RR_CONST float kSheetAirDensity = 1.204f;       // kg/m^3
RR_CONST float kSheetSpeedCap = 0.30f;          // m/s: no term of u(h) carries faster (rivulets run 0.27-0.44 m/s, a 0.3 mm
                                                // gravity film 0.29 m/s)
RR_CONST float kSheetMobilityCap = 0.30e-3f;    // m: deeper water moves at the velocity it has here (also caps h in the pressure)
RR_CONST float kSheetWetDepth = 25.0e-6f;       // m: under it a cell is dry glass carrying film-level water (trail films 10-90 um)
RR_CONST float kSheetTrailDepth = 5.0e-6f;      // m: the trail film a receding cell or a bead leaves behind
RR_CONST float kSheetPuddleDepth = 0.48e-3f;    // m: puddle height at a 10 deg receding angle, 2 l_c sin(5 deg); thinner recedes
RR_CONST float kSheetRecedeSpeed = 10.0e-3f;    // m/s: receding speed scale (Cox-Voinov gives 1-30 mm/s)
RR_CONST float kSheetPushLength = 9.0e-3f;      // m: the donor column whose weight pushes on a front (0.29 mm to advance on
                                                // default glass at 20 deg rake)
RR_CONST float kSheetGateClosed = 0.8f;         // drive / resistance at which a front is still held ...
RR_CONST float kSheetGateOpen = 1.2f;           // ... and at which it runs freely
RR_CONST int kSheetGateReach = 3;               // cells either side along a face in the gate's donor depth (about 3 cm of line)
// Share of the resistance that sheet water under the wet depth at the receiver removes, reached at kSheetPrewetSheetDepth: glass
// that a mist or a receding line has wetted holds no contact line for a front to push, only a thinner film. At the plan's 0.6 over
// the whole wet depth a thin, patchy deposit (cells either side of 25 um) held the sheet that drained onto it at each column's first
// film-level cell: a staircase of heads with a dry channel below each, one cell wide - the comb of one-cell threads (rain_lab
// spray_truck_parked, far side, from pass + 1.5 s: runs of up to 41 cells).
// From that depth on film-level water flows as a film, by the kinematic flux of its own depth (the water film's flow, shaders/
// fields.hlsl: air shear and drainage move films from 3 um on): a film of 10-25 um under the air's 0.5-1.6 Pa runs at 0.5-2 cm/s.
// Frozen until a cell passed the wet depth, the thin far side of a pass (15-30 um, the mist still laying 5-20 um/s on it) moved
// only through the cells that crossed 25 um, one cell wide, and the damp cells either side of them stood still: lines across the
// slope and along it at the wet depth (rain_lab spray_truck_80, High 60 Hz, pass + 1.5 s: 576 across, 118 along; 150 and 78 with the
// film flowing and receding only into the sheet proper, SheetFilmPulls; the fix3c step). Trail films (5 um) and thinner mist stay put.
RR_CONST float kSheetPrewetSheet = 0.9f;
RR_CONST float kSheetPrewetSheetDepth = 10.0e-6f; // m
RR_CONST float kSheetPrewetFilm = 0.5f;         // share the water film there removes (prewet glass halves the threshold) ...
RR_CONST float kSheetPrewetFilmDepth = 20.0e-6f; // m ... once it is this deep
RR_CONST float kSheetPinAmplitude = 0.3f;       // the hysteresis map m(x) = 1 +- 0.3 multiplies the glass's dcos
RR_CONST float kSheetPinCorrelation = 0.0225f;  // m: correlation length of m(x) (5 cells of 4.5 mm)
RR_CONST float kSheetDirtCorrelation = 0.027f;  // m: correlation length of the dirt d(x) (6 cells)
RR_CONST float kSheetPinnedDirt = 0.15f / 0.35f; // a receding line is held where d(x) is above this: where the dirt noise is in its
                                                // top 30 % (the prototype's rule; the plan's m(x) > 1.18 was not the tested one)
RR_CONST float kSheetHoleDepth = 0.10e-3f;      // m: a thin interior opens a hole below this times d(x) in still air ...
RR_CONST float kSheetHoleDepthMin = 0.03e-3f;   // m ... never below this under shear, which keeps a film spread ...
RR_CONST float kSheetHoleShear = 8.0f;          // Pa ... reached at this shear
RR_CONST float kSheetShedDepth = 1.2e-3f;       // m: a ridge deeper than this over dry glass sheds a drop ...
RR_CONST float kSheetShedKeep = 0.8e-3f;        // m ... and keeps this. Above the heads a front builds before its gate opens: they
                                                // reach 1.1-1.15 mm; at the plan's 0.45 / 0.30 mm every head was shed before it
                                                // broke through and a draining band made no rivulets (rain_lab sheet_band_parked:
                                                // front stuck at 15.4 cm, 21 of 34 mL into some 7300 drops; 26.2 cm and rivulets
                                                // 1.6 cm apart without shedding)
RR_CONST float kSheetBeadVolume = 0.3e-9f;      // m^3: the smallest drop an isolated wet cell becomes (0.3 uL)
// A head one cell wide (dry below it and at both sides) deeper than a puddle at the receding angle is a drop the gate holds - its
// donor depth along the face is a quarter of its own, so it waits for about 1 mm before it moves a cell. While its trail feeds it
// it is a rivulet's head and runs as one; once the trail would take longer than this to bring its water again it runs off as a
// drop: on glass a drop of 15-20 uL slides by its own weight. The heads of a band's fed fingers took a median 0.5-1.4 s (rain_lab
// sheet_band_parked, 2 to 7.9 s), a draining patch's 4-10 s (they crawled down the grid for seconds with one-cell trails).
RR_CONST float kSheetHeadStarve = 5.0f;         // s
RR_CONST float kSheetHandOverRate = 1.0f;       // 1/s: film-level water goes to the water film at this rate
// Loose water - film-level water, and thin lines held across the slope that no rule moves - gathers by blocks of cells into one
// drop each (the events pass): a film that stopped being fed dewets into drops a centimetre or two apart, and a thin rivulet
// breaks into a string of drops (its contact line is free). Not one drop a cell: the 4.5 mm grid is finer than that spacing.
RR_CONST int kSheetBlockCells = 4;              // cells along each side of a block (18 x 16 mm on a High windshield)
RR_CONST float kSheetBlockBead = 2.0e-9f;       // m^3: a block's loose water beads once it holds this much (2 uL); less goes to
                                                // the film
RR_CONST float kSheetDewetRate = 2.0f;          // 1/s: a block that holds enough beads at this rate (a 20 um film dewets over
                                                // 1-2 cm in about half a second at 10-20 mm/s)
// Film-level water is loose only over the trail film and a margin: the blades' sweep leaves the trail film to within the whole
// nanolitre it takes (0.06 um on a 4.5 mm cell), a bead its float rounding, and the substeps' m -> mm round trips store 5 um as
// 5.0000003 um. Each read as loose water: a blade's wiped fan held every block's trail film for a bead of 6-8 uL per 8 x 8 cells (the
// review's F2).
RR_CONST float kSheetLooseFromDepth = 1.1f * kSheetTrailDepth; // m
RR_CONST float kSheetFedFlux = 2.0e-6f;         // m/s: a block laid faster than this (2 um/s) is still being fed: it waits
// With no drop to be made (the pane's drops fill most of its capacity) water deeper than a head holds falls downslope inside the
// sheet instead of shedding: this share of the excess per frame, so that it moves at this speed whatever the frame rate.
RR_CONST float kSheetFallSpeed = 0.25f;         // m/s (the one-cell-a-frame rule it replaces moved 0.25 m/s at 60 Hz)
// The deep slope where shear holds water up against gravity (SheetFaceCoeffs): the slope back to 0 at h* while h* is under the
// near depth, the slope uc beyond the far one, a blend between. As gravity along the face goes to 0, h* goes to infinity and the
// deep water moves at uc, as it does with no gravity at all: q stays continuous in gravity's sign, which the cabin's roll flips
// on the x faces. Both depths lie above any the sheet reaches (2.64 mm at most measured), so the y faces of a windshield at
// speed (h* 0.2-0.82 mm) keep the slope back to 0.
RR_CONST float kSheetDeepNear = 2.0e-3f;        // m
RR_CONST float kSheetDeepFar = 4.0e-3f;         // m
RR_CONST float kSheetSkinFriction = 0.004f;     // C_f of the air on a smooth film: 0.5-3 Pa at 50-130 km/h
RR_CONST float kSheetSprayShearCap = 3.0f;      // Pa: the greatest shear of the spray's momentum
// ---- time step (plan section 4.5)
RR_CONST float kSheetCfl = 0.6f;                // Courant number of a substep (minmod MUSCL with forward Euler was stable to 0.9)
RR_CONST float kSheetCflMargin = 1.25f;         // on the rate, which the host reads back a few frames late
// The Courant number every quality preset steps at, the margin for the late rate included (src/graphics/rain_system.cpp PresetFor; the
// solver's own rule above takes kSheetCfl / kSheetCflMargin = 0.48). Higher means fewer substeps for the same water. The noise on uniform
// sheets 0.05-1 mm, parked and under 3 Pa, at 15-144 fps decays to at most 0.47 of itself in 2 s up to 0.65, 0.51 at 0.70-0.72, 0.96 at
// 0.75, and grows from 0.80 (1.33; 10.7 at 0.85): thin sheets under a strong air shear at 15 fps, where the step cap makes the frame meet
// the Courant number exactly (tests/test_sheet_flux.cpp SheetFlux_PresetsCourantIsStable). The plan's prototype found minmod MUSCL
// stable to 0.9 on parked sheets. 0.70 keeps a tenth under the onset for a rate that grows within the host's lag (the host's
// sheetCflPeak reports the Courant number the frames really met).
RR_CONST float kSheetPresetCourant = 0.70f;
RR_CONST int kSheetMaxSubsteps = 24;            // beyond it the sheet runs in slow motion instead of blowing up
RR_CONST float kSheetRateMemory = 0.25f;        // s: the rate used last frame decays over this
RR_CONST float kSheetLimiterKeep = 1.0f - 1.0f / 262144.0f; // the limiter lets a cell give at most this share of its water in a
                                                // substep: 2^-18 under 1 covers float rounding (and GPU division), so no
                                                // depth goes under 0

// ---- the face's coefficients
struct SheetFace {
    float a;  // 1/s: shear term of the mean velocity u(h) = a h + b h^2 along the face's normal, a = tau_n / (2 mu)
    float b;  // 1/(m s): gravity (and the truck's inertia) term, b = rho g_n / (3 mu)
    float hc; // m: the face's mobility cap, so that no term carries faster than the speed cap
    float uc; // m/s: the velocity at hc
    float ud; // m/s: dq/dh above hc, so q is linear there. uc where shear and gravity pull the same way: deeper water moves as the
              // water at hc does. Where the shear pushes against gravity (h* = -a/b > 0, where u(h) turns), the gravity term's speed
              // at hc, b hc^2: deeper water goes with gravity, as it does above h*, instead of riding the shear's capped speed - a
              // front its own weight held then piled it up without end. Above the cap (h* > hc) this is the slope that brings q back
              // to 0 at h*; below it (h* <= hc), where the water at hc moves at u(hc) = b hc (hc - h*), going to 0 as h* comes down
              // to hc, the same slope keeps q continuous across h* = hc (deep water held at uc there stood still while the same
              // water with h* just above hc ran down at b hc^2: a step in q at 1.84 Pa of face shear on a windshield's y faces).
              // Blended back to uc as h* passes kSheetDeepNear .. kSheetDeepFar, so that q is continuous as gravity goes to 0.
};

// tauN: the shear along the face's +normal, the mean of its two cells (Pa); gN: in-plane gravity plus the truck's inertia along it
// (m/s^2); hCap (m) and uMax (m/s, 0 for none) the caps, normally kSheetMobilityCap and kSheetSpeedCap.
RR_FN SheetFace SheetFaceCoeffs(float tauN, float gN, float hCap, float uMax) {
    SheetFace f;
    f.a = tauN / (2.0f * kSheetViscosity);
    f.b = kSheetDensity * gN / (3.0f * kSheetViscosity);
    float hc = hCap;
    if (uMax > 0.0f) {
        if (abs(f.a) > 0.0f) hc = min(hc, uMax / abs(f.a));
        if (abs(f.b) > 0.0f) hc = min(hc, sqrt(uMax / abs(f.b)));
    }
    f.hc = hc;
    f.uc = (f.a + f.b * hc) * hc;
    f.ud = f.uc;
    if (f.a * f.b < 0.0f) {
        // b hc^2 is within the speed cap (hc <= sqrt(uMax / |b|)). Without a speed cap it is held to |uc|, as the prototype's linear
        // part was: there it is uc itself for h* <= hc.
        float hStar = -f.a / f.b;
        float cap = uMax > 0.0f ? uMax : abs(f.uc);
        float back = clamp(f.b * hc * hc, -cap, cap);
        f.ud = lerp(back, f.uc, saturate((hStar - kSheetDeepNear) / (kSheetDeepFar - kSheetDeepNear)));
    }
    return f;
}

// ---- kinematic flux and its Engquist-Osher splitting
// a s^2 + b s^3 (m^2/s), the flux of a film of depth s below the cap.
RR_FN float SheetQPoly(float s, float a, float b) { return (a + b * s) * s * s; }

// q(h) = h u(h) (m^2/s): a he^2 + b he^3 with he = min(h, hc), plus (h - hc) ud above the cap. Continuous at hc (q(hc) = hc uc).
RR_FN float SheetQ(float h, SheetFace f) {
    float he = min(h, f.hc);
    return SheetQPoly(he, f.a, f.b) + max(h - f.hc, 0.0f) * f.ud;
}

// Q+(h) = integral over [0, h] of max(q'(s), 0) ds, in closed form. Below the cap q'(s) = s (2a + 3b s) changes sign at most once,
// at s0 = -2a / (3b):
//   a >= 0, b >= 0: q' >= 0, Q+ = q(he)            a > 0, b < 0: rises then falls, Q+ = q(min(he, s0))
//   a < 0, b > 0: falls then rises, Q+ = q(he) - q(s0) once he > s0, else 0          a <= 0, b <= 0: Q+ = 0
// plus (h - hc) max(ud, 0) above the cap in every case.
RR_FN float SheetQPlus(float h, SheetFace f) {
    float he = min(h, f.hc);
    float part = 0.0f;
    if (f.a >= 0.0f && f.b >= 0.0f) {
        part = SheetQPoly(he, f.a, f.b);
    } else if (f.a > 0.0f || f.b > 0.0f) { // one positive, one negative: s0 > 0 and finite
        float s0 = min(-2.0f * f.a / (3.0f * (f.b != 0.0f ? f.b : 1.0f)), f.hc); // clamped to hc: exact, as he <= hc
        if (f.a > 0.0f) part = SheetQPoly(min(he, s0), f.a, f.b);
        else if (he > s0) part = SheetQPoly(he, f.a, f.b) - SheetQPoly(s0, f.a, f.b);
    }
    return part + max(h - f.hc, 0.0f) * max(f.ud, 0.0f);
}

// Engquist-Osher face flux (m^2/s, + from L to R) from the face states hL, hR: Q+(hL) + Q-(hR), Q- = q - Q+. It is q(h) on equal
// states, increasing in hL and decreasing in hR (monotone), and upwind on each part of q, so fronts and rarefactions of the
// non-convex flux of a shear-and-gravity film come out right. Against an empty cell off the glass it carries water out at full speed.
RR_FN float SheetFluxEO(float hL, float hR, SheetFace f) {
    return SheetQPlus(hL, f) + (SheetQ(hR, f) - SheetQPlus(hR, f));
}

// The film's mean velocity along the face's normal at depth h (m/s): q(h) / h, the capped u(h) (for rendering and absorption).
RR_FN float SheetVelocity(float h, SheetFace f) { return h > 0.0f ? SheetQ(h, f) / h : 0.0f; }

// ---- minmod MUSCL states
RR_FN float SheetMinmod(float x, float y) { return x * y > 0.0f ? (x > 0.0f ? min(x, y) : max(x, y)) : 0.0f; }

// The limited slope (m per cell) of a cell of depth h between its neighbours along an axis.
RR_FN float SheetSlope(float hPrev, float h, float hNext) { return SheetMinmod(h - hPrev, hNext - h); }

// Face states from the four cells along the normal, L-1, L | R, R+1 (an off-glass cell passed as 0): x the L cell's value at the
// face, y the R cell's. Minmod keeps them between the cells' own depths, so they are >= 0.
RR_FN float2 SheetFaceStates(float hLL, float hL, float hR, float hRR) {
    return float2(max(hL + 0.5f * SheetSlope(hLL, hL, hR), 0.0f), max(hR - 0.5f * SheetSlope(hL, hR, hRR), 0.0f));
}

// ---- capillary and hydrostatic flux
// The entropy mean of the mobility h^3 / (3 mu) over a face, 2 hi^2 hj^2 / ((hi + hj) 3 mu): the exact (hj - hi) / integral of
// ds / M(s), which stays positive through thinning where the midpoint mobility does not. Depths already capped (m); m^3 / (Pa s).
// M(h, h) = h^3 / (3 mu), M(h, 0) = 0; written so that M(hi, hj) and M(hj, hi) round the same.
RR_FN float SheetMobility(float hi, float hj) {
    float p = hi * hj;
    return 2.0f * p * p / (max(hi + hj, 1e-12f) * (3.0f * kSheetViscosity));
}

// Capillary-hydrostatic pressure of a wet cell (Pa): p = -sigma lap(h') + rho g_perp h', h' = min(h, hCap). A dry neighbour (under
// the wet depth; one off the glass is passed as 0) reads as the cell itself (Neumann): a cell feels no curvature across a contact
// line, whose real wedge is a hundred times finer than a cell. invDx2, invDy2: 1 / dx^2, 1 / dy^2 (1/m^2); gPerp: gravity across
// the glass (m/s^2).
RR_FN float SheetPressure(float h, float hE, float hW, float hN, float hS, float invDx2, float invDy2, float sigma, float gPerp,
                          float hCap) {
    float c = min(h, hCap);
    float e = hE >= kSheetWetDepth ? min(hE, hCap) : c;
    float w = hW >= kSheetWetDepth ? min(hW, hCap) : c;
    float n = hN >= kSheetWetDepth ? min(hN, hCap) : c;
    float s = hS >= kSheetWetDepth ? min(hS, hCap) : c;
    float lap = (e + w - 2.0f * c) * invDx2 + (n + s - 2.0f * c) * invDy2;
    return -sigma * lap + kSheetDensity * gPerp * c;
}

// Capillary-hydrostatic flux through a face (m^2/s, + from L to R): -M_f (pR - pL) / len between two wet cells, 0 if either is dry
// (so 0 on a glass-edge face too). invLen: 1 / the cell length across the face (1/m).
// The callers leave it out along a line one cell wide - on a face between two cells that are both dry on both sides across the
// face's axis (SheetAlongOneCellLine): the line's water is a rivulet narrower than the cell, whose pressure is its transverse
// curvature; with its contact lines free (a thin cell recedes) a thinner stretch is a narrower one with the higher pressure, which
// drives the water into the thicker stretches (SheetAlongLine), while the depth's Laplacian along the line smooths it the other way:
// it held a 0.2 mm line across a parked slope for 4 s against the beading (the CPU reference; its capillary flux at 0.2 mm is as
// large as the retraction's).
RR_FN float SheetCapillaryFlux(float hL, float hR, float pL, float pR, float invLen, float hCap) {
    if (!(hL >= kSheetWetDepth && hR >= kSheetWetDepth)) return 0.0f;
    return -SheetMobility(min(hL, hCap), min(hR, hCap)) * (pR - pL) * invLen;
}

// Whether a face lies along a line one cell wide: its two cells dry on both sides across the face's axis (wetL1, wetL2 the L cell's
// two neighbours across, wetR1, wetR2 the R cell's; a neighbour off the glass is passed as wet, as for the retraction).
RR_FN bool SheetAlongOneCellLine(bool wetL1, bool wetL2, bool wetR1, bool wetR2) { return !(wetL1 || wetL2 || wetR1 || wetR2); }

// ---- contact line: the gate on a front entering dry glass
// Weight of the cell k cells along the face (|k| <= kSheetGateReach) in the donor depth the gate is driven by: the triangle
// (1 2 3 4 3 2 1) / 16. One cell alone gave grid-locked fingers 2 cells apart; this average gave rivulets 1.5-1.8 cm apart.
RR_FN float SheetGateWeight(int k) { return (float)(kSheetGateReach + 1 - abs(k)) * (1.0f / 16.0f); }

// The share of a dry receiver's resistance left by the sheet water under the wet depth on it (hRecv, m). Per cell, on purpose: the
// water a gate lets through wets the cell it enters, which is how a one-cell head breaks through. (Averaged along the face as the
// donor's depth is - against the one-cell hatch of fronts entering mist-wetted glass, the review's V8 - heads and lines that should
// drain as drops stayed held and the fed band lost its frame-rate independence: tests SheetFlux_BodySheds, _LineAcrossTheSlopeBeads,
// _FedBandIsFrameRateIndependent; the fix step.)
RR_FN float SheetPrewetFactor(float hRecv) { return 1.0f - kSheetPrewetSheet * saturate(hRecv / kSheetPrewetSheetDepth); }

// What holds a front at a dry receiver (N/m): sigma dcos (the glass's dcos0 times m(x) there), less where the glass is damp: sheet
// water under the wet depth removes up to 90 % (SheetPrewetFactor), the water film (filmRecv, m of depth) up to half.
RR_FN float SheetFrontResistance(float sigma, float dcos, float hRecv, float filmRecv) {
    return sigma * dcos * SheetPrewetFactor(hRecv) * (1.0f - kSheetPrewetFilm * saturate(filmRecv / kSheetPrewetFilmDepth));
}

// What pushes it (N/m): the weight of the donor's column over the push length plus the shear, both along the direction from the
// donor to the receiver (gOut in m/s^2, tauOut in Pa). hDonorMean: the donor depth averaged along the face (SheetGateWeight).
RR_FN float SheetFrontDrive(float hDonorMean, float gOut, float tauOut) {
    return kSheetPushLength * (kSheetDensity * gOut * hDonorMean + tauOut);
}

// The factor on the kinematic flux from a donor that flows (wet, or a film of kSheetPrewetSheetDepth or more) into a receiver under the
// wet depth: 0 while the drive is under 0.8 of the resistance, 1 from 1.2. Any other face, or nothing resisting (a receiver off the
// glass: water leaves freely), gives 1. (A film entering damp glass meets a tenth of the resistance, SheetPrewetFactor, so it runs on;
// one entering dry glass, its weight over the push length a few per cent of the resistance, waits for the shear to push it.)
RR_FN float SheetGate(float hDonor, float hRecv, float drive, float resistance) {
    if (!(hRecv < kSheetWetDepth) || !(hDonor >= kSheetPrewetSheetDepth) || !(resistance > 0.0f)) return 1.0f;
    return smoothstep(kSheetGateClosed, kSheetGateOpen, drive / resistance);
}

// ---- contact line: retraction, holes, pinning
// The depth under which a thin interior opens a hole at dirty glass (m): 0.1 mm in still air, less under shear, at least 0.03 mm.
RR_FN float SheetHoleDepth(float tauMag) {
    return max(kSheetHoleDepthMin, kSheetHoleDepth * (1.0f - tauMag / kSheetHoleShear));
}

// A hole site: the cell's 3x3 mean depth (over the cells on the glass: the frame is not a thin spot) under the hole depth times the
// dirt d(x) there.
RR_FN bool SheetHoleSite(float mean3x3, float tauMag, float dirt) { return mean3x3 < SheetHoleDepth(tauMag) * dirt; }

// The glass holds a receding line where its dirt d(x) is high.
RR_FN bool SheetPinned(float dirt) { return dirt > kSheetPinnedDirt; }

// Along a line one cell wide, the way a thin cell of it gives its water (+1 toward the + neighbour, -1 toward the - one, 0 none): to
// the wet neighbour on the line that holds more than it does, the deeper one if both do, and on equal depths to the downhill side
// (tie: the in-plane gravity along the line's axis, > 0 when the + side is downhill). A cell holding more than both is where the
// line beads: it keeps its water. A thin rivulet whose contact lines are free narrows below the cell and its thinner parts drain
// into its thicker ones, so a line that is not fed breaks into beads (the Rayleigh-Plateau instability of a rivulet); along a fed
// rivulet the flow evens the depth out faster than this pulls (a few um of ripple at 0.1 mm), so it keeps running. A neighbour off
// the glass is passed as wet with no water: the line never empties into the frame along itself.
RR_FN float SheetAlongLine(float h, bool wetPlus, bool wetMinus, float hPlus, float hMinus, float tie) {
    bool plus = wetPlus && (hPlus > h || (hPlus == h && tie > 0.0f));
    bool minus = wetMinus && (hMinus > h || (hMinus == h && !(tie > 0.0f)));
    if (plus && minus) return (hPlus > hMinus || (hPlus == hMinus && tie > 0.0f)) ? 1.0f : -1.0f;
    return plus ? 1.0f : (minus ? -1.0f : 0.0f);
}

// Whether a cell of film-level water recedes into a wet neighbour holding hNear (m), the cell beyond it on the same side holding hFar:
// when that neighbour holds kSheetPullDepth or more, or is the thinner edge of such water beyond it. A receding line leaves its trail film
// and takes the rest back into the sheet behind it; but damp glass beside water only a little over the wet depth is a film beside a
// film, not an edge beside the sheet that drains it: pulled into it from both sides, the damp cells kept such strips one cell wide and fed
// them as fast as the line rule drained them (rain_lab spray_truck_80, High 60 Hz, pass + 1.5 s: lines across the slope at a median
// 31 um, their neighbours at a median 15 um, on the thin far side; the fix3c step: 576 such cells, 235 when only strips one cell wide
// stopped pulling, 153 with this rule, both with the film flowing). That water flows as a film instead (SheetFluxEO from
// kSheetPrewetSheetDepth). The callers pass the result as the neighbour's wet flag for a cell under the wet depth (the frame, off the
// glass, stays wet).
RR_CONST float kSheetPullDepth = 2.0f * kSheetWetDepth; // m
RR_FN bool SheetFilmPulls(float hNear, float hFar) { return hNear >= kSheetPullDepth || (hNear >= kSheetWetDepth && hFar >= kSheetPullDepth); }

// Retraction (m^2/s out through each face: x east, y west, z north (up), w south). A thin cell (h_res < h < e_r) at a contact line
// (a dry 4-neighbour) or at a hole site recedes at U_r (1 - h/e_r)^2, unless the glass pins it there. An edge cell moves its water
// along the line's normal, from its dry side to its wet side, split over the axes that have one; an interior hole site sends a
// quarter to each neighbour. It never pulls sideways toward a thicker neighbour: that made one-cell striations (anti-diffusion at the
// grid scale). A cell whose two neighbours on one axis are both dry - a line one cell wide along the other axis, or its end - has no
// normal on that axis: its water goes along the line (SheetAlongLine), so that no line stays one cell wide by the grid's accident:
// across the slope it beads where the gate holds it, along the slope it drains into its head and beads once nothing feeds it. Without
// that direction such cells held their water for good: one-cell hairs across the slope, comb threads along it (rain_lab
// spray_truck_80 at pass + 4.5 s: 1868 such cells, 4.8 mL; spray_truck_parked: runs of up to 33 cells). The dirt does not hold a
// line's water along it: it pins a sheet's receding edge, and a line one cell wide - narrower than the cell and far narrower than
// the dirt's 27 mm patches - has no edge for it to hold, only a length to bead along (a pinned stretch of a line across the slope
// stayed for good). A cell dry on all four sides is the events pass's (it gathers into its diagonal neighbour or beads).
// A cell of film-level water recedes only into the sheet proper (SheetFilmPulls: the callers pass other wet neighbours as dry).
// hE .. hS: the neighbours' depths (m, 0 off the glass); downhill: the in-plane gravity (m/s^2, its sign on each axis breaks ties
// along a line). The callers pass a neighbour off the glass as wet: the frame holds a contact line (Gibbs' criterion at an edge),
// so water along it stays or leaves over the edge, and does not pull away from the frame into the glass; a thin strip along the
// frame with dry glass inside recedes into the frame (booked as out by the edge face).
RR_FN float4 SheetRetraction(float h, float hE, float hW, float hN, float hS, bool wetE, bool wetW, bool wetN, bool wetS, bool pinned,
                             bool holeSite, float2 downhill) {
    bool edge = !(wetE && wetW && wetN && wetS);
    bool lineX = !wetE && !wetW, lineY = !wetN && !wetS;
    bool oneCell = lineX != lineY; // a line one cell wide, or its end
    if (!(h > kSheetTrailDepth && h < kSheetPuddleDepth) || (pinned && !oneCell) || !(edge || holeSite)) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float r = 1.0f - h / kSheetPuddleDepth;
    float q = kSheetRecedeSpeed * r * r * h;
    if (!edge) return float4(0.25f * q, 0.25f * q, 0.25f * q, 0.25f * q);
    float px = (!wetW && wetE ? 1.0f : 0.0f) - (!wetE && wetW ? 1.0f : 0.0f);
    float py = (!wetS && wetN ? 1.0f : 0.0f) - (!wetN && wetS ? 1.0f : 0.0f);
    if (lineX && !lineY) py = SheetAlongLine(h, wetN, wetS, hN, hS, downhill.y);
    else if (lineY && !lineX) px = SheetAlongLine(h, wetE, wetW, hE, hW, downhill.x);
    float share = q / max(abs(px) + abs(py), 1.0f);
    return float4(max(px, 0.0f) * share, max(-px, 0.0f) * share, max(py, 0.0f) * share, max(-py, 0.0f) * share);
}

// ---- positivity limiter
// The factor on every flux out of a cell holding h (m) that would give outRate (m/s: its positive outflows, each over its cell
// length) for dt: each face flux is multiplied by the factor of its donor. A cell then never gives more than it holds, and the
// receiver still gets what the donor gives.
RR_FN float SheetLimiter(float h, float outRate, float dt) {
    return min(1.0f, kSheetLimiterKeep * h / max(dt * outRate, 1e-30f));
}

// ---- characteristic rate and the step rule
// The fastest kinematic wave of depth up to h on a face (m/s): the largest |q'(s)| = |2a s + 3b s^2| on [0, he], he = min(h, hc),
// and above hc the slope ud. It lies at he, or - when shear and gravity pull opposite ways, as on a windshield at speed - at the
// vertex s* = -a / (3b), where |q'| = |a s*|. The sum of the two terms' bounds, 2|a| he + 3|b| he^2, is up to 4 times larger
// there and asked for as many more substeps.
RR_FN float SheetWaveSpeed(float h, SheetFace f) {
    float he = min(h, f.hc);
    float speed = abs((2.0f * f.a + 3.0f * f.b * he) * he);
    if (f.a * f.b < 0.0f) {
        float s = -f.a / (3.0f * f.b);
        if (s < he) speed = max(speed, abs(f.a * s));
    }
    if (h >= f.hc) speed = max(speed, abs(f.ud)); // from the kink on: a little more water moves at ud
    return speed;
}

// A cell's characteristic rate R_i (1/s): the wave speeds on both axes over the cell lengths, summed (fx, fy: the coefficients of
// the cell's own shear). The kernel takes the greatest over the glass (ledger word 3).
RR_FN float SheetCellRate(float h, SheetFace fx, SheetFace fy, float invDx, float invDy) {
    return SheetWaveSpeed(h, fx) * invDx + SheetWaveSpeed(h, fy) * invDy;
}

// The rate the host steps a frame with (1/s): the ledger's greatest R_i (read back up to 3 frames late), the rate it used last frame
// decaying over 0.25 s, and the rate of this frame's deposit (the host knows its deepest layer).
RR_FN float SheetStepRate(float rateLedger, float ratePrev, float dt, float rateDeposit) {
    return max(max(rateLedger, ratePrev * exp(-dt / kSheetRateMemory)), rateDeposit);
}

// The capillary limit of a substep (s): 1 / (B lambda_max), B = sigma h'^3 / (3 mu) for the deepest water h' (capped at hCap),
// lambda_max = (4/dx^2 + 4/dy^2)^2 the largest eigenvalue of the 2-D fourth difference. 7.3 ms at 0.3 mm on 4.5 x 3.9 mm cells.
RR_FN float SheetCapillaryStep(float hMax, float hCap, float sigma, float invDx2, float invDy2) {
    float h = max(min(hMax, hCap), 1e-6f);
    float l = 4.0f * (invDx2 + invDy2);
    return 1.0f / (sigma * h * h * h / (3.0f * kSheetViscosity) * l * l);
}

// Substeps of a frame of dt seconds (returns N; dtSub the substep, s): dtMax = min(courant / rate, dtCap) and N = ceil(dt / dtMax),
// at least 1, with the substep dt / N. Past maxSteps the sheet runs in slow motion instead of blowing up: N = maxSteps and the
// substep stays dtMax, so the frame advances only N dtMax < dt.
RR_FN int SheetSubstepsAt(float dt, float rate, float dtCap, float courant, int maxSteps, RR_OUT(float) dtSub) {
    float dtAdv = rate > 0.0f ? courant / rate : 1e30f;
    float dtMax = min(dtAdv, dtCap);
    float want = ceil(dt / dtMax);
    if (want > (float)maxSteps) {
        dtSub = dtMax;
        return maxSteps;
    }
    int n = max((int)want, 1);
    dtSub = dt / (float)n;
    return n;
}

// The step rule of plan section 4.5: N = clamp(ceil(dt R 1.25 / 0.6), 1, 24) and the capillary limit, slow motion past 24.
RR_FN int SheetSubsteps(float dt, float rate, float dtCap, RR_OUT(float) dtSub) {
    return SheetSubstepsAt(dt, rate, dtCap, kSheetCfl / kSheetCflMargin, kSheetMaxSubsteps, dtSub);
}

// ---- the Courant cap: following a thickening sheet
// The host reads the rate back 2 to 4 frames late (more in the game, whose read-back waits for the GPU), and while a sheet thickens its
// rate grows within that lag - and within a frame: the frames met Courant numbers over 1 in 1.26 % of the substep rows of the fix3a step's
// matrix, mostly at 15 Hz (5.82 on spray_car_80 at Experimental 15 Hz, where a rivulet the air drove into the glass's top corner deepened
// from 0.06 to 0.28 mm in three frames, the rate three times what the last reading showed within one frame; 3.49 on spray_truck_moderate
// at High 15 Hz). So each substep holds what a cell gives and takes to what its characteristic rate allows at kSheetCourantCap
// (SheetCourantFactor): the step rule plans at the presets' Courant number, so the cap acts only where the rate outran the rule, and there
// the cell's water moves as if its waves ran at the cap (a local slow motion), never at a Courant number the scheme is not stable at. The
// scan (SheetFlux_PresetsCourantIsStable: uniform sheets of 0.05-1 mm, parked and under 3 Pa, 15-144 fps): the noise decays to 0.511 of
// itself in 2 s at the presets' 0.70, and as much stepped at 0.75, where the cap holds every cell to 0.72; with no cap (the fix3a step) it
// decayed only to 0.958 at 0.75, grew 1.33 times at 0.80 and 10.7 times at 0.85. At the first cap, 0.9, a capped cell evolved as the
// scheme does where it grows (the review's R4S-7): the cap sits at 0.72, as far inside the stable range as the presets' 0.70, just over it
// so that it binds only where a cell outran the plan (tests/test_sheet_flux.cpp SheetFlux_CourantCapHoldsTheScheme: a sheet stepped at
// Courant 1.0 grows without the cap and decays with it). The step rule still takes the uncapped rate (ledger word 3), so it catches up with
// the sheet a few frames later and the cap lets go.
RR_CONST float kSheetCourantCap = 0.72f;
// The factor on every face flux of a cell whose characteristic rate is `rate` (1/s) in a substep of dt (s): 1 while rate dt stays at or
// under the cap, else the cap over it. A face takes the smaller of its two cells' factors (the same flux for both, so the water is kept):
// each of a cell's faces then carries at most the share of the cell's rate the cap allows, and the update moves the cell at a Courant
// number of at most kSheetCourantCap.
RR_FN float SheetCourantFactor(float rate, float dt) { return min(1.0f, kSheetCourantCap / max(rate * dt, 1e-30f)); }
// The depth (m) under which no cell can reach the cap in a substep of dt (s): the shallowest at which SheetCellRate with the faces fx, fy
// (the pane's strongest drive, on each axis the shear taken along gravity) reaches kSheetCourantCap / dt, by bisection; 1 (m) when not
// even water at the mobility cap does (the rate grows no further above it). The kernel works the factor out only for cells deeper than
// this (SheetConstants.limits.z).
RR_FN float SheetCourantSafeDepth(SheetFace fx, SheetFace fy, float invDx, float invDy, float dt) {
    float want = kSheetCourantCap / max(dt, 1e-9f);
    float hi = kSheetMobilityCap;
    if (SheetCellRate(hi, fx, fy, invDx, invDy) < want) return 1.0f;
    float lo = 0.0f;
    for (int k = 0; k < 24; ++k) {
        float mid = 0.5f * (lo + hi);
        if (SheetCellRate(mid, fx, fy, invDx, invDy) < want) lo = mid;
        else hi = mid;
    }
    return lo;
}

// ---- per-frame events
// Film-level water (under the wet depth) is not a sheet: each frame a cell hands h (1 - e^(-k dt)) of it to the water film (m). (Until
// then it flows as a film from kSheetPrewetSheetDepth on.)
RR_FN float SheetHandOver(float h, float dt) {
    return h < kSheetWetDepth ? h * (1.0f - exp(-kSheetHandOverRate * dt)) : 0.0f;
}

// Whether a head runs off as a drop (kSheetHeadStarve): h its depth (m), a head one cell wide (dryBelow, dryAside: its downslope
// neighbour and both neighbours across the slope dry), qIn the flux its upslope neighbour carries into it (m^2/s, the kinematic
// q of that cell's depth toward it; 0 or less for none), lenAlong its length along the slope (m). Its water over that supply is the
// time the trail would take to bring it again.
RR_FN bool SheetHeadStarves(float h, bool dryBelow, bool dryAside, float qIn, float lenAlong) {
    return h >= kSheetPuddleDepth && dryBelow && dryAside && !(qIn > 0.0f && h * lenAlong / qIn <= kSheetHeadStarve);
}

// The drop (bead) an isolated wet cell becomes, one with no wet cell among its 8 neighbours (m^3): (h - h_res) A when that is more
// than the smallest bead, else 0 and the water stays. A bead's cell keeps h_res.
RR_FN float SheetBeadVolume(float h, bool isolated, float cellArea) {
    float v = (h - kSheetTrailDepth) * cellArea;
    return isolated && h >= kSheetWetDepth && v > kSheetBeadVolume ? v : 0.0f;
}

// A cell's loose water (m of depth): what it gives its block's bead - all of it: a film that dewets into drops, a thin rivulet that
// breaks into them, leave dry glass between (a trail film on every cell of a light pass's near half was 5.7 mL more for the
// film). Film-level water over the trail film's depth (kSheetLooseFromDepth: a trail film a receding sheet, a bead or a blade left
// goes to the film), and the water of a
// thin cell (under e_r) of a line one cell wide across the slope: dry on both sides along the downslope axis (acrossIsY: the
// slope runs along y), so that no face can carry it down - the gate holds it, the retraction has no side to recede from - and a
// cell with no wet 4-neighbour at all (a diagonal chain). An isolated cell beads on its own (SheetBeadVolume); a line along the
// slope is a rivulet and drains along itself. wetE .. wetS as the retraction takes them (off the glass wet).
RR_FN float SheetLooseWater(float h, bool wetE, bool wetW, bool wetN, bool wetS, bool isolated, bool acrossIsY) {
    if (h < kSheetWetDepth) return h > kSheetLooseFromDepth ? h : 0.0f;
    bool across = acrossIsY ? (!wetN && !wetS) : (!wetE && !wetW);
    return !isolated && h < kSheetPuddleDepth && across ? h : 0.0f;
}

// The odds that a block holding enough loose water beads in a frame of dt seconds (kSheetDewetRate).
RR_FN float SheetDewetOdds(float dt) { return 1.0f - exp(-kSheetDewetRate * dt); }

// ---- a drop joining the sheet (shaders/sheet.hlsl CSSheetAbsorb)
// A drop that touches a water film coalesces with it within milliseconds, whatever its height: it joins the sheet wherever the sheet
// is drawn under its footprint - kSheetJoinDepth, the depth its contact line is drawn at (common/sheet_surface.hlsli kSheetEdgeMm), or
// more at the drop's centre and at its contact radius on four sides. A drop astride the contact line stays a drop, and a bead the sheet
// made is born where no wet neighbour lies, so the two forms do not flicker into each other. Not a drop a blade carries (its bow wave),
// nor a drop the sheet made less than kSheetAbsorbAge ago (kSheetMadeTheta): the sheet's own beads, sheds, starving heads, blocks' beads
// and thrown drops run off first. Every other drop joins at once, the film's beads too: exempt as well while they were flagged as the
// GPU's spawns (kDropSecondary), the rain the film beaded under the running sheet stood on it as some 4,300 dark-ringed beads, each for
// exactly 0.3 s, 240 born and 240 gone a frame at 60 Hz (rain_lab spray_truck_80 at pass + 4.5 s; the review's RV4-3: a raindrop on a
// film coalesces within milliseconds). Joining only where the sheet stood deeper than half the drop's cap height (at least 60 um), a median drop of 1.2 uL
// needed 0.27 mm, a 5 uL one 0.43 mm, while a hit leaves 0.12 mm on average: the rain and the spray's drops stood on the running sheet
// as beads for seconds (rain_lab spray_truck_close at pass + 4.5 s: 18,814 drops on a windshield under 0.08 mm or more of water, every
// one of them failing that rule; the review's RV3-2).
// Where the joined water goes: into the sheet while water is laid on it (the pass's flux over the fed flux, kSheetFedFlux, a slap, a
// test's deposit or the strip off the windshield's edge): the sheet is being thrown and runs. Once nothing is laid any more, the rain's
// drops still coalesce with the sheet they land on, but their water runs off with it at once (booked as out, ledger word 32): fed by
// all the rain it covered, the sheet held 280 mL on the whole windshield for as long as the rain fell, taking in and draining some 30
// mL/s (rain_lab spray_truck_80_30, heavy rain at 80 km/h, pass + 30 s; the rain's own drops held 50 mL beside it in the control) -
// the solver never stopped, and its time-out would have handed it all at once to the beads and the film. (The sheet drains no faster
// than its speed cap, 0.3 m/s, where the air at speed blows the rain's rivulets off the glass.)
RR_CONST float kSheetJoinDepth = 30.0e-6f; // m
RR_CONST float kSheetAbsorbAge = 0.3f;     // s
// The contact angle (SpawnRecord.theta, Drop.theta, rad) a drop the sheet made is born with: negative, so every rule of the drops reads
// it as the glass's own angle (DropTheta and the landing take a positive angle only), and the absorb pass knows the drop as the sheet's.
// A blade that carries it clears it (shaders/sim.hlsl); a drop merged into it keeps it, one it merged into does not.
RR_CONST float kSheetMadeTheta = -1.0f;
RR_FN bool SheetMadeDrop(float theta) { return theta < 0.0f; }
// Whether a drop may join at all: not carried by a blade, not a drop the sheet made (SheetMadeDrop) less than kSheetAbsorbAge ago.
RR_FN bool SheetDropMayJoin(bool carried, bool madeBySheet, float age) { return !carried && !(madeBySheet && age < kSheetAbsorbAge); }
// The same with the drop's own age to join from (s; SheetJoinAge).
RR_FN bool SheetDropMayJoinAt(bool carried, bool madeBySheet, float age, float joinAge) { return !carried && !(madeBySheet && age < joinAge); }
// What leaves a wiper blade as drops - the water its bow wave throws off where it turns back, and the runners its overflow sends off its ends
// (shaders/sheet.hlsl CSSheetWipeEmit) - is born with this angle: one the sheet made (SheetMadeDrop), and the blade's (SheetBladeDrop). Each
// such drop joins the sheet from its own age, kSheetAbsorbAge plus up to kSheetBladeJoinSpread drawn from its seed (SheetJoinAge): a blade's
// drops are born together - a stroke end's throw in one frame -, and at one shared age all of them joined the unwiped sheet in one frame 0.3
// s later, as one region 0.3-1.16 mm deep some 11 x 20 cm across, which the events pass then beaded and shed cell by cell for 0.1 s - rows
// and columns of drops in rectangles outlined by contact lines (rain_lab spray_truck_80_wipers_slow, High 60 Hz, 13.35-13.45 s; the review's
// RV4-4). The events pass's own beads keep kSheetAbsorbAge.
RR_CONST float kSheetBladeTheta = -2.0f;
RR_CONST float kSheetBladeJoinSpread = 0.5f; // s
RR_FN bool SheetBladeDrop(float theta) { return theta < 0.5f * (kSheetMadeTheta + kSheetBladeTheta); }
// The age (s) from which a drop the sheet made may join it: a blade's drop (blade) from kSheetAbsorbAge on, plus a share of
// kSheetBladeJoinSpread its seed draws (uniform: a stroke end's throw joins over 0.3-0.8 s, a fiftieth of it a 60 Hz frame); the others at
// kSheetAbsorbAge.
RR_FN float SheetJoinAge(bool blade, uint seed) {
    return blade ? kSheetAbsorbAge + kSheetBladeJoinSpread * rr_unorm(rr_hash(seed ^ 0x2F6B1D53u)) : kSheetAbsorbAge;
}
// Whether a joined drop's water stays in the sheet: something is laid on it this frame (fluxMmPerS: the spray's mean flux over the glass,
// mm/s; laysElse: a slap, a test's deposit or the edge's strip).
RR_FN bool SheetJoinFeeds(float fluxMmPerS, bool laysElse) { return laysElse || fluxMmPerS > kSheetFedFlux * 1000.0f; }
// Whether the sheet is drawn under a drop's footprint: its depth (m) at the drop's centre and at its contact radius east, west, north
// and south (read as the GPU's linear sampler reads the cells) all kSheetJoinDepth or more.
RR_FN bool SheetDropJoins(float hCentre, float hE, float hW, float hN, float hS) {
    return min(min(hCentre, hE), min(min(hW, hN), hS)) >= kSheetJoinDepth;
}
// A drop lying in the sheet joins it over its own footprint: a drop of a puddle's height or more is about that deep over its contact
// area. Given whole to the 2 x 2 cells around its centre, the multi-millilitre runners the wipers' stroke ends make (rain_lab
// spray_truck_80_wipers_slow: 2-6.5 mL, absorbed where the bow wave's band lies at the shed depth) made cells 18-350 mm deep for a
// frame or two (the review's A).
// The footprint's radius (mm) of a drop of volumeUl (uL) at contact angle theta (rad): the spherical cap's, or the disc of a puddle's
// height (2 l_c sin(theta / 2), 2.29 mm at 49.5 deg) that holds the volume, whichever is wider (the disc from about 0.6 mL at 49.5 deg).
// Over it the drop is 1.2 mm deep on average at 95 uL (where its cap reaches the puddle's height), 2.29 mm from 0.6 mL on.
RR_FN float SheetDropFootprintMm(float volumeUl, float theta) {
    float puddleMm = 2.0f * kCapillaryLength * 1e3f * sin(0.5f * theta);
    return max(ContactRadiusMm(volumeUl, theta), sqrt(max(volumeUl, 0.0f) / (kPiF * puddleMm)));
}
// cells: the farthest a drop's water reaches from its centre's cell either way (a runner of a few millilitres joining a sheet of 0.15 mm
// needs about eleven, SheetJoinGainMm; only drops that large reach that far). A drop whose bump would reach further joins only what a bump
// as wide as the reach holds at its bound and stays a drop with the rest (SheetJoinFitNl), which joins on the next frames as it runs on.
RR_CONST float kSheetAbsorbReach = 12.0f;
// A drop joining a sheet thinner than the mobility cap spreads as far as it must not to raise the water past the depth the frame's step
// rule stepped for (the host's deepest: the ledger's deepest cell and every layer laid since): the rate a cell's waves run at grows with
// its depth up to the cap, and the rule takes it a few frames late. A big drop joining a fresh, thin sheet - a parked pass's drops of
// tens of microlitres - stood as a bump of up to a puddle's height over its footprint, and the frames met a Courant number of 3.7
// (rain_lab spray_truck_parked, High 60 Hz; 0.89 with the old rule, which joined none of them). The drop's water then lies as the
// coalesced film it becomes within milliseconds (a bump a millimetre high on a near-vertical pane runs off as a rivulet's head at once).
// Each cell may still gain kSheetJoinGainShare of what it holds.
RR_CONST float kSheetJoinGainShare = 0.1f;
// Whatever the step: a joining drop raises no cell by more than the sheet holds there (kSheetJoinLocalGain of it, the join depth's worth
// at least), nor past the depth the sheet sheds a head at. The drop's water spreads into the water it touches - its contact line is gone,
// and on glass a bump of a drop's height over a thin film runs off as that film's thickest part - instead of standing on it as an island
// one or two cells wide: on a film a little over the wet depth, the rain's drops of 0.3-10 uL made bumps of 20-65 um on single cells, the
// one-cell lines across the slope and lone wet cells that the contact-line rules then held (rain_lab spray_truck_80, High 60 Hz, pass +
// 1.5 s: 576 such line cells on the thin far side, 173 with the old join rule; the fix3c step). And a runner of millilitres - the thrown
// water a fast blade leaves at its stroke end, merged as it ran down - joined over its own footprint at a puddle's height, 2.3-2.7 mm, in
// blobs of up to 12 mL past the stroke's end (High 15 Hz, spray_truck_80_wipers).
RR_CONST float kSheetJoinLocalGain = 1.0f;
// The most (mm) a joining drop may raise the sheet where it stands hereMm deep, the frame having been stepped for stepMm and the sheet
// shedding heads deeper than shedMm (mm). It holds for each drop's peak, to within the grid's sampling of the bump (a tenth; 0.161 mm for
// a bound of 0.150 in tests/test_sheet_flux.cpp SheetFlux_LargeJoinHoldsTheBound): a drop too large for a bump within the reach joins only what fits
// (SheetJoinFitNl) - cut to the reach instead, the bump flattened toward a square and a 3 mL drop on 0.15 mm stood 0.47 mm against the
// bound's 0.30 mm (2.1 times; 3.8 times at 6.2 mL; the review's R4S-5) -; and a frame's joins see each other where they would stack: a drop
// laid as a bump (wider than a cell) reserves its peak in its centre cell's share of the frame's impacts, and waits a frame where other drops
// already raised that cell this frame past its bound (CSSheetAbsorb; the CPU reference's JoinDrops). Read alone, every join of a frame took
// the same sheet and their peaks stacked (the review's RV4-4).
RR_FN float SheetJoinGainMm(float hereMm, float stepMm, float shedMm) {
    float baseMm = max(hereMm, kSheetJoinDepth * 1000.0f);
    float least = kSheetJoinGainShare * baseMm;
    float gain = max(min(kSheetJoinLocalGain * baseMm, shedMm - hereMm), least);
    float capMm = kSheetMobilityCap * 1000.0f;
    // (at or over the cap, or the step's depth, the waves there run at the cap's rate already)
    if (hereMm < capMm && stepMm < capMm) gain = min(gain, max(stepMm - hereMm, least));
    return gain;
}
// The footprint's radius (mm) of a drop of volumeUl (uL, contact angle theta) joining where the sheet stands hereMm deep (the frame stepped
// for stepMm, heads shed past shedMm, mm): SheetDropFootprintMm, or the disc over which the drop adds no more than SheetJoinGainMm, whichever
// is wider.
RR_FN float SheetJoinFootprintMm(float volumeUl, float theta, float hereMm, float stepMm, float shedMm) {
    float foot = SheetDropFootprintMm(volumeUl, theta);
    return max(foot, sqrt(max(volumeUl, 0.0f) / (kPiF * SheetJoinGainMm(hereMm, stepMm, shedMm))));
}
// The half-width (in cells of cellMm, mm) of the square a drop of footprint radius footMm (mm) spreads into: the square of the disc's
// area (side sqrt(pi) r, so a cell it covers gains the drop's mean depth over its footprint), at least one cell wide - a small drop's
// square is one cell, which gives the bilinear weights of its centre - and reaching at most kSheetAbsorbReach cells either way.
RR_FN float SheetAbsorbHalfCells(float footMm, float cellMm) {
    return clamp(0.88622693f * footMm / max(cellMm, 1e-3f), 0.5f, kSheetAbsorbReach + 0.5f);
}
// The square's centre (cells, cell i spanning [i, i + 1]) moved onto a glass of n cells: a footprint at an edge lies against it, not past
// it (its water would pile into the edge's cells). For the square of a drop no wider than a cell either way only - it moves a cell at
// most; a bump is cut by the edge instead (SheetJoinWeight).
RR_FN float SheetAbsorbCentre(float c, float halfCells, float n) {
    return n >= 2.0f * halfCells ? clamp(c, halfCells, n - halfCells) : 0.5f * n;
}
// How much of cell i (cells: [i, i + 1]) the span [c - halfCells, c + halfCells] covers (cells; summed over the cells it is 2 halfCells).
RR_FN float SheetAbsorbCover(float c, float halfCells, int i) {
    return max(min(c + halfCells, (float)i + 1.0f) - max(c - halfCells, (float)i), 0.0f);
}
// A footprint wider than a cell (its square's half-width over one cell on either axis) is laid as a smooth bump instead of the square:
// the weight (1 - (d / R)^2)^2 at a cell centre d (mm) from where the drop joins, R = kSheetJoinSmooth times the footprint's radius, so
// that the bump's peak is the uniform disc's depth (the kernel holds a third of its peak times the disc's area pi R^2). Spread as a flat
// square, a joining runner of millilitres - the merged throw of a fast blade's stroke end - stood as a plateau 10-25 cells wide with
// straight sides along the grid, and the footprints along the stroke end's line stacked into a staircase of squares (rain_lab
// spray_truck_80_wipers, High 15 Hz; the fix3c step).
RR_CONST float kSheetJoinSmooth = 1.7320508f; // sqrt(3)
RR_FN float SheetJoinWeight(float dMm, float radiusMm) {
    float q = saturate(1.0f - (dMm * dMm) / max(radiusMm * radiusMm, 1e-6f));
    return q * q;
}
// The bump's radius (mm) for a footprint of footMm (mm) on cells of cellMm (mm, the shorter side): kSheetJoinSmooth times the footprint,
// no wider than the reach (kSheetAbsorbReach and a half cells), so that the bump is always whole and round within the cells it is laid
// over. The bump is laid where the drop joins: at the glass's edge it is cut there, and the part past the edge leaves the glass over it
// (booked as out over that edge). Moved onto the glass instead, so that the whole reach fitted, a drop joining by the bottom edge laid its
// water up to 12.5 cells (49 mm) higher, against gravity (the review's R4S-5).
RR_FN float SheetJoinBumpMm(float footMm, float cellMm) { return min(kSheetJoinSmooth * footMm, (kSheetAbsorbReach + 0.5f) * cellMm); }
// What of a drop of nl (nL) joins this frame over a bump whose weights sum to weightSum (the centre cell's weight 1, cells off the glass
// counted: their water leaves the glass): all of it while the bump's peak, nl / weightSum, stays within the bound peakNl (nL over a cell:
// SheetJoinGainMm), else what the bump holds at it. The rest stays a drop.
RR_FN uint SheetJoinFitNl(uint nl, float weightSum, float peakNl) {
    float fit = floor(max(peakNl, 1.0f) * max(weightSum, 1.0f));
    return (float)nl <= fit ? nl : (uint)fit;
}
// The edge of a glass of nx x ny cells a cell (column x, row y down the glass; off the glass) lies past - the one it lies furthest past - in
// the order of the ledger's edge words (common/sim_shared.hlsli kLedgerOutLeft + it): 0 left, 1 right, 2 top, 3 bottom.
RR_FN uint SheetCellEdgePast(int x, int y, int nx, int ny) {
    int left = -x, right = x - (nx - 1), top = -y, bottom = y - (ny - 1);
    uint edge = 0u;
    int most = left;
    if (right > most) { edge = 1u; most = right; }
    if (top > most) { edge = 2u; most = top; }
    if (bottom > most) edge = 3u;
    return edge;
}

// ---- where the events pass's drops are born in their cell
// A bead, a shed drop, a starving head: at a point inside its cell drawn from a hash of the cell and the frame (u, v uniform in [0, 1)), over
// the whole cell, never at the cell's centre or a fixed share of it. At the centre (a bead) or the middle of the downslope edge (a shed),
// a jitter of a third of a cell at most, a region that crossed a rule's threshold in one frame drew the cell lattice: rows and columns of
// drops in rectangles (rain_lab spray_truck_80_wipers_slow, High 60 Hz, 13.35-13.45 s; the review's RV4-4).
// A bead: anywhere in the cell around `centre` (glass m; its cell, or a body's centroid) of cellSize (m).
RR_FN float2 SheetBeadSpot(float2 centre, float2 cellSize, float u, float v) { return centre + (float2(u, v) - 0.5f) * cellSize; }
// A drop shed downslope (way: the unit step down the slope in glass space, +-1 on one axis): anywhere across the cell, and along the slope
// in its downslope half, from the middle to the downslope edge, where the head that sheds it lies.
RR_FN float2 SheetShedSpot(float2 centre, float2 cellSize, float2 way, float u, float v) {
    float2 across = float2(abs(way.y), abs(way.x)); // the other axis
    return centre + across * (u - 0.5f) * cellSize + way * (0.5f * v) * cellSize;
}

// ---- compact bodies and corner contacts (the events pass, before the beads)
// Water that has drawn together into a small body is a drop already, below the grid's scale. A body is the wet cells of a wet
// cell's 3 x 3 window when every cell two away from that cell is dry (the window holds the whole body); its water gathers into its
// anchor - of the cells whose window holds it, the one that ranks highest - which then beads as one drop with the body's water
// while the budget lasts. A draining patch that ended as a 1 mm body of 90-105 uL crawled down the grid with one-cell trails
// (rain_lab sheet_patch_thin, and a car's pass at Experimental: 0.86-1.05 mm bodies); on glass a body that large runs off as a
// drop, and a pair of wet cells receding into each other is a small drop too. A wet cell that touches wet water only at a corner
// (no wet 4-neighbour) gives its water to its deepest such neighbour when that one ranks above it: two puddles touching at a corner
// are one, and a checker of single cells, which no face can move, collects into the cells that rank highest and beads from there.
// Not while a deposit is laid (the body is still growing). The ranking: the deeper cell first, then a hash of the cell, so equal
// depths settle with no drift.
RR_FN uint SheetCellKey(int x, int y) { return rr_hash2((uint)x, (uint)y); }
RR_FN bool SheetRanksAbove(float hA, uint keyA, float hB, uint keyB) { return hA > hB || (hA == hB && keyA > keyB); }

// The share of its excess over the keep depth that water deeper than a head holds gives its downslope neighbour in a frame of dt
// seconds, with no drop to be made (len: the cell's length along the slope, m): it moves at kSheetFallSpeed at any frame rate.
RR_FN float SheetFallShare(float dt, float len) { return 1.0f - exp(-dt * kSheetFallSpeed / max(len, 1e-4f)); }

// ---- dewetting: holes in a thin film (the review's RV4-2)
// Windshield glass is partially wetting (a contact angle of 20-40 deg): a film thinner than the puddle height 2 l_c sin(theta / 2) (1.2 mm
// at 25 deg) is metastable. Once a hole opens - where a raindrop's crater reaches the glass, or at a defect - it grows at the dewetting
// speed, its receding contact line gathering the film into a rim; the rim breaks into beads and runners that the air and gravity drive,
// and the glass is back to the rain's own look within seconds. Nothing opened a hole in a thin film before: one heavy pass left a film of
// 44-73 um over 70-98 % of the glass for 10-30 s (rain_lab spray_truck_80_30), a clear wavy window in the misted windshield, while the
// solver ran on.
// The holes are a field (shaders/sheet.hlsl CSSheetEvents; the texture pair sheetHole): a cell keeps the hole it lies in or that comes
// toward it - the hole's nucleus (glass m) and the radius its front has reached on the cell's ray - and each frame takes, of its own and
// its 8 neighbours', the hole whose front lies farthest past its centre (SheetHoleOffer), then every front advances at the dewetting
// speed. A cell is covered once the front has passed its centre. The distance is the true one to the nucleus, so a hole is a disc at any
// angle to the grid (the holes run ahead of their fronts a cell a frame, faster than any front), and two fronts meet on the line between
// their nuclei.
// - A hole opens (kSheetHoleSeed, its crater) where a raindrop strikes a film thinner than kSheetStrikeDepth (CSSheetAbsorb marks the cell,
//   kSheetStrikeBit), with the odds SheetStrikeOdds, and at the glass's defects - its dirt d(x) - at kSheetDefectRate per m^2 and second.
// - No hole opens, grows or stays where the frame lays more than kSheetDewetFedFlux (the spray still feeding the sheet), nor on glass that
//   holds no sheet (a front stops at dry glass), nor on a line one cell wide between dry or covered glass (where two rims met: a ridge,
//   which the events pass beads as a line). A covered cell found kSheetHoleHealDepth deep was flooded - water ran into the hole faster than
//   its rim held it back - and lets go of the hole for kSheetHoleHold.
// - A covered cell's water moves out, away from the nucleus, at kSheetDewetPush times the dewetting speed (SheetDewetPush: through its
//   faces in the substeps, so the water is kept exactly): the rim is sheet water, which the substeps carry on (down the glass as a runner
//   where it is heavy) and the events pass beads where it ends as lines, bodies and heads.
RR_CONST float kSheetDewetAngle = 0.43633231f; // rad: 25 deg, the receding angle of the glass the drops use (55 / 25 deg)
RR_CONST float kSheetDewetLog = 15.0f;         // ln(L / a): the contact line's outer over its molecular length (10-20)
// The dewetting speed (m/s) of the viscous regime, V = sigma theta^3 / (9 mu ln(L / a)) [derived]: 4.5 cm/s at 0.0728 N/m and 25 deg (1.9
// cm/s at 20 deg, 11 cm/s at 32 deg).
RR_FN float SheetDewetSpeed(float sigma) {
    return sigma * kSheetDewetAngle * kSheetDewetAngle * kSheetDewetAngle / (9.0f * kSheetViscosity * kSheetDewetLog);
}
// A raindrop (a median 1.2 mm at 20-25 m/s: a Weber number of some 10^4) striking a film under about a quarter of its size spreads into a
// crater 5-9 times its size that reaches the glass, on a floor of D Re^-1/2 ~ 10 um, which ruptures on partially wetting glass [estimate]:
// the odds of a hole fall from 1 on a bare film to 0 at kSheetStrikeDepth. A driven sheet of 0.1-0.3 mm is fed while the spray lands
// (kSheetDewetFedFlux); the thick near half of a heavy pass's sheet drains at 0.12-0.16 mm (rain_lab spray_truck_80_30, pass + 1.5 s to
// + 4.5 s): odds of a half to a fifth.
RR_CONST float kSheetStrikeDepth = 0.3e-3f; // m
RR_FN float SheetStrikeOdds(float h) { return saturate(1.0f - h / kSheetStrikeDepth); }
// The flag CSSheetAbsorb sets in a cell's impacts (nL, R32_UINT) when a raindrop that has just landed strikes the sheet there.
RR_CONST uint kSheetStrikeBit = 0x80000000u;
RR_CONST float kSheetHoleSeed = 3.0e-3f;    // m: a hole's radius at birth, the strike's crater (over e / theta, 0.2-0.5 mm, the least a
                                            // hole in a film of 0.1-0.2 mm grows from)
// The glass's dust and stains open holes at this rate per m^2 and second where the dirt d(x) is 1 (in proportion to it), in a film thinner
// than kSheetDefectDepth (the odds fall from 1 on a bare film to 0 there: a defect of some tens of micrometres pierces a film of its own
// size, not a draining sheet) [estimate]. A small rate: with the dirt's mean of about 0.3 and odds of a half, 0.6 holes per m^2 and second,
// and fronts at 4.5 cm/s cover 1 - exp(-pi/3 rate V^2 t^3) of a film - a third in 6.5 s, four fifths in 11 s: a thin film with no rain on it
// breaks up within some seconds; in rain the strikes open holes far faster. At 40 per m^2 and second, up to 0.1 mm, four holes opened in
// the trail films of a draining band of 0.3 mm on parked glass (rain_lab sheet_band_parked, no rain) and grew through it: its rivulets
// ran 31 cm, 2.0-2.7 cm apart, against 26 cm and 1.8-1.9 cm with none (up to the strike's depth, 35 cm and 2.3-4.8 cm).
RR_CONST float kSheetDefectRate = 4.0f;     // 1/(m^2 s)
RR_CONST float kSheetDefectDepth = 0.1e-3f; // m
RR_CONST float kSheetDewetFedFlux = 30.0e-6f; // m/s: a cell laid faster than this is fed: the hit's splash (60-600 um/s on the near half in
                                              // its first half second) re-lays a film on a crater faster than its rim draws back; the mist of
                                              // a pass's trail, landing as droplets on a dry spot, falls under it within about a second of
                                              // the first axle [estimate]
RR_CONST float kSheetHoleHealDepth = 2.0f * kSheetWetDepth; // m: a covered cell found this deep was flooded ...
RR_CONST float kSheetHoleSettle = 1.5f;     // ... once its front lies this many cells past its centre: until then it still drains (a cell
                                            // the front has just passed holds the film and the rim it took: tested at once, every cell of
                                            // a 0.12 mm film let go of its hole the frame after it was covered, and the holes stood still)
RR_CONST float kSheetHoleHold = 0.25f;      // s: a flooded cell stays out of holes this long
RR_CONST float kSheetDewetPush = 4.0f;      // a covered cell's water moves out at this many times the dewetting speed (an e-fold in
                                            // 25 ms on a 4.5 mm cell, while its front moves on 1.1 mm: it is drained long before its
                                            // front has gone kSheetHoleSettle cells on, 0.15 s)
// The rim breaks into drops: a rim of a few millimetres is unstable (Rayleigh-Plateau) and leaves beads some 1-2 cm apart, of tens of
// microlitres, which slide off as runners. The events pass gathers, block by block (kSheetBlockCells), the water the rim cells - cells beside
// a covered one - hold over kSheetRimKeep, and makes it one drop once the block holds kSheetRimBead of it. Kept as sheet water, the rims
// of a heavy pass's holes stood 1-1.35 mm deep and drained as a network of one-cell lines for some seconds (rain_lab spray_truck_80, the
// fix4a step). Beaded, a heavy pass's sheet is gone 4-5 s after the pass; the heaps between holes and the runners they send down still
// stand over the mobility cap for some 2 s of it and hold the step rule's rate at its saturation meanwhile (7 substeps a frame at 60 Hz,
// against 5 for fix3b's sheet, which never dewetted).
RR_CONST float kSheetRimKeep = 0.15e-3f;    // m: a drained film's depth (0.12-0.16 mm), under the mobility cap (0.3 mm), from which the
                                            // waves' speed and the step rule's rate saturate
RR_CONST float kSheetRimBead = 3.0e-9f;     // m^3: 3 uL, what a lone rim cell holds over the keep depth at the mobility cap (0.31 mm on a
                                            // 4.5 x 4.1 mm cell): at 15 uL a block's lone heads of a millimetre stayed, at 6 uL rims stood
                                            // over the cap and set the step rule's rate (rain_lab spray_truck_80, the fix4a step)
// A cell's hole: the nucleus, the radius its front has reached on the cell's ray (0: none), and how long the cell stays out of holes after
// a flood. Stored as a float4 texel (SheetHoleTexel).
struct SheetHole {
    float2 c;   // the nucleus (glass m: x from the pane's centre line, y up from its bottom edge)
    float r;    // m
    float hold; // s
};
RR_FN SheetHole SheetHoleOf(float4 v) {
    SheetHole o;
    o.c = float2(v.x, v.y);
    o.r = v.z;
    o.hold = v.w;
    return o;
}
RR_FN float4 SheetHoleTexel(SheetHole o) { return float4(o.c.x, o.c.y, o.r, o.hold); }
RR_FN bool SheetHoleCovers(SheetHole o, float2 x) { return o.r > 0.0f && length(x - o.c) <= o.r; }
// A cell's hole at the start of a frame's step (x: the cell's centre, glass m): what it keeps of last frame's (own), whether it may hold one
// at all this frame (eligible) and the score of what it keeps (how far its front lies past the centre, m; -1e30 for none). h: the cell's
// depth now (m: after the frame's deposit and the drops that joined); fed: the frame lays more than kSheetDewetFedFlux on it; ridge: its two
// neighbours along an axis are both dry or covered (or off the glass); cell: the cell's length (m, the larger side); dt: the frame (s).
RR_FN SheetHole SheetHoleBegin(SheetHole own, float2 x, float h, bool fed, bool ridge, float cell, float dt, RR_OUT(bool) eligible,
                               RR_OUT(float) score) {
    bool covered = SheetHoleCovers(own, x);
    SheetHole o;
    o.c = own.c;
    o.r = own.r;
    o.hold = max(own.hold - dt, 0.0f);
    if (covered && h >= kSheetHoleHealDepth && own.r - length(x - own.c) > kSheetHoleSettle * cell) { // flooded
        o.r = 0.0f;
        o.hold = kSheetHoleHold;
        covered = false;
    }
    // (water at a puddle's height is no film: a receding line stops at it - a rim that grew to it is a puddle, which beads or runs off, and
    // the front goes on once it has; swept on, a heavy close pass's rims heaped up to 7 mm where the spawn budget could not bead them)
    eligible = !fed && !(o.hold > 0.0f) && (covered || (h >= kSheetWetDepth && h < kSheetPuddleDepth && !ridge));
    if (!eligible) o.r = 0.0f;
    score = o.r > 0.0f ? o.r - length(x - o.c) : -1e30f;
    return o;
}
// What a neighbour offers the cell at x: its hole n (from last frame; its centre xn), the front as it reaches this cell. A front that has
// passed the neighbour while this cell could not follow it (fed, flooded, no sheet, a line) resumes from there, at most half a cell
// (halfCell, m) past the neighbour's centre: no jump over the time it waited. A hole the cell keeps from last frame (kept) keeps its own front.
RR_FN void SheetHoleOffer(RR_INOUT(SheetHole) best, RR_INOUT(float) bestScore, SheetHole kept, SheetHole n, float2 xn, float2 x, float halfCell) {
    if (!(n.r > 0.0f)) return;
    if (kept.r > 0.0f && n.c.x == kept.c.x && n.c.y == kept.c.y) return;
    float r = min(n.r, length(xn - n.c) + halfCell);
    float s = r - length(x - n.c);
    if (s > bestScore) {
        best.c = n.c;
        best.r = r;
        bestScore = s;
    }
}
// The end of the step: the hole the cell takes (best, its score), or one opened in it this frame (nucleate, its nucleus at `nucleus`) if
// that one lies farther past its centre, the front advanced by grow (m: the dewetting speed times the frame). Not eligible: none.
RR_FN SheetHole SheetHoleEnd(SheetHole best, float bestScore, float2 x, bool eligible, bool nucleate, float2 nucleus, float grow) {
    SheetHole o = best;
    if (!eligible) {
        o.r = 0.0f;
        return o;
    }
    if (nucleate && kSheetHoleSeed - length(x - nucleus) > bestScore) {
        o.c = nucleus;
        o.r = kSheetHoleSeed;
    }
    if (o.r > 0.0f) o.r += grow;
    return o;
}
// The odds that the glass's defects open a hole in a cell of cellArea (m^2) with dirt d(x) and depth h (m) in a frame of dt (s).
RR_FN float SheetDefectOdds(float dirt, float h, float cellArea, float dt) {
    return (1.0f - exp(-kSheetDefectRate * max(dirt, 0.0f) * cellArea * dt)) * saturate(1.0f - h / kSheetDefectDepth);
}
// What the substeps read of a covered cell (shaders/sheet.hlsl g_cell.w, which holds an uncovered cell's dirt, 0..1.5): the way out from
// its hole's nucleus c at the cell's centre x, as the share s = dx / (|dx| + |dy|) of it that goes along x (signed) and the sign of dy:
// -3 + s where dy >= 0, -6 + s below (in [-4, -2] and [-7, -5]; a half float keeps s to 0.004). No trigonometry in the substeps.
RR_FN float SheetHolePack(float2 x, float2 c) {
    float2 d = x - c;
    float n = abs(d.x) + abs(d.y);
    float s = n > 0.0f ? d.x / n : 0.0f;
    return (d.y >= 0.0f ? -3.0f : -6.0f) + s;
}
RR_FN bool SheetHolePacked(float w) { return w < 0.0f; }
// The packed way's shares (x the signed share along x, y the signed share along y; |x| + |y| = 1).
RR_FN float2 SheetHoleOutward(float w) {
    bool up = w > -4.5f;
    float s = w - (up ? -3.0f : -6.0f);
    return float2(s, (up ? 1.0f : -1.0f) * (1.0f - abs(s)));
}
// A covered cell's outflow (m^2/s through each face: x east, y west, z north (up), w south, as SheetRetraction's): its water over the trail
// film moves out along o (SheetHoleOutward's shares, glass frame: away from the nucleus) at kSheetDewetPush times speed (m/s, the dewetting
// speed), shared over the two faces o points through.
RR_FN float4 SheetDewetPush(float h, float2 o, float speed) {
    float q = kSheetDewetPush * speed * max(h - kSheetTrailDepth, 0.0f);
    return float4(max(o.x, 0.0f) * q, max(-o.x, 0.0f) * q, max(o.y, 0.0f) * q, max(-o.y, 0.0f) * q);
}

// ---- drive and glass maps
// Air shear on the film (Pa, along the air): C_f 0.5 rho_air |U| U, U the air speed outside the boundary layer (m/s).
RR_FN float2 SheetAirShear(float2 airOuter) { return airOuter * (kSheetSkinFriction * 0.5f * kSheetAirDensity * length(airOuter)); }

// Waves roughen a film deeper than 0.05 mm: the skin friction grows to 3x at 0.3 mm (h in m).
RR_FN float SheetWaveFactor(float h) { return 1.0f + 2.0f * smoothstep(0.05e-3f, 0.3e-3f, h); }

// The speed of the film's kinematic waves along a face (m/s): dq/dh at depth h (m), h (2a + 3b h) under the cap, its slope ud above.
// Faster than the water (2 u of a shear film, 3 u of a gravity film); where the air holds the film still against gravity (u = 0 at
// h = 3 tau / (2 rho g)) its waves still run down, as fast as gravity alone would move the water there (dq/dh = 0 only at tau / (rho g)).
RR_FN float SheetWaveSpeedAlong(float h, SheetFace f) { return h < f.hc ? h * (2.0f * f.a + 3.0f * f.b * h) : f.ud; }

// The film's own flow at depth h (m), from its own drive alone: the air's shear (airOuter, the air outside the boundary layer, m/s; the
// waves' roughness in) and gravity plus the truck's inertia along the glass (gt, m/s^2) - the u(h) = a h + b h^2 the substeps write,
// without the spray's push, deeper water moving as it does at the mobility cap - and the velocity of its kinematic waves, h (2a + 3b h)
// (m/s, glass frame). (The substeps' speed caps, which bind only on the deepest water at the strongest shear, are left out: the resolve
// takes a direction and a Reynolds number from it, on every texel of wet sheet.) The resolve draws the waves' crests across the waves'
// velocity (shaders/splat.hlsl): the spray's shear, a frame mean pulsed with every axle, turned the drawn velocity 6-33 deg a frame at
// 60 Hz and 42-173 deg at 30 Hz during a hit, so the crests jumped and boiled instead of travelling (rain_lab spray_truck_80; the
// review's R2V2); and across the water's own velocity they turned every way where air and gravity cancel.
struct SheetDrive {
    float2 u; // the film's mean velocity (m/s)
    float2 c; // its kinematic waves' velocity (m/s)
};
RR_FN SheetDrive SheetDriveFlow(float h, float2 airOuter, float2 gt) {
    float he = min(h, kSheetMobilityCap);
    float2 a = SheetAirShear(airOuter) * (SheetWaveFactor(he) / (2.0f * kSheetViscosity));
    float2 b = gt * (kSheetDensity / (3.0f * kSheetViscosity));
    SheetDrive d;
    d.u = he * (a + b * he);
    d.c = he * (2.0f * a + 3.0f * b * he);
    return d;
}

// Smooth value noise in [0, 1) at p (lattice units): hashed lattice values, smoothstep-interpolated.
RR_FN float SheetValueNoise(float2 p, uint seed) {
    float ix0 = floor(p.x), iy0 = floor(p.y);
    float fx = p.x - ix0, fy = p.y - iy0;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    uint ix = (uint)((int)ix0 + 65536), iy = (uint)((int)iy0 + 65536);
    float a = rr_unorm(rr_hash3(ix, iy, seed)), b = rr_unorm(rr_hash3(ix + 1u, iy, seed));
    float c = rr_unorm(rr_hash3(ix, iy + 1u, seed)), d = rr_unorm(rr_hash3(ix + 1u, iy + 1u, seed));
    return lerp(lerp(a, b, fx), lerp(c, d, fx), fy);
}

// The glass's pin map at glass point p (m), seeded per pane: x the hysteresis factor m(x) = 1 +- 0.3 on the glass's dcos, y the dirt
// d(x) in 0..1.5, where holes open (SheetHoleSite) and lines are held (SheetPinned). From glass-space hashes, so it does not change
// with the grid.
RR_FN float2 SheetPinMap(float2 p, uint seed) {
    float n1 = SheetValueNoise(float2(p.x / kSheetPinCorrelation, p.y / kSheetPinCorrelation), seed);
    float n2 = SheetValueNoise(float2(p.x / kSheetDirtCorrelation, p.y / kSheetDirtCorrelation), seed ^ 0x5bd1e995u);
    return float2(1.0f + kSheetPinAmplitude * (2.0f * n1 - 1.0f), clamp((n2 - 0.55f) / 0.35f, 0.0f, 1.5f));
}

RR_NAMESPACE_END

#endif
