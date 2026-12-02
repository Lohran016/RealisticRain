#ifndef RR_FILM_RELIEF_HLSLI
#define RR_FILM_RELIEF_HLSLI
// The rain's film as water (the design notes, stage A1; the design notes, lines L1 and L2 of the map).
//
// The film field (shaders/fields.hlsl) carries the continuous thin water of heavy rain - tens of micrometres that the particle
// drops do not hold - and until 2026-11-15 nothing of it was drawn: a storm at 90 km/h with the wipers off left the road readable
// through beads and speckle, and the band a blade had just wiped looked like dry glass until the next pass. Drawn as a blur and a
// veil it had read as condensation on the outside (the user, 2026-11-09), so that way stays off.
//
// Here the film is water with a surface: a relief whose slope bends the view (the composite refracts once through it), as deep
// as the film allows - nothing under a few micrometres, a strong scramble of the scene from a tenth of a millimetre. Where the
// surface curves, the view is squeezed along one axis and stretched along the other (FilmViewFootprint, from the slope's change
// over the glass): the bands and smears of a view through running water. The first build blurred evenly by a bound of the
// curvature instead, and in the bench's storm that read as frosted glass (2026-11-15). Two parts:
//  - ripples riding with the film (gravity and the air drive it): three trains about the flow's direction, their crests bent and
//    broken by a slow noise, so that no ruled lines or repeating tiles show;
//  - the rain's impacts: each site of a lattice is struck in a cycle with the chance the rain's rate gives; a strike opens a
//    crater whose rim runs out and dies within the cycle. A storm at speed strikes every site in every cycle - the surface boils;
//    parked rain leaves a ring here and there.
// No state: the film's depth and the wipe that clamps it come from the field, so the relief grows back behind a blade with the
// water itself.
// Compiled by fxc for the composite (shaders/composite.hlsl) and by the C++ compiler for tests/test_film_relief.cpp.
#include "common/compat.hlsli"
#include "common/random.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kFilmReliefFromUm = 4.0f;      // under this the film is a wetting layer: it bends nothing ...
RR_CONST float kFilmReliefFullUm = 14.0f;     // ... and from here its relief is whole
RR_CONST float kFilmRippleSlopePerMm = 0.5f;  // the ripples' slope per mm of film depth: 0.025 at 50 um, 0.05 at 100 um ...
RR_CONST float kFilmRippleSlopeCap = 0.10f;   // ... to this (a film of 0.2 mm and more)
RR_CONST float kFilmRippleLenA = 14.0f;       // mm from crest to crest: the three trains (the roll waves of a draining film stand
RR_CONST float kFilmRippleLenB = 21.0f;       // one to three centimetres apart)
RR_CONST float kFilmRippleLenC = 32.0f;
RR_CONST float kFilmRippleTurnA = -0.15f;     // rad off the flow's direction, each train: fronts across the flow, a few degrees
RR_CONST float kFilmRippleTurnB = 0.06f;      // apart
RR_CONST float kFilmRippleTurnC = 0.22f;
RR_CONST float kFilmCrestLong = 3.0f;         // the crests' bends and gaps are this much longer across the flow than along it ...
RR_CONST float kFilmGroupSpeed = 0.6f;        // ... and ride at this share of the crests' own speed
RR_CONST float kFilmImpactCellMm = 12.0f;     // one impact site a cell of this lattice
RR_CONST float kFilmImpactCycle = 0.085f;     // s: a site's cycle - a crater's life
RR_CONST float kFilmImpactJitter = 0.25f;     // a crater's centre lies within this share of a cell about the cell's centre
RR_CONST float kFilmImpactRadiusMm = 3.6f;    // where the rim stands at the cycle's end (times 0.7 .. 1.3 a strike)
RR_CONST float kFilmImpactDepthCapMm = 0.12f; // a crater is as deep as the film, to this
RR_CONST float kFilmImpactRimMm = 0.9f;       // the rim's width when it opens (2 px of a 1080p windshield) ...
RR_CONST float kFilmImpactRimGrowMm = 0.9f;   // ... and how much wider it is at the cycle's end

// How much of its relief a film of this depth shows (0..1).
RR_FN float FilmReliefGate(float filmUm) { return smoothstep(kFilmReliefFromUm, kFilmReliefFullUm, filmUm); }

// The slope its ripples reach (m per m).
RR_FN float FilmRippleSlope(float filmUm) { return min(kFilmRippleSlopePerMm * 1e-3f * max(filmUm, 0.0f), kFilmRippleSlopeCap); }

// The chance that a site is struck in a cycle, at `ratePerM2S` impacts a square metre a second.
RR_FN float FilmImpactChance(float ratePerM2S) {
    return saturate(max(ratePerM2S, 0.0f) * kFilmImpactCellMm * kFilmImpactCellMm * 1e-6f * kFilmImpactCycle);
}

// One corner of the noise's lattice: two values (0..1 each) from one hash.
RR_FN float2 FilmCorner(uint ix, uint iy, uint salt) {
    uint h = rr_hash((ix * 73856093u) ^ (iy * 19349663u) ^ salt);
    return float2((float)(h & 0xFFFFu), (float)(h >> 16u)) * (1.0f / 65536.0f);
}

// Two value noises over the unit lattice (the result's x and y, 0..1 each), smooth across the cells, with the gradient of each
// over the lattice (per unit of p). One hash a corner for both: computed apart with a three-fold hash a corner, the two noises of
// each of the three ripple trains were most of what the relief cost (bench, 2026-11-15: +0.3 ms on the windshield's pass).
RR_FN float2 FilmNoise2(float2 p, uint salt, RR_OUT(float2) gradX, RR_OUT(float2) gradY) {
    float2 i = floor(p);
    float2 t = p - i;
    float2 f = float2(t.x * t.x * (3.0f - 2.0f * t.x), t.y * t.y * (3.0f - 2.0f * t.y));
    float2 df = float2(6.0f * t.x * (1.0f - t.x), 6.0f * t.y * (1.0f - t.y));
    uint ix = (uint)(int)i.x, iy = (uint)(int)i.y;
    float2 a = FilmCorner(ix, iy, salt), b = FilmCorner(ix + 1u, iy, salt);
    float2 c = FilmCorner(ix, iy + 1u, salt), d = FilmCorner(ix + 1u, iy + 1u, salt);
    float2 lo = lerp(a, b, f.x), hi = lerp(c, d, f.x);
    float2 byX = lerp(b - a, d - c, f.y) * df.x, byY = (hi - lo) * df.y; // each noise's change along the lattice's x, and along y
    gradX = float2(byX.x, byY.x);
    gradY = float2(byX.y, byY.y);
    return lerp(lo, hi, f.y);
}

// The ripples' slope (m per m, glass frame) at glass point `mm` (millimetres), on a film `filmUm` deep that has run `travelMm`
// along the unit direction `dir`. `jac` takes how that slope changes over the glass (1/mm; x, y: the slope's x by the glass's x and
// y; z, w: its y) - what tells how the film squeezes or stretches the view at this point -, `curv` a bound of it (1/mm).
// The crests lie across the flow, long and gently bent - a film runs in fronts, not in cells: three trains a few degrees apart, each
// bent and broken by a slow noise that is kFilmCrestLong times longer across the flow than along it. The crests ride with the film;
// their bends and gaps (the wave groups) ride slower, so the pattern changes as it runs instead of sliding down as one picture.
// (The first bench pictures, 2026-11-15: trains 20 to 30 degrees apart, 5 to 13 mm long, with round bends - a view through
// hammered glass.)
// (`slopeScale`, `lenScale`, `shape`: tests only - the slope and the crests' spacing times these, and x the trains' turns, y how
// long the crests are, z the groups' speed, each times this; 1 as built)
RR_FN float2 FilmRipplesFull(float2 mm, float2 dir, float travelMm, float filmUm, float slopeScale, float lenScale, float3 shape,
                             RR_INOUT(float4) jac, RR_INOUT(float) curv) {
    float s = FilmRippleSlope(filmUm) * slopeScale;
    if (s <= 0.0f) return float2(0.0f, 0.0f);
    float2 across = float2(-dir.y, dir.x);
    float2 q = float2(dot(mm, dir) - travelMm, dot(mm, across));     // along the flow, riding with the crests, and across it (mm)
    float groupAlong = dot(mm, dir) - travelMm * kFilmGroupSpeed * shape.z; // ... riding with their bends and gaps
    float crest = max(kFilmCrestLong * shape.y, 0.2f);
    float2 slope = float2(0.0f, 0.0f);
    for (int k = 0; k < 3; ++k) {
        float len = (k == 0 ? kFilmRippleLenA : (k == 1 ? kFilmRippleLenB : kFilmRippleLenC)) * lenScale;  // mm, crest to crest
        float turn = k == 0 ? kFilmRippleTurnA : (k == 1 ? kFilmRippleTurnB : kFilmRippleTurnC);            // rad off the flow
        // (the turn's sine and cosine are constants; the test's scale of the turn stretches the sine)
        float2 kd = normalize(float2(cos(turn), sin(turn) * shape.x));
        // Crests bent by a slow noise, and standing only where another one lets them: fronts that come and go. Both noises on
        // one lattice, three crest spacings long along the flow.
        float2 bendG, envG;
        float2 both = FilmNoise2(float2(groupAlong / (3.0f * len), q.y / (3.0f * len * crest)) + 17.0f * (float)(k + 1), 0x51u + (uint)k, bendG, envG);
        float bend = both.x, envN = both.y;
        float envT = saturate((envN - 0.25f) / 0.5f);
        float env = envT * envT * (3.0f - 2.0f * envT);
        float amp = 0.62f * s * env; // three trains: about s where all stand
        float2 n = dir * kd.x + across * kd.y;
        float phase = 6.2831853f * (dot(q, kd) / len + 1.7f * bend);
        float cs = cos(phase), sn = sin(phase);
        slope += n * (amp * cs);
        // How the train's slope changes over the glass: its phase runs on (the crests' own spacing, and the bend the noise gives
        // them) and its envelope comes and goes. Along the flow and across it first, then in the glass's frame.
        float2 bendM = float2(bendG.x, bendG.y / crest) / (3.0f * len); // (the noises' gradients per mm)
        float2 envM = float2(envG.x, envG.y / crest) / (3.0f * len);
        float2 dq = (kd / len + 1.7f * bendM) * (-amp * sn * 6.2831853f) + envM * (cs * 0.62f * s * 6.0f * envT * (1.0f - envT) / 0.5f);
        float2 dg = dir * dq.x + across * dq.y;
        jac.x += n.x * dg.x;
        jac.y += n.x * dg.y;
        jac.z += n.y * dg.x;
        jac.w += n.y * dg.y;
        curv += amp * 6.2831853f / len;
    }
    return slope;
}
RR_FN float2 FilmRipplesTuned(float2 mm, float2 dir, float travelMm, float filmUm, float slopeScale, float lenScale, RR_INOUT(float) curv) {
    float4 jac = float4(0.0f, 0.0f, 0.0f, 0.0f);
    return FilmRipplesFull(mm, dir, travelMm, filmUm, slopeScale, lenScale, float3(1.0f, 1.0f, 1.0f), jac, curv);
}
RR_FN float2 FilmRipples(float2 mm, float2 dir, float travelMm, float filmUm, RR_INOUT(float) curv) {
    return FilmRipplesTuned(mm, dir, travelMm, filmUm, 1.0f, 1.0f, curv);
}

// The impacts' slope (m per m, glass frame) at glass point `mm` at `time` (s), under `ratePerM2S` impacts a square metre a second
// on a film `filmUm` deep. The 2 x 2 sites nearest the point reach it (a crater and its rim stay within 7 mm of a centre that
// lies within 3 mm of its cell's).
// `jac`: how that slope changes over the glass (as FilmRipplesFull's).
// (`depthScale`: tests only - the craters' depth times this; 1 as built)
RR_FN float2 FilmImpactsFull(float2 mm, float time, float ratePerM2S, float filmUm, float depthScale, RR_INOUT(float4) jac, RR_INOUT(float) curv) {
    float depth = min(1e-3f * max(filmUm, 0.0f), kFilmImpactDepthCapMm) * depthScale;
    float chance = FilmImpactChance(ratePerM2S);
    float2 slope = float2(0.0f, 0.0f);
    if (depth <= 0.0f || chance <= 0.0f) return slope;
    float2 c0 = floor(mm / kFilmImpactCellMm - 0.5f);
    for (int k = 0; k < 4; ++k) {
        float2 c = c0 + float2((float)(k & 1), (float)(k >> 1));
        uint site = rr_hash(((uint)(int)c.x * 73856093u) ^ ((uint)(int)c.y * 19349663u));
        float t = time / kFilmImpactCycle + rr_unorm(site); // the site's own phase
        float cycle = floor(t);
        float ph = t - cycle;
        uint shot = rr_hash(site ^ ((uint)(int)cycle * 0x9E3779B9u));
        if (rr_unorm(shot) >= chance) continue; // no drop struck this site in this cycle
        // (where it struck and how wide it opens: 12, 12 and 8 bits of one more hash)
        uint h2 = rr_hash(shot);
        float2 where = float2((float)(h2 & 0xFFFu), (float)((h2 >> 12u) & 0xFFFu)) * (1.0f / 4096.0f);
        float2 centre = (c + 0.5f + kFilmImpactJitter * (2.0f * where - 1.0f)) * kFilmImpactCellMm;
        float2 d = mm - centre;
        float r = length(d);
        float R = kFilmImpactRadiusMm * (0.7f + 0.6f * (float)(h2 >> 24u) * (1.0f / 256.0f)) * sqrt(ph); // the rim runs out, fast at first ...
        float w = kFilmImpactRimMm + kFilmImpactRimGrowMm * ph;                 // ... and widens
        // It opens within a tenth of the cycle and dies evenly toward its end.
        float life = smoothstep(0.0f, 0.1f, ph) * (1.0f - ph) * sqrt(1.0f - ph);
        // Height (mm): a rim of +depth at R and a floor of -0.6 depth inside it; its slope along r. The rim is taken with its mirror
        // image about the centre (r and -r): the surface is flat at the centre itself - a rim's flank reaching it alone left a cone's
        // tip there, the slope turning round within a point.
        float wf2 = 0.25f * R * R + 0.5f * w * w;
        float rimA = exp(-0.5f * (r - R) * (r - R) / (w * w)), rimB = exp(-0.5f * (r + R) * (r + R) / (w * w));
        float fl = exp(-0.5f * r * r / wf2);
        float w2 = w * w;
        float dH = depth * life * (-((r - R) * rimA + (r + R) * rimB) / w2 + 0.6f * r / wf2 * fl);
        // (its change along r; across r the slope turns with the direction: dH / r)
        float ddH = depth * life * (-(rimA + rimB) / w2 + ((r - R) * (r - R) * rimA + (r + R) * (r + R) * rimB) / (w2 * w2) +
                                    0.6f * fl / wf2 * (1.0f - r * r / wf2));
        if (r > 1e-4f) {
            float2 u = d / r;
            float turnR = dH / r;
            slope += u * dH;
            jac.x += ddH * u.x * u.x + turnR * u.y * u.y;
            jac.y += (ddH - turnR) * u.x * u.y;
            jac.z += (ddH - turnR) * u.x * u.y;
            jac.w += ddH * u.y * u.y + turnR * u.x * u.x;
        } else {
            jac.x += ddH; // (at the centre itself: the same every way)
            jac.w += ddH;
        }
        curv += depth * life * (rimA + rimB) / w2;
    }
    return slope;
}
RR_FN float2 FilmImpactsTuned(float2 mm, float time, float ratePerM2S, float filmUm, float depthScale, RR_INOUT(float) curv) {
    float4 jac = float4(0.0f, 0.0f, 0.0f, 0.0f);
    return FilmImpactsFull(mm, time, ratePerM2S, filmUm, depthScale, jac, curv);
}
RR_FN float2 FilmImpacts(float2 mm, float time, float ratePerM2S, float filmUm, RR_INOUT(float) curv) {
    return FilmImpactsTuned(mm, time, ratePerM2S, filmUm, 1.0f, curv);
}

// Both: the slope the film's surface adds at `mm` (m per m, glass frame), already times its gate. `strength`: the setting (1 as
// built). `jac`: how that slope changes over the glass (1/mm, as FilmRipplesFull's); `curv`: a bound of it (1/mm). Tests only, each
// 1 as built: `tune` - the ripples' slope, their crests' spacing and the craters' depth times these; `shape` - FilmRipplesFull's.
RR_FN float2 FilmReliefFull(float2 mm, float2 dir, float travelMm, float time, float ratePerM2S, float filmUm, float strength, float3 tune,
                            float3 shape, RR_OUT(float4) jac, RR_OUT(float) curv) {
    curv = 0.0f;
    jac = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float gate = FilmReliefGate(filmUm) * strength;
    if (gate <= 0.0f) return float2(0.0f, 0.0f);
    float2 slope = FilmRipplesFull(mm, dir, travelMm, filmUm, tune.x, max(tune.y, 0.05f), shape, jac, curv) +
                   FilmImpactsFull(mm, time, ratePerM2S, filmUm, tune.z, jac, curv);
    curv *= gate;
    jac = jac * gate;
    return slope * gate;
}
RR_FN float2 FilmReliefTuned(float2 mm, float2 dir, float travelMm, float time, float ratePerM2S, float filmUm, float strength, float3 tune,
                             RR_OUT(float) curv) {
    float4 jac;
    return FilmReliefFull(mm, dir, travelMm, time, ratePerM2S, filmUm, strength, tune, float3(1.0f, 1.0f, 1.0f), jac, curv);
}
RR_FN float2 FilmRelief(float2 mm, float2 dir, float travelMm, float time, float ratePerM2S, float filmUm, float strength, RR_OUT(float) curv) {
    return FilmReliefTuned(mm, dir, travelMm, time, ratePerM2S, filmUm, strength, float3(1.0f, 1.0f, 1.0f), curv);
}

// What the film's relief does to the view at a pixel. The scene direction a pixel shows is its own plus the film's bend there, so
// one pixel's step on the screen is the step M = I + J in the scene, J the bend's change across the pixel (`j`: its rows, pixels of
// scene a pixel of screen). Where the film's surface curves, M squeezes the scene along one axis (many pixels of scene in one of the
// screen: their average) and may stretch it along the other (one pixel of scene over many: smooth): the bands of a view through
// running water - not an even blur, which reads as a veil. Returns x the greater squeeze, y the lesser (pixels of scene a pixel of
// screen, both from 0), and zw the unit axis in the scene along which the greater one lies.
RR_FN float4 FilmViewFootprint(float4 j) {
    float a = 1.0f + j.x, b = j.y, c = j.z, d = 1.0f + j.w;
    // M M^T (symmetric): its eigenvalues are the two squeezes squared, the greater one's eigenvector the axis in the scene.
    float p = a * a + b * b, r = a * c + b * d, t = c * c + d * d;
    float mean = 0.5f * (p + t), diff = 0.5f * (p - t);
    float rad = sqrt(diff * diff + r * r);
    // (that eigenvector, written the way that does not cancel: (l - t, r) or (r, l - p), l = mean + rad)
    float2 e = diff >= 0.0f ? float2(diff + rad, r) : float2(r, rad - diff);
    float el = length(e);
    float2 axis = el > 1e-12f ? e / el : float2(1.0f, 0.0f);
    return float4(sqrt(mean + rad), sqrt(max(mean - rad, 0.0f)), axis.x, axis.y);
}

RR_NAMESPACE_END

#endif
