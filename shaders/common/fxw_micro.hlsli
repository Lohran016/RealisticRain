#ifndef RR_FXW_MICRO_HLSLI
#define RR_FXW_MICRO_HLSLI
// Round 11 of the reference water (Config::waterLook = Reference; 2026-11-16): the real mini droplets. The user: "queria que visse as
// mini gotinhas, sinto falta delas, não essas estéticas, as reais que funcionavam e ficavam acumuladas no vidro onde não bate muita
// chuva, e também que caem naturalmente pq a chuva não cai sempre grossa, ela cai gotas de várias intensidades dependendo da
// intensidade da chuva", and "essas mini gotas da pesquisa é só pra nova chuva" (the classic water keeps its own). The design
//:
//  A  the drops' birth sizes follow the rain's rate: a table the CPU builds from the rain's own flux-weighted drop sizes
//     (src/simulation/micro_rain.h BirthSizeTable), mapped so that moderate rain keeps the uniform draw the look was fitted at.
//  B  a persistent micro map per pane (FxWater's micro map, shaders/fxw_water.hlsl CSFxMicro): the coverage, mean radius and
//     generation of the droplets too small to be drops, by the classic look's own micro field rules (shaders/fields.hlsl) on the
//     reference water's quantities - the pane's flux of sub-0.7 mm drops lands where no water stands, drop bodies and fresh trails
//     take them up, the blades wipe them, the impacts the new look does not draw overrun them, they dry by their size, and a trail that
//     dries thin beads into them (FxMicroStep).
//  C  drawn as the classic look's MicroDroplets drew them (shaders/composite.hlsl FxMicroDots: a lens of the world turned over, a dark
//     rim, a glint) on its 2.6 mm lattice, LINEARLY by the share of the pixel each covers; a small drop by the share of the pixel it
//     covers (4 points), and one the slope's reads cannot resolve as a lens of the outside (FxUnresolved).
//  D  a drop whose weight cannot free it stays where it landed (FxPinned).
// Shared by the shaders and the unit tests (tests/test_fxw_micro.cpp).
#include "common/compat.hlsli"
#include "common/fxw_rules.hlsli"

RR_NAMESPACE_BEGIN

// ---- A: the drops' birth sizes ----------------------------------------------------------------------------------------------------

RR_CONST uint kFxSizeEntries = 16u;
// The share u of the drops at the table's entry i (0..15): spaced cubically toward the top - spaced evenly, the whole 1 % tail of a
// storm's drops fell into the last interval -, the last entry at the 0.9999 quantile.
RR_FN float FxBirthU(uint i) {
    if (i >= kFxSizeEntries - 1u) return 0.9999f;
    float a = 1.0f - (float)i / 15.0f;
    return 1.0f - a * a * a;
}
// Where a pick u (0..1) falls between the entries (0..15): the inverse of FxBirthU's spacing.
RR_FN float FxBirthX(float u) { return 15.0f * (1.0f - pow(1.0f - saturate(u), 1.0f / 3.0f)); }

// ---- D: a small drop stays where it landed ----------------------------------------------------------------------------------------

// A drop already slower than `heldSpeed` whose weight (the force times its size, as the stick budget counts it) is under the weight
// that frees one, with no film flowing past, stands: contact-angle hysteresis pins a sub-critical drop - it does not crawl down the
// glass at a few millimetres a second once its time budget is spent (the reference's rule, which moved it by time alone). When the
// force grows (the air at speed, a gust, braking) the test fails and the drop moves as before.
RR_FN bool FxPinned(float speed, float heldSpeed, float weight, float releaseFrom, float flowSq) {
    return speed < heldSpeed && weight < releaseFrom && flowSq <= 0.001f;
}

// ---- B: the micro map -------------------------------------------------------------------------------------------------------------

// A texel, packed in 32 bits (R32_UINT, updated in place): 12 bits of coverage over [0, kFxMicroCoverMost], 10 bits of the droplets'
// mean radius on a log scale (kFxMicroRadiusLeast x 2^(code / kFxMicroRadiusSteps): 0.03 to 1.2 mm in steps of 0.36 %), 8 bits of
// generation (the droplets' places: a texel cleared deals new ones), 1 bit: the droplets a runner left (FxMicroTrail; their radius field
// then holds the classic's droplet size z), 1 spare. Every write rounds stochastically (`rc`, `rr`: 0..1, a hash of the texel and the
// frame): a frame's decay at a high frame rate is far under a 12-bit step and would round to nothing - the thick-water map's lesson ("in 8
// bits the scalar never fell").
RR_CONST float kFxMicroCoverMost = 0.6f;
RR_CONST float kFxMicroRadiusLeast = 0.03f; // mm
RR_CONST float kFxMicroRadiusSteps = 192.0f;
RR_FN uint FxMicroPack(float cover, float radiusMm, uint generation, float rc, float rr) {
    float cc = saturate(cover / kFxMicroCoverMost) * 4095.0f;
    uint c = (uint)min(floor(cc + saturate(rc)), 4095.0f);
    float rcode = max(log(max(radiusMm, kFxMicroRadiusLeast) / kFxMicroRadiusLeast) * (1.44269504f * kFxMicroRadiusSteps), 0.0f);
    uint r = (uint)min(floor(rcode + saturate(rr)), 1023.0f);
    return c | (r << 12u) | ((generation & 255u) << 22u);
}
RR_FN float FxMicroCover(uint v) { return (float)(v & 4095u) * (kFxMicroCoverMost / 4095.0f); }
RR_FN float FxMicroRadius(uint v) { return kFxMicroRadiusLeast * pow(2.0f, (float)((v >> 12u) & 1023u) / kFxMicroRadiusSteps); }
RR_FN uint FxMicroGeneration(uint v) { return (v >> 22u) & 255u; }
RR_CONST uint kFxMicroTrailBit = 1u << 30u;
RR_FN bool FxMicroTrail(uint v) { return (v & kFxMicroTrailBit) != 0u; }
RR_FN uint FxMicroMarkTrail(uint v, uint trail) { return trail != 0u ? (v | kFxMicroTrailBit) : (v & ~kFxMicroTrailBit); }

RR_CONST float kFxMicroCap = 0.55f;       // breath figures settle at about 55 % (the classic look's kMistCover)
RR_CONST float kFxMicroBeadRadius = 0.45f; // mm: a dried trail's beads at TrailDroplets 1 (the classic's 0.3 x TrailDroplets x a)
RR_CONST float kFxMicroBeadFrom = 0.45f;   // the trail under which a drying one beads, all of it from this less kFxMicroBeadSpan
RR_CONST float kFxMicroBeadSpan = 0.15f;
RR_CONST float kFxMicroWipeLeft = 0.03f;   // what a sound blade's pass leaves (the classic's 3 %)
RR_CONST float kFxMicroFilmMerge = 4.0f;   // a second: a fresh trail's film takes them up (the classic's kMistMerge)
RR_CONST float kFxMicroRefRadius = 0.42f;  // mm: the radius the drying rate is given at (the classic's mean droplet)
// The droplets a running drop leaves behind it as it runs (the classic's trail droplets, [Rain] TrailDroplets - "Ficou natural", the user,
// 2026-11-02; shaders/splat.hlsl PSTrail, composite.hlsl LeftDroplet): their size z = 0.3 x TrailDroplets x min(a, 2.2 mm) x (speed /
// 0.1 m/s)^0.22 - Bebber's 0.2-0.5 of the radius, the Landau-Levich film's thickening -, the reference water's runners being its large
// drops (a past 2.2 mm); as many as the classic's 45 % of 1.8 mm cells times a patch factor 0..2 - on this map's 2.6 mm cells a coverage
// of 0.574 a unit of patch, at most the cap.
RR_CONST float kFxTrailDropletSize = 0.66f;  // mm at TrailDroplets 1 and 0.1 m/s
RR_CONST float kFxTrailDropletCover = 0.574f;
RR_CONST float kFxRunnerFrom = 0.012f;       // m/s: slower than this a drop stands or crawls (round 9's hold; D pins it) - no droplets

// One texel of the map.
struct FxMicroTexel {
    float cover;  // 0..kFxMicroCap: the share of the glass under droplets
    float radius; // mm: their mean contact radius (droplets a runner left: their size z, FxTrailDropletRadius)
    uint gen;     // their places' generation
    uint trail;   // 1: the droplets the last runner left (kFxMicroTrailBit)
};
// What the rain and the glass bring the map (per pane: FxStep's micro rows; src/simulation/micro_rain.h ComputeMicroRain).
struct FxMicroRates {
    float deposit;    // a second: the coverage the rain's and the splash's small drops lay on open glass (with the panel's gains)
    float radiusIn;   // mm: those droplets' mean radius
    float coarsen;    // a second: the share of the glass the physical arrivals cover (those landing on a droplet merge with it)
    float overrun;    // a second: the footprints and lamellae of the impacts the new look does not draw
    float wet;        // 0..1: the share of the glass a splashing lamella's film keeps wet (no droplet lands or stays there)
    float beadGain;   // the share of a thin trail's drying that beads (0: TrailDroplets 0)
    float beadRadius; // mm
    float decay;      // a second: the drying of droplets of kFxMicroRefRadius (the classic's field0.y)
    float uptake;     // a second: what a drop's body over them takes
    float cap;
    float trailSize;  // mm: the size z a runner's droplets take at 0.1 m/s (kFxTrailDropletSize x TrailDroplets; 0: none)
    float trailGate;  // 0..1: how far a runner leaves droplets on this pane - not where the lamellae keep the glass wet, nor at speed,
                      // where the air drives the runners and they leave a film
};
// What the texel's glass holds this frame (shaders/fxw_micro.hlsl CSFxMicro: the water map's 2 x 2 texels under it, each through
// FxMicroChild - a quarter each).
struct FxMicroHere {
    float open;  // the share of the texel with no water standing now (each water texel's FxMicroDry of its trail and drops)
    float beads; // the trail drying thin into beads this frame (each water texel's dried share of its own trail, thin enough, not wiped)
    float merge; // the share of the texel under a fresh trail's film
    float mergeNew; // ... under a film that has just come over it (its trail rising): what takes even a runner's droplets up
    float drops; // the drops' bodies now (their most: the map's w)
    float body;  // ... their bodies' share of the texel (each water texel's FxBody): what takes the droplets up
    float covered; // the share of the texel under a body (each water texel's over a half): a runner over it all takes its droplets' mark
    float runner;  // the share of the texel a sliding drop has just left (FxRunnerLeft: a body there in the frame before, none now)
    float runnerPace; // ... the same weighted by its pace (FxTrailPace): over `runner`, the mean
    float wetAround;  // the trail's mean some 25-35 mm round (shaders/fxw_micro.hlsl: the water map's level nearest 3 cm, on every
                      // preset - one track keeps under a quarter of it): glass this wet is a film, not near-dry glass
    float trailPatch; // 0..2: the runner's droplets' patch here (the classic's factor over 4 x 4 of its cells)
    float wiped; // the blades' pass over it this frame: the share they remove where their line passed (their most; 0..1)
    float rain;  // 0..1
    float patch; // the deposit's patches (0.4..1.6: the classic's ~4 cm noise - no printed pattern)
    float dt;
};
// Glass with nothing on it and no blade: what FxMicroChild adds to.
RR_FN FxMicroHere FxMicroHereEmpty(float rain, float patch, float dt) {
    FxMicroHere h;
    h.open = 0.0f;
    h.beads = 0.0f;
    h.merge = 0.0f;
    h.mergeNew = 0.0f;
    h.drops = 0.0f;
    h.body = 0.0f;
    h.covered = 0.0f;
    h.runner = 0.0f;
    h.runnerPace = 0.0f;
    h.wetAround = 0.0f;
    h.trailPatch = 1.0f;
    h.wiped = 0.0f;
    h.rain = rain;
    h.patch = patch;
    h.dt = dt;
    return h;
}
// A drop's pace for its droplets: (speed / 0.1 m/s)^0.22 (the classic's: the film its receding edge leaves thickens as speed^(2/3), a
// droplet gathers that film's volume - its radius as speed^(2/9)); `speed` m/s.
RR_FN float FxTrailPace(float speed) { return pow(clamp(speed / 0.1f, 0.05f, 4.0f), 0.22f); }
// Whether a sliding drop has just left a water texel (0 or 1, as its speed allows): its body crossed out of the texel between the frame
// before and this one - over half there before (`dropsBefore`, the map's w), under half now -, moving at `speedBefore` (m/s: the map's
// flow over its body). A level crossed once a pass, at any frame rate (the review: a body over a half before and under a quarter now in
// ONE frame missed every slow edge at a high frame rate). A standing or crawling drop leaves none (kFxRunnerFrom); a drop that joins
// another or dries away vanishes in place - no speed.
RR_FN float FxRunnerLeft(float dropsBefore, float drops, float speedBefore, float rain) {
    return (FxBody(dropsBefore, rain) >= 0.5f && FxBody(drops, rain) < 0.5f ? 1.0f : 0.0f) * smoothstep(kFxRunnerFrom, 1.5f * kFxRunnerFrom, speedBefore);
}
// One of the water map's 2 x 2 texels under a micro texel, a quarter of it: `trail` now and `trailBefore` in the frame before, its
// drops' bodies `drops`, `wiped` what the blades' pass removes there this frame (0 where their line did not pass), `dried` what a trail
// dries by this frame (PSFxFade's patch and air). Each texel through the rules on its own, then summed: the thin-trail gate and the
// film's uptake are not linear, and the 2 x 2 mean taken first beaded a track's edge as if it were thin all over (2 to 6 times the
// beads where a track meets dry glass, whole tracks on Low and Medium) and never let the film of a lane narrower than a micro texel
// take its droplets up (the round's review, finding 1). The wipe takes the most of the four: a line that passes a texel's halves on
// two frames would keep a quarter of its droplets instead of the 3 % a pass leaves. `dropsBefore` and `speedBefore` (m/s): the bodies
// in the frame before and how fast they moved - a sliding drop that has just left the texel (FxRunnerLeft) lays its droplets there.
RR_FN void FxMicroChild(RR_INOUT(FxMicroHere) h, float trail, float trailBefore, float drops, float wiped, float dried, float dropsBefore,
                        float speedBefore) {
    const float w = saturate(wiped);
    const float body = FxBody(drops, h.rain);
    h.open += 0.25f * FxMicroDry(max(0.9f * trail, drops));
    h.beads += 0.25f * min(max(trailBefore, 0.0f), max(dried, 0.0f)) * (1.0f - w) * saturate((kFxMicroBeadFrom - trail) / kFxMicroBeadSpan);
    h.merge += 0.25f * saturate((trail - 0.5f) / 0.3f);
    // (a film that has just come: its trail risen since the frame before - a runner's own track only dries after it leaves)
    h.mergeNew += trail > trailBefore + 0.02f ? 0.25f * saturate((trail - 0.5f) / 0.3f) : 0.0f;
    h.drops = max(h.drops, drops);
    h.body += 0.25f * body;
    h.covered += body > 0.5f ? 0.25f : 0.0f;
    const float left = FxRunnerLeft(dropsBefore, drops, speedBefore, h.rain);
    h.runner += 0.25f * left;
    h.runnerPace += 0.25f * left * FxTrailPace(speedBefore);
    h.wiped = max(h.wiped, w);
}
// The radius (mm) of a droplet a runner left, from their size z and the droplet's own picks u, s (0..1) - the classic's rule (composite.hlsl
// LeftDroplet): (z - 0.12 u) (0.45 + 1.1 s^2), a few large among many small, at most 0.9 mm (a droplet keeps to its cell and the next:
// FxMicroDots). None (0 or less) where z is spent.
RR_FN float FxTrailDropletRadius(float z, float u, float s) { return min((z - 0.12f * u) * (0.45f + 1.1f * s * s), 0.9f); }

// How much of its 3 % a blade's pass leaves along the rubber (`rad` from the arm's pivot, the rubber from `inner` to `full`): over the last
// 2 cm at either end the wipe fades out, as the classic's did (shaders/fields.hlsl) - the wiped arcs' edges are no cut through the
// droplets. 1 inside, 0 at the ends.
RR_FN float FxMicroWipeEnds(float rad, float inner, float full) {
    return smoothstep(0.0f, 0.02f, rad - inner) * smoothstep(0.0f, 0.02f, full - rad);
}

// A frame of a texel (the design's rules 1-9, and 3b: the droplets a runner leaves as it runs).
RR_FN FxMicroTexel FxMicroStep(FxMicroTexel m, FxMicroHere h, FxMicroRates k) {
    FxMicroTexel o = m;
    float c = saturate(m.cover);
    float r = max(m.radius, kFxMicroRadiusLeast);
    const float c0 = c;
    const float body = saturate(h.body);
    // (a body over all of the texel takes its droplets' mark - the next runner to leave it lays its own, in its own places -, and so does a
    // blade's pass, and a film that comes over it later: its droplets are then micro droplets like the rest - the review, finding 6)
    if (h.covered >= 0.75f || h.wiped >= 0.5f || h.mergeNew >= 0.25f) o.trail = 0u;
    // (a runner's own droplets are its film broken up: its own track's film, drying, does not take them up, nor does the drying bead
    // them a second time)
    const bool runnerLaid = o.trail != 0u;
    // 1 New droplets land on dry glass only (the reference water's own "dry" threshold: none where trail or drop stands above 0.4, each
    // water texel on its own: FxMicroChild), and not where a splashing lamella's film keeps the glass wet.
    const float open = saturate(h.open) * (1.0f - saturate(k.wet));
    const float dc = max(k.deposit, 0.0f) * max(h.patch, 0.0f) * open * max(h.dt, 0.0f) * (1.0f - c);
    if (dc > 0.0f) {
        r = (c * r + dc * k.radiusIn) / (c + dc);
        c += dc;
    }
    // 2 A thin trail drying beads into droplets (the classic's trail droplets once a trail dries); a wiped one does not.
    const float db = runnerLaid ? 0.0f : max(k.beadGain, 0.0f) * max(h.beads, 0.0f) * (1.0f - body) * (1.0f - c);
    if (db > 0.0f) {
        r = (c * r + db * k.beadRadius) / (c + db);
        c += db;
    }
    // 3 A drop's body over them takes them (runners, landing drops: by the share of the texel under it), and a fresh trail's film.
    c *= exp(-max(h.dt, 0.0f) * max(k.uptake, 0.0f) * body);
    c *= exp(-max(h.dt, 0.0f) * kFxMicroFilmMerge * saturate(runnerLaid ? h.mergeNew : h.merge));
    // 3b A drop sliding on its own leaves droplets right behind it, as it runs (the classic's trail droplets; the user, 2026-11-17: "aquelas
    // gotinhas que vão deixando rastros para trás enquanto caem quando a chuva é mais leve e o veículo está com menos movimento"): where it
    // has just left the texel, on near-dry glass (not where the trails round make a film), as the pane lets it (TrailDroplets, the
    // lamellae, the air at speed); their size by its pace, as many as the classic's, in places of their own: a new generation and the mark
    // where they make the most of the texel's droplets (its body took the rest up) - droplets standing beside its path keep their places,
    // and a texel that gets none is neither marked nor dealt anew (the review, finding 5).
    const float lay = saturate(2.0f * h.runner) * saturate(k.trailGate) * (1.0f - smoothstep(0.3f, 0.6f, h.wetAround));
    if (lay > 0.0f && k.trailSize > 0.0f) {
        const float z = k.trailSize * h.runnerPace / max(h.runner, 1e-6f);
        const float target = min(kFxTrailDropletCover * max(h.trailPatch, 0.0f), max(k.cap, 0.0f));
        const float dl = max(target - c, 0.0f) * lay;
        if (dl > 0.0f) {
            if (o.trail == 0u && dl >= c) {
                o.gen = (m.gen + 1u) & 255u;
                o.trail = 1u;
            }
            r = (c * r + dl * z) / (c + dl);
            c += dl;
        }
    }
    // 4 A blade's pass leaves the classic's 3 % - once, on the frame its line passes (shaders/fxw_wipers.hlsl: the quality record's w,
    // fading out at the rubber's ends); where a worn rubber lifts off, its band keeps them. (It was every frame under the rubber: the 3 %
    // compounded by the frame rate and cut the arcs' edges sharp.)
    c *= lerp(1.0f, kFxMicroWipeLeft, saturate(h.wiped));
    // 5 The undrawn impacts' footprints and lamellae.
    c *= exp(-max(h.dt, 0.0f) * max(k.overrun, 0.0f));
    // 6 Drying: a pinned cap lives as its radius squared (Hu & Larson) - the fine ones go first.
    const float byRadius = clamp((kFxMicroRefRadius / r) * (kFxMicroRefRadius / r), 0.25f, 100.0f);
    c *= exp(-max(h.dt, 0.0f) * max(k.decay, 0.0f) * byRadius);
    // 7 Droplets this dense touch and merge into drops: never more than the cap.
    c = min(c, max(k.cap, 0.0f));
    // 8 Arrivals onto droplets merge with them: they coarsen (at the physical rate, not the drawn one).
    r += max(h.dt, 0.0f) * k.radiusIn * max(k.coarsen, 0.0f) * (1.0f - saturate(k.wet)) * (c / max(k.cap, 1e-3f));
    r = clamp(r, kFxMicroRadiusLeast, 0.9f);
    // 9 Cleared by a blade or a lane: the next droplets land in other places.
    if (c0 >= 0.05f && c < 0.02f) o.gen = (o.gen + 1u) & 255u;
    if (c < 0.01f) o.trail = 0u;
    o.cover = c;
    o.radius = r;
    return o;
}

// ---- C: drawing ------------------------------------------------------------------------------------------------------------------

// The share of the 2.6 mm cells that hold a droplet for a coverage (the classic MicroDroplets' rule the user saw: 7.2 droplets a cm2
// at 0.3, 13.3 at the cap).
RR_FN float FxMicroDensity(float cover) { return min(0.9f * saturate(cover) / kFxMicroCap, 0.9f); }
// A droplet's radius (mm) from the texel's mean and the droplet's own pick `u`: more small ones than large, their mean the texel's
// (the classic's lerp(0.25, 0.75, u^2) shape).
RR_FN float FxMicroDotRadius(float meanMm, float u) { return clamp(meanMm * lerp(0.6f, 1.8f, u * u), kFxMicroRadiusLeast, 0.9f); }
// How little of its lens the slope's reads resolve of a drop: `wideW` the water map's w two levels wider than `crispW`. A drop
// narrower than the wide read keeps a fifth of its w there (1: unresolved), a resolved one most of it (0).
RR_FN float FxUnresolved(float wideW, float crispW) { return 1.0f - saturate((wideW / max(crispW, 0.05f) - 0.2f) / 0.5f); }

RR_NAMESPACE_END

#endif
