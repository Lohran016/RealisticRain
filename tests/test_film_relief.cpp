#include "test_framework.h"

// The rain's film drawn as water (shaders/common/film_relief.hlsli; the design notes stage A1): the relief's slope by
// the film's depth and the rain's rate - nothing under a wetting layer, ripples that grow with the depth to their cap and ride with
// the film, craters as many as the rain strikes and gone within a cycle, no jump across the lattices.

#include "common/film_relief.hlsli"

#include <cmath>
#include <random>

using namespace rr;
using namespace rr::hlsl;

namespace {

// Root mean square of the ripples' slope over a patch of glass 1.3 x 1.3 m (many of the crests' bends and gaps).
float RippleRms(float filmUm, float travelMm = 0.0f) {
    double sum = 0.0;
    int n = 0;
    for (int y = 0; y < 120; ++y)
        for (int x = 0; x < 120; ++x) {
            float curv = 0.0f;
            const float2 s = FilmRipples(float2(11.0f * x + 0.3f, 11.0f * y + 0.7f), float2(0.0f, -1.0f), travelMm, filmUm, curv);
            sum += dot(s, s);
            ++n;
        }
    return static_cast<float>(std::sqrt(sum / n));
}

} // namespace

RR_TEST(FilmRelief_AWettingLayerBendsNothing) {
    float curv = 1.0f;
    for (float um : {0.0f, 1.0f, 3.9f}) {
        const float2 s = FilmRelief(float2(123.0f, 456.0f), float2(0.0f, -1.0f), 10.0f, 5.0f, 100000.0f, um, 1.0f, curv);
        RR_CHECK_NEAR(length(s), 0.0f, 1e-9f);
        RR_CHECK_NEAR(curv, 0.0f, 1e-9f);
    }
    RR_CHECK_NEAR(FilmReliefGate(kFilmReliefFullUm), 1.0f, 1e-6f);
    // Switched off (strength 0): nothing at any depth.
    RR_CHECK_NEAR(length(FilmRelief(float2(123.0f, 456.0f), float2(0.0f, -1.0f), 10.0f, 5.0f, 100000.0f, 120.0f, 0.0f, curv)), 0.0f, 1e-9f);
}

RR_TEST(FilmRelief_RipplesGrowWithTheDepthToTheirCap) {
    // The slope they reach: 0.025 at 50 um, 0.05 at 100 um, 0.10 from 200 um on (WATER_PHASE A1's targets).
    RR_CHECK_NEAR(FilmRippleSlope(50.0f), 0.025f, 1e-6f);
    RR_CHECK_NEAR(FilmRippleSlope(100.0f), 0.05f, 1e-6f);
    RR_CHECK_NEAR(FilmRippleSlope(200.0f), 0.10f, 1e-6f);
    RR_CHECK_NEAR(FilmRippleSlope(400.0f), 0.10f, 1e-6f);
    const float r25 = RippleRms(25.0f), r50 = RippleRms(50.0f), r100 = RippleRms(100.0f), r300 = RippleRms(300.0f), r400 = RippleRms(400.0f);
    RR_CHECK_NEAR(r50 / r25, 2.0f, 0.02f);
    RR_CHECK_NEAR(r100 / r50, 2.0f, 0.02f);
    RR_CHECK_NEAR(r400 / r300, 1.0f, 0.02f);
    // Over a patch the trains' sum stays between a third and the whole of that slope, and no point passes twice it.
    RR_CHECK(r100 > 0.33f * FilmRippleSlope(100.0f) && r100 < FilmRippleSlope(100.0f));
    float worst = 0.0f, curvWorst = 0.0f;
    for (int i = 0; i < 20000; ++i) {
        float curv = 0.0f;
        const float2 s = FilmRipples(float2(0.37f * i, 0.11f * i), float2(0.6f, -0.8f), 3.0f, 100.0f, curv);
        worst = std::max(worst, length(s));
        curvWorst = std::max(curvWorst, curv);
    }
    RR_CHECK(worst <= 1.9f * FilmRippleSlope(100.0f));
    // The curvature that goes with it: at most the three trains' own (slope x 2 pi / length each).
    RR_CHECK(curvWorst <= 0.62f * 0.05f * 6.2831853f * (1.0f / kFilmRippleLenA + 1.0f / kFilmRippleLenB + 1.0f / kFilmRippleLenC) + 1e-6f);
}

RR_TEST(FilmRelief_RipplesRunWithTheFilmAndChangeAsTheyGo) {
    // What stands at a point is found again downstream once the film has run on - best about as far as it ran, not where it was
    // and not across the flow: the crests ride with the film.
    const float2 dir = normalize(float2(0.3f, -1.0f)), across(-dir.y, dir.x);
    auto alike = [&](float2 shift, float run) {
        std::mt19937 rng(7u);
        std::uniform_real_distribution<float> u(-400.0f, 400.0f);
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (int i = 0; i < 6000; ++i) {
            const float2 p(u(rng), u(rng));
            float c0 = 0.0f, c1 = 0.0f;
            const float2 a = FilmRipples(p, dir, 100.0f, 80.0f, c0);
            const float2 b = FilmRipples(p + shift, dir, 100.0f + run, 80.0f, c1);
            ab += dot(a, b);
            aa += dot(a, a);
            bb += dot(b, b);
        }
        return ab / std::sqrt(aa * bb);
    };
    const float run = 6.0f; // mm: less than half the shortest crest spacing
    const double carried = alike(dir * run, run), stood = alike(float2(0.0f, 0.0f), run), halfway = alike(dir * (0.5f * run), run);
    const double beyond = alike(dir * (2.0f * run), run), sideways = alike(across * run, run);
    RR_CHECK(carried > 0.9);
    RR_CHECK(carried > stood + 0.3);
    RR_CHECK(carried > halfway + 0.05);
    RR_CHECK(carried > beyond + 0.2);
    RR_CHECK(carried > sideways + 0.3);
    // ... and the pattern changes as it goes: the crests' bends and gaps ride slower than the crests (kFilmGroupSpeed), so after
    // 40 cm of travel what is carried there is no longer the picture that started.
    RR_CHECK(alike(dir * 400.0f, 400.0f) < 0.6);
    RR_CHECK(alike(dir * 400.0f, 400.0f) > -0.6);
}

RR_TEST(FilmRelief_ImpactsAsManyAsTheRainStrikes) {
    // The chance a site is struck in a cycle: every site in a storm at speed (100 thousand impacts a square metre a second), two
    // in a hundred parked in the same storm (1.5 thousand), none without rain.
    RR_CHECK_NEAR(FilmImpactChance(100000.0f), 1.0f, 1e-6f);
    RR_CHECK_NEAR(FilmImpactChance(1500.0f), 1500.0f * 144.0e-6f * kFilmImpactCycle, 1e-6f);
    RR_CHECK_NEAR(FilmImpactChance(0.0f), 0.0f, 1e-9f);
    // Counted on the glass: the share of points with a crater's slope on them follows the chance.
    auto share = [](float rate) {
        int hit = 0, n = 0;
        for (int t = 0; t < 40; ++t)
            for (int y = 0; y < 60; ++y)
                for (int x = 0; x < 60; ++x) {
                    float curv = 0.0f;
                    const float2 s = FilmImpacts(float2(4.0f * x + 1.0f, 4.0f * y + 1.0f), 0.031f * t, rate, 80.0f, curv);
                    hit += length(s) > 1e-4f ? 1 : 0;
                    ++n;
                }
        return static_cast<float>(hit) / n;
    };
    const float storm = share(100000.0f), light = share(10000.0f), parked = share(1500.0f);
    RR_CHECK(storm > 0.5f);                       // the surface boils
    RR_CHECK(light < 0.75f * storm);
    RR_CHECK(parked < 0.06f && parked > 0.002f);  // a ring here and there
    RR_CHECK_NEAR(share(0.0f), 0.0f, 1e-9f);
}

RR_TEST(FilmRelief_ACraterIsAsDeepAsTheFilmAndGoneWithinACycle) {
    // The steepest slope over the glass and a cycle: grows with the film's depth to its cap, stays under what a 1080p pixel can
    // show without sparkling (0.2: a rim 0.9 mm wide and 0.12 mm high).
    auto steepest = [](float um) {
        float worst = 0.0f;
        for (int t = 0; t < 60; ++t)
            for (int i = 0; i < 4000; ++i) {
                float curv = 0.0f;
                worst = std::max(worst, length(FilmImpacts(float2(0.613f * i, 0.377f * i), 0.0031f * t, 100000.0f, um, curv)));
            }
        return worst;
    };
    const float s40 = steepest(40.0f), s80 = steepest(80.0f), s120 = steepest(120.0f), s300 = steepest(300.0f);
    RR_CHECK_NEAR(s80 / s40, 2.0f, 0.05f);
    RR_CHECK_NEAR(s300 / s120, 1.0f, 0.02f);
    RR_CHECK(s120 < 0.2f && s120 > 0.03f);
    // At the turn of a site's cycle its crater is gone: no slope left at the site's own boundary of time (the next strike opens
    // from nothing).
    float atTurn = 0.0f;
    for (int i = 0; i < 4000; ++i) {
        const float2 p(0.613f * i, 0.377f * i);
        // (each site has its own phase: sample finely and take the smallest slope seen near the point over a cycle)
        float least = 1.0f;
        for (int t = 0; t < 200; ++t) {
            float curv = 0.0f;
            least = std::min(least, length(FilmImpacts(p, 3.0f + kFilmImpactCycle * t / 200.0f, 100000.0f, 80.0f, curv)));
        }
        atTurn = std::max(atTurn, least);
    }
    RR_CHECK(atTurn < 0.25f * s80);
}

RR_TEST(FilmRelief_NoJumpAcrossTheLattices) {
    // Two points a hundredth of a millimetre apart never differ by more than the relief's own curvature allows - across the
    // impact lattice's cells and the ripples' noise cells alike.
    std::mt19937 rng(11u);
    std::uniform_real_distribution<float> u(-600.0f, 600.0f), ang(0.0f, 6.2831853f);
    const float2 dir(0.0f, -1.0f);
    float worst = 0.0f;
    for (int i = 0; i < 40000; ++i) {
        // (half of the points right at a cell border of the impact lattice)
        float2 p(u(rng), u(rng));
        if (i & 1) p.x = std::floor(p.x / kFilmImpactCellMm) * kFilmImpactCellMm + (i & 2 ? 0.5f * kFilmImpactCellMm : 0.0f);
        const float a = ang(rng);
        const float2 q = p + float2(std::cos(a), std::sin(a)) * 0.01f;
        float c0 = 0.0f, c1 = 0.0f;
        const float2 s0 = FilmRelief(p, dir, 55.0f, 2.37f, 60000.0f, 90.0f, 1.0f, c0);
        const float2 s1 = FilmRelief(q, dir, 55.0f, 2.37f, 60000.0f, 90.0f, 1.0f, c1);
        worst = std::max(worst, length(s1 - s0));
    }
    // (curvature under 0.25 per mm: 0.0025 over 0.01 mm; a jump at a cell border would be a slope of hundredths)
    RR_CHECK(worst < 0.004f);
}

RR_TEST(FilmRelief_TheSlopesChangeIsToldExactly) {
    // `jac` is the slope's change over the glass: against the slope two thousandths of a millimetre either side, for the ripples
    // and the craters together, with the gate.
    // (within 60 mm of the origin: a float's own step there is a thousandth of the 2 um taken)
    std::mt19937 rng(31u);
    std::uniform_real_distribution<float> u(-60.0f, 60.0f);
    const float2 dir = normalize(float2(0.25f, -1.0f));
    const float3 tune(1.0f, 1.0f, 1.0f);
    const float e = 2e-3f;
    double worst = 0.0, largest = 0.0;
    for (int i = 0; i < 4000; ++i) {
        const float2 p(u(rng), u(rng));
        float4 jac;
        float curv = 0.0f, c = 0.0f;
        (void)FilmReliefFull(p, dir, 41.0f, 1.91f, 70000.0f, 85.0f, 1.0f, tune, float3(1.0f, 1.0f, 1.0f), jac, curv);
        const float2 x1 = FilmReliefTuned(p + float2(e, 0.0f), dir, 41.0f, 1.91f, 70000.0f, 85.0f, 1.0f, tune, c);
        const float2 x0 = FilmReliefTuned(p - float2(e, 0.0f), dir, 41.0f, 1.91f, 70000.0f, 85.0f, 1.0f, tune, c);
        const float2 y1 = FilmReliefTuned(p + float2(0.0f, e), dir, 41.0f, 1.91f, 70000.0f, 85.0f, 1.0f, tune, c);
        const float2 y0 = FilmReliefTuned(p - float2(0.0f, e), dir, 41.0f, 1.91f, 70000.0f, 85.0f, 1.0f, tune, c);
        const double fd[4] = {(x1.x - x0.x) / (2.0 * e), (y1.x - y0.x) / (2.0 * e), (x1.y - x0.y) / (2.0 * e), (y1.y - y0.y) / (2.0 * e)};
        const double an[4] = {jac.x, jac.y, jac.z, jac.w};
        for (int k = 0; k < 4; ++k) {
            worst = std::max(worst, std::fabs(fd[k] - an[k]));
            largest = std::max(largest, std::fabs(an[k]));
        }
    }
    RR_CHECK(largest > 0.01);          // (the storm's relief does curve: hundredths per millimetre)
    RR_CHECK(worst < 0.03 * largest);  // (single precision over a 4 um step)
}

RR_TEST(FilmRelief_TheViewsFootprintIsTheMappingsStretch) {
    // No relief: a pixel of screen is a pixel of scene, every way.
    float4 v = FilmViewFootprint(float4(0.0f, 0.0f, 0.0f, 0.0f));
    RR_CHECK_NEAR(v.x, 1.0f, 1e-6f);
    RR_CHECK_NEAR(v.y, 1.0f, 1e-6f);
    // The bend growing along x by two pixels a pixel: three pixels of scene in one, along x; across, as it is.
    v = FilmViewFootprint(float4(2.0f, 0.0f, 0.0f, 0.0f));
    RR_CHECK_NEAR(v.x, 3.0f, 1e-5f);
    RR_CHECK_NEAR(v.y, 1.0f, 1e-5f);
    RR_CHECK_NEAR(std::fabs(v.z), 1.0f, 1e-5f);
    RR_CHECK_NEAR(v.w, 0.0f, 1e-5f);
    // Shrinking along y by as much as it runs: the scene stands still there (stretched without end), x as it is.
    v = FilmViewFootprint(float4(0.0f, 0.0f, 0.0f, -1.0f));
    RR_CHECK_NEAR(v.x, 1.0f, 1e-5f);
    RR_CHECK_NEAR(v.y, 0.0f, 1e-5f);
    RR_CHECK_NEAR(std::fabs(v.z), 1.0f, 1e-4f);
    // Turned over along y (the view through a crest flips): two pixels of scene, backwards, along y.
    v = FilmViewFootprint(float4(0.0f, 0.0f, 0.0f, -3.0f));
    RR_CHECK_NEAR(v.x, 2.0f, 1e-5f);
    RR_CHECK_NEAR(v.y, 1.0f, 1e-5f);
    RR_CHECK_NEAR(std::fabs(v.w), 1.0f, 1e-4f);
    // Any mapping: the two numbers are its singular values (their product the determinant's size, their squares' sum the sum of
    // its entries' squares), and the axis is where a unit step of screen lands longest.
    std::mt19937 rng(5u);
    std::uniform_real_distribution<float> u(-6.0f, 6.0f);
    for (int i = 0; i < 2000; ++i) {
        const float4 j(u(rng), u(rng), u(rng), u(rng));
        const float a = 1.0f + j.x, b = j.y, c = j.z, d = 1.0f + j.w;
        v = FilmViewFootprint(j);
        RR_CHECK(v.x >= v.y && v.y >= 0.0f);
        RR_CHECK_NEAR(v.x * v.y, std::fabs(a * d - b * c), 2e-3f * (1.0f + v.x * v.x));
        RR_CHECK_NEAR(v.x * v.x + v.y * v.y, a * a + b * b + c * c + d * d, 2e-3f * (1.0f + v.x * v.x));
        RR_CHECK_NEAR(v.z * v.z + v.w * v.w, 1.0f, 1e-4f);
        // (the longest image of a unit step: tried round the circle)
        float longest = 0.0f, alongAxis = 0.0f;
        for (int k = 0; k < 360; ++k) {
            const float t = 0.017453293f * k, cx = std::cos(t), sy = std::sin(t);
            const float2 image(a * cx + b * sy, c * cx + d * sy);
            if (length(image) > longest) {
                longest = length(image);
                alongAxis = std::fabs(dot(image, float2(v.z, v.w))) / std::max(length(image), 1e-6f);
            }
        }
        RR_CHECK_NEAR(longest, v.x, 0.01f * (1.0f + v.x));
        if (v.x > 1.3f * v.y + 0.1f) RR_CHECK(alongAxis > 0.97f);
    }
}

RR_TEST(FilmRelief_TheTestTuningIsNeutralAtOne) {
    // The bench's tuning (SimOverrides::filmTune) at 1, 1, 1 is the relief as built; the ripples' slope and the craters' depth
    // scale with their own factors, and a longer spacing lowers the curvature by as much.
    std::mt19937 rng(23u);
    std::uniform_real_distribution<float> u(-300.0f, 300.0f);
    const float2 dir = normalize(float2(-0.2f, -1.0f));
    for (int i = 0; i < 500; ++i) {
        const float2 p(u(rng), u(rng));
        float c0 = 0.0f, c1 = 0.0f;
        const float2 a = FilmRelief(p, dir, 12.0f, 1.3f, 40000.0f, 70.0f, 1.0f, c0);
        const float2 b = FilmReliefTuned(p, dir, 12.0f, 1.3f, 40000.0f, 70.0f, 1.0f, float3(1.0f, 1.0f, 1.0f), c1);
        RR_CHECK_NEAR(a.x, b.x, 1e-7f);
        RR_CHECK_NEAR(a.y, b.y, 1e-7f);
        RR_CHECK_NEAR(c0, c1, 1e-7f);
        float r1 = 0.0f, r2 = 0.0f, i1 = 0.0f, i3 = 0.0f;
        const float2 ripples = FilmRipplesTuned(p, dir, 12.0f, 70.0f, 1.0f, 1.0f, r1), doubled = FilmRipplesTuned(p, dir, 12.0f, 70.0f, 2.0f, 1.0f, r2);
        RR_CHECK_NEAR(doubled.x, 2.0f * ripples.x, 1e-6f);
        RR_CHECK_NEAR(r2, 2.0f * r1, 1e-6f);
        const float2 craters = FilmImpactsTuned(p, 1.3f, 40000.0f, 70.0f, 1.0f, i1), deeper = FilmImpactsTuned(p, 1.3f, 40000.0f, 70.0f, 3.0f, i3);
        RR_CHECK_NEAR(deeper.y, 3.0f * craters.y, 1e-6f);
        RR_CHECK_NEAR(i3, 3.0f * i1, 1e-6f);
    }
    // (summed over 12 m of glass, many of the crests' bends and gaps: at one point the crests that stand differ with the spacing)
    std::uniform_real_distribution<float> far(-6000.0f, 6000.0f);
    float narrow = 0.0f, wide = 0.0f;
    for (int i = 0; i < 20000; ++i) {
        const float2 p(far(rng), far(rng));
        (void)FilmRipplesTuned(p, dir, 0.0f, 70.0f, 1.0f, 1.0f, narrow);
        (void)FilmRipplesTuned(p, dir, 0.0f, 70.0f, 1.0f, 2.0f, wide);
    }
    RR_CHECK_NEAR(wide / narrow, 0.5f, 0.05f);
}
