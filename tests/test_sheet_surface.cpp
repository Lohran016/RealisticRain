// The water sheet's surface as the resolve draws it (plan sections 5.2-5.3): the B-spline sampling (common/bspline.hlsli), the contact
// line, the rim, the waves and the craters of common/sheet_surface.hlsli - the same code shaders/splat.hlsl PSResolveHeight, shaders/
// sheet.hlsl CSSheetWaves and shaders/composite.hlsl (the contact line's screen-space bands) run.
#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "common/bspline.hlsli"
#include "common/sheet_deposit.hlsli"
#include "common/sheet_flux.hlsli"
#include "common/sheet_surface.hlsli"

namespace H = rr::hlsl;

// A frame whose sheet holds film-level water only (under the wet depth) skips the resolve's sheet path (src/graphics/rain_system.cpp,
// sheetShown), while the composite still reads the raw sheet, gated by the contact line's cover from kSheetEdgeMm on (shaders/
// composite.hlsl, sheetCover): the two agree only while the wet depth lies under that edge (the review's H-4).
static_assert(H::kSheetWetDepth < H::kSheetEdgeMm * 1e-3f, "film-level water must stay under the contact line's depth");
// A drop joins the sheet where the sheet is drawn (shaders/sheet.hlsl CSSheetAbsorb): the join depth is the drawn contact line's.
static_assert(H::kSheetJoinDepth * 1e3f - H::kSheetEdgeMm < 1e-9f && H::kSheetEdgeMm - H::kSheetJoinDepth * 1e3f < 1e-9f,
              "drops join the sheet at the depth its contact line is drawn at");

namespace {

constexpr unsigned kSalt = 0x2C1B3C6Du; // shaders/splat.hlsl kSheetWaveSalt

// A texture of w x h texels and the hardware's bilinear read of it at uv, clamped at the edges (exact weights; the GPU rounds them to
// 1/256).
struct Grid {
    int w = 0, h = 0;
    std::vector<float> v;
    float At(int x, int y) const { return v[static_cast<size_t>(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]; }
    float Bilinear(H::float2 uv) const {
        const float sx = uv.x * w - 0.5f, sy = uv.y * h - 0.5f;
        const float ix = std::floor(sx), iy = std::floor(sy), fx = sx - ix, fy = sy - iy;
        const int x = static_cast<int>(ix), y = static_cast<int>(iy);
        return H::lerp(H::lerp(At(x, y), At(x + 1, y), fx), H::lerp(At(x, y + 1), At(x + 1, y + 1), fx), fy);
    }
    // The same in double, along a row (y fixed), for derivatives.
    double BilinearRow(double u, double y) const {
        const double sx = u * w - 0.5, sy = y - 0.5;
        const double ix = std::floor(sx), iy = std::floor(sy), fx = sx - ix, fy = sy - iy;
        const int x = static_cast<int>(ix), r = static_cast<int>(iy);
        const double a = At(x, r) + (At(x + 1, r) - At(x, r)) * fx, b = At(x, r + 1) + (At(x + 1, r + 1) - At(x, r + 1)) * fx;
        return a + (b - a) * fy;
    }
    // What the resolve reads: CubicTaps' four bilinear taps.
    float Cubic(H::float2 uv) const {
        const H::Cubic q = H::CubicTaps(uv, H::float2(static_cast<float>(w), static_cast<float>(h)));
        return q.g0.y * (q.g0.x * Bilinear(H::float2(q.p0.x, q.p0.y)) + q.g1.x * Bilinear(H::float2(q.p1.x, q.p0.y))) +
               q.g1.y * (q.g0.x * Bilinear(H::float2(q.p0.x, q.p1.y)) + q.g1.x * Bilinear(H::float2(q.p1.x, q.p1.y)));
    }
    // The uniform cubic B-spline itself over the 4 x 4 texels around uv (in double).
    double Spline(double u, double vv) const {
        const double sx = u * w - 0.5, sy = vv * h - 0.5;
        const double ix = std::floor(sx), iy = std::floor(sy), fx = sx - ix, fy = sy - iy;
        auto basis = [](double t, double* b) {
            b[0] = (1 - t) * (1 - t) * (1 - t) / 6.0;
            b[1] = (3 * t * t * t - 6 * t * t + 4) / 6.0;
            b[2] = (-3 * t * t * t + 3 * t * t + 3 * t + 1) / 6.0;
            b[3] = t * t * t / 6.0;
        };
        double bx[4], by[4];
        basis(fx, bx);
        basis(fy, by);
        double s = 0.0;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) s += bx[i] * by[j] * At(static_cast<int>(ix) - 1 + i, static_cast<int>(iy) - 1 + j);
        return s;
    }
};

Grid RandomGrid(int w, int h, unsigned seed) {
    Grid g;
    g.w = w;
    g.h = h;
    g.v.resize(static_cast<size_t>(w) * h);
    for (size_t k = 0; k < g.v.size(); ++k) g.v[k] = 0.3f * H::rr_unorm(H::rr_hash(static_cast<unsigned>(k) * 2654435761u + seed));
    return g;
}

// The waves at glass point g (mm) for a uniform sheet: amplitudes and the roll waves' take as given, no change along the glass.
H::SheetWaveInput Uniform(H::float2 g, H::float2 u, float ampRoll, float ampRipple, float travelRoll, float travelRipple, float take = 1.0f) {
    H::SheetWaveInput w{};
    w.g = g;
    w.u = u;
    w.ampRoll = ampRoll;
    w.ampRipple = ampRipple;
    w.take = take;
    w.travelRoll = travelRoll;
    w.travelRipple = travelRipple;
    w.salt = kSalt;
    return w;
}

// The roll waves alone on a uniform sheet whose crests run straight up the glass (class 6: one class, crests across y).
float RollUp(H::float2 g, float amp, float take, float travel) {
    return H::SheetWaves(Uniform(g, H::float2(0.0f, 0.1f), amp, 0.0f, travel, 0.0f, take)).height;
}

// A field of the roll waves above over x in [x0, x0 + w), y in [y0, y0 + h) every `step` mm (rows down y), and its statistics.
struct Field {
    int w = 0, h = 0;
    float step = 0.5f;
    std::vector<double> v;
    double At(int x, int y) const { return v[static_cast<size_t>(y) * w + x]; }
};

Field RollField(float x0, float y0, int w, int h, float step, float amp, float take, float travel) {
    Field f;
    f.w = w;
    f.h = h;
    f.step = step;
    f.v.resize(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) f.v[static_cast<size_t>(y) * w + x] = RollUp(H::float2(x0 + step * x, y0 - step * y), amp, take, travel);
    return f;
}

double Percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double k = q * (v.size() - 1);
    const size_t i = static_cast<size_t>(k);
    return i + 1 < v.size() ? v[i] + (v[i + 1] - v[i]) * (k - i) : v.back();
}

// The share of 18 mm boxes whose peak-to-peak is under a quarter of the boxes' 90th percentile: flat film between the humps.
double FlatShare(const Field& f) {
    const int box = static_cast<int>(std::lround(18.0 / f.step));
    std::vector<double> pp;
    for (int by = 0; by + box <= f.h; by += box)
        for (int bx = 0; bx + box <= f.w; bx += box) {
            double lo = 1e9, hi = -1e9;
            for (int y = by; y < by + box; ++y)
                for (int x = bx; x < bx + box; ++x) {
                    lo = std::min(lo, f.At(x, y));
                    hi = std::max(hi, f.At(x, y));
                }
            pp.push_back(hi - lo);
        }
    const double p90 = Percentile(pp, 0.9);
    int flat = 0;
    for (double v : pp) flat += v < 0.25 * p90 ? 1 : 0;
    return static_cast<double>(flat) / std::max<size_t>(pp.size(), 1);
}

// The mean autocorrelation of the field's columns (along the flow) at `lag` mm, the best within +-20 % of it.
double ColumnCorrelation(const Field& f, double lag) {
    double sum = 0.0;
    int n = 0;
    for (int x = 0; x < f.w; x += 4) {
        std::vector<double> c(f.h);
        double mean = 0.0;
        for (int y = 0; y < f.h; ++y) mean += (c[y] = f.At(x, y));
        mean /= f.h;
        double var = 0.0;
        for (double& v : c) var += (v -= mean) * v;
        if (var < 1e-12) continue;
        double best = -1.0;
        for (int l = static_cast<int>(0.8 * lag / f.step); l <= static_cast<int>(1.2 * lag / f.step) + 1; ++l) {
            double r = 0.0;
            for (int y = 0; y + l < f.h; ++y) r += c[y] * c[y + l];
            best = std::max(best, r / var);
        }
        sum += best;
        ++n;
    }
    return n ? sum / n : 0.0;
}

} // namespace

RR_TEST(SheetSurface_CubicTapsAreTheSpline) {
    // The four bilinear taps give the cubic B-spline of the texels exactly (up to float rounding), at the edges too (clamped), and it
    // is smooth across the texels: bilinear reads have a kink at every texel centre, the facets the refracted scene showed (M6).
    const Grid g = RandomGrid(13, 9, 7u);
    double worst = 0.0;
    for (int k = 0; k < 4000; ++k) {
        const H::float2 uv(H::rr_unorm(H::rr_hash(2u * k + 11u)), H::rr_unorm(H::rr_hash(2u * k + 12u)));
        worst = std::max(worst, std::fabs(g.Cubic(uv) - g.Spline(uv.x, uv.y)));
    }
    std::printf("    cubic taps against the spline: worst |difference| %.2e (values 0..0.3)\n", worst);
    RR_CHECK(worst < 2e-6);
    // Kinks: the change of slope across each texel centre along a row (one-sided slopes 1e-4 texel apart, in double).
    const double hstep = 1e-4 / g.w, row = 4.37;
    double kinkBilinear = 0.0, kinkCubic = 0.0;
    for (int x = 2; x < g.w - 2; ++x) {
        const double c = (x + 0.5) / g.w;
        auto kink = [&](auto f) {
            const double left = (f(c) - f(c - hstep)) / hstep, right = (f(c + hstep) - f(c)) / hstep;
            return std::fabs(right - left) / g.w; // per texel
        };
        kinkBilinear = std::max(kinkBilinear, kink([&](double u) { return g.BilinearRow(u, row); }));
        kinkCubic = std::max(kinkCubic, kink([&](double u) { return g.Spline(u, row / g.h); }));
    }
    std::printf("    largest change of slope across a texel centre: bilinear %.4f, cubic %.6f (per texel)\n", kinkBilinear, kinkCubic);
    RR_CHECK(kinkBilinear > 0.05);
    RR_CHECK(kinkCubic < 0.01 * kinkBilinear);
}

RR_TEST(SheetSurface_ContactLineIsMonotoneAndHalfAtTheEdgeDepth) {
    for (float width : {0.0f, 0.001f, 0.004f, 0.02f}) {
        float prev = -1.0f;
        bool monotone = true;
        for (int k = 0; k <= 2000; ++k) {
            const float c = H::SheetContactCover(0.1f * k / 2000.0f, width);
            if (c < prev) monotone = false;
            prev = c;
        }
        RR_CHECK(monotone);
        RR_CHECK_NEAR(H::SheetContactCover(H::kSheetEdgeMm, width), 0.5, 1e-6);
        RR_CHECK_NEAR(H::SheetContactCover(0.0f, width), 0.0, 1e-6);
        RR_CHECK_NEAR(H::SheetContactCover(H::kSheetEdgeMm + std::max(width, H::kSheetEdgeAaMm), width), 1.0, 1e-6);
    }
    // The ramp is as wide as the depth's change across a texel, at least 2 um of depth.
    RR_CHECK(H::SheetContactCover(H::kSheetEdgeMm - 0.0015f, 0.0f) > 0.0f);
    RR_CHECK_NEAR(H::SheetContactCover(H::kSheetEdgeMm - 0.0021f, 0.0f), 0.0, 1e-6);
    RR_CHECK(H::SheetContactCover(H::kSheetEdgeMm - 0.009f, 0.01f) > 0.0f);
}

RR_TEST(SheetSurface_RimDecaysAsStated) {
    const float hb = 0.12f;
    for (float d : {0.0f, 0.75f, 1.5f, 3.0f, 6.0f}) {
        const double advancing = H::kSheetRimShare * hb * std::exp(-d / 1.5);
        RR_CHECK_NEAR(H::SheetRim(hb, d, 1.0f), advancing, 1e-7);
        RR_CHECK_NEAR(H::SheetRim(hb, d, 0.0f), 0.25 * advancing, 1e-7);
    }
    // Off the line (d < 0) no more than at it.
    RR_CHECK_NEAR(H::SheetRim(0.02f, -2.0f, 1.0f), H::kSheetRimShare * 0.02, 1e-7);
    // A rim grows from a film: the depth behind the line counts up to the mobility cap, deeper water is a head drawn by itself.
    RR_CHECK_NEAR(H::SheetDepthBehind(0.25f, 0.2f), H::kSheetRimFromMaxMm, 1e-7);
    RR_CHECK(H::SheetRim(H::SheetDepthBehind(1.0f, 0.5f), 0.0f, 1.0f) <= H::kSheetRimShare * H::kSheetRimFromMaxMm + 1e-7f);
    // Advancing: water moving toward thinner water (down the depth's gradient); a still edge and one moving the other way recede.
    const H::float2 grad(0.0f, 0.02f); // deeper upward
    RR_CHECK_NEAR(H::SheetAdvancing(H::float2(0.0f, -0.01f), grad), 1.0, 1e-6);
    RR_CHECK_NEAR(H::SheetAdvancing(H::float2(0.0f, 0.01f), grad), 0.0, 1e-6);
    RR_CHECK_NEAR(H::SheetAdvancing(H::float2(0.0f, 0.0f), grad), 0.0, 1e-6);
    RR_CHECK_NEAR(H::SheetAdvancing(H::float2(0.01f, 0.0f), grad), 0.0, 1e-6); // along the edge
    const float half = H::SheetAdvancing(H::float2(0.0f, -0.0025f), grad);
    RR_CHECK(half > 0.0f && half < 1.0f);
    // Distance to the line: the depth over h_e over the slope.
    RR_CHECK_NEAR(H::SheetEdgeDistance(0.07f, 0.02f), 2.0, 1e-5);
    RR_CHECK(H::SheetEdgeDistance(0.01f, 0.02f) < 0.0f);
}

RR_TEST(SheetSurface_ShapeConstants) {
    // The roll shape (the review's R3S-4): its mean and crest at the steepest warp, the slope bound against the shape itself for every
    // warp in use, and the troughs: slope 0 at both with a finite curvature (the old warp s^0.6 had a corner there, its slope 35 % of its
    // peak 1.8 um past the trough). In double where the shape's own numbers are taken; the shader's float shape agrees with it.
    auto shape = [](double s, double p) { return 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * (1.0 - std::pow(1.0 - s, p))); };
    const int n = 2000000;
    double sum = 0.0, crestAt = 0.0, crest = 0.0, worstFloat = 0.0;
    for (int k = 0; k <= n; ++k) {
        const double s = static_cast<double>(k) / n, w = shape(s, H::kSheetRollSteepHigh);
        if (k < n) sum += w;
        if (w > crest) {
            crest = w;
            crestAt = s;
        }
        if (k % 1000 == 0 && k < n) worstFloat = std::max(worstFloat, std::fabs(H::SheetRollShape(static_cast<float>(s), H::kSheetRollSteepHigh) - w));
    }
    std::printf("    roll shape at p %.2f: mean %.5f, crest %.6f at s %.4f\n", H::kSheetRollSteepHigh, sum / n, crest, crestAt);
    RR_CHECK(worstFloat < 2e-6);
    RR_CHECK_NEAR(sum / n, H::kSheetRollMean, 2e-4);
    RR_CHECK_NEAR(crestAt, 1.0 - std::pow(0.5, 1.0 / H::kSheetRollSteepHigh), 1e-5);
    // The bound pi p 0.8^(1 - 1/p) holds the steepest slope for p in [1, 2], within 3 %.
    for (double p = 1.0; p <= 2.0 + 1e-9; p += 0.05) {
        double steepest = 0.0, prev = shape(0.0, p);
        for (int k = 1; k <= 200000; ++k) {
            const double s = k / 200000.0, w = shape(s, p);
            steepest = std::max(steepest, std::fabs(w - prev) * 200000.0);
            prev = w;
        }
        const double bound = H::SheetRollShapeSlope(static_cast<float>(p));
        RR_CHECK(bound >= steepest * 0.9999);
        RR_CHECK(bound <= steepest * 1.03);
    }
    RR_CHECK_NEAR(H::SheetRollShapeSlope(1.0f), 3.14159265, 1e-5);
    // The troughs: the slope rises from 0 linearly ahead (finite curvature 2 pi^2 p^2) and falls to 0 as (1 - s)^(2p - 1) behind.
    for (double p : {static_cast<double>(H::kSheetRollSteepLow), static_cast<double>(H::kSheetRollSteepHigh)}) {
        const double curvature = 2.0 * 3.14159265358979 * 3.14159265358979 * p * p;
        for (double s : {1e-4, 1e-3, 1e-2}) {
            const double slope = (shape(s + 1e-7, p) - shape(s - 1e-7, p)) / 2e-7;
            RR_CHECK(slope >= 0.0);
            RR_CHECK(slope <= curvature * s * 1.02);
            RR_CHECK(slope >= curvature * s * 0.85);
        }
        const double back = (shape(1.0 - 1e-3 + 1e-7, p) - shape(1.0 - 1e-3 - 1e-7, p)) / 2e-7;
        RR_CHECK(std::fabs(back) < 0.05); // 0.001^(2p - 1) times the curvature's scale
        // (the old warp's slope 1.8 um past the trough was 35 % of its peak: here at most curvature x 1.8e-3 mm-of-18-mm)
        RR_CHECK((shape(1e-4, p) - shape(0.0, p)) / 1e-4 < 0.01 * H::SheetRollShapeSlope(static_cast<float>(p)));
    }
    // Each crest kind's phase gradient as the per-crest bound takes it (two noises of one lattice, each varying both ways: their slopes add
    // along the flow and across it), and its lattices and lives whole numbers of times in the loop (a wrap of the travel keeps every crest).
    for (const H::SheetCrestKind& k : {H::kSheetRollKind, H::kSheetRippleKind}) {
        const double noises = k.bend + k.drift;
        RR_CHECK_NEAR(k.phaseGrad, std::hypot(1.0 / k.lengthMm + noises * 1.5 / k.phaseAlongMm, noises * 1.5 / k.phaseAcrossMm), 2e-6);
        RR_CHECK_NEAR(k.loopCrests, H::kSheetWaveLoopMm / k.lengthMm, 1e-3);
        for (float lattice : {k.lengthMm, k.segmentLifeMm, k.phaseAlongMm})
            RR_CHECK_NEAR(std::fmod(static_cast<double>(H::kSheetWaveLoopMm), static_cast<double>(lattice)), 0.0, 1e-3);
        // The phase falls along the flow everywhere (no crest folds back): the noises' steepest change of the wavenumber under the mean's.
        RR_CHECK(noises * 1.5 / k.phaseAlongMm < 1.0 / k.lengthMm);
    }
    // The warped shape along a hump's wings (SheetRollWarpSlope): its bound holds the steepest slope of shape(s^q, p) for every p in use and
    // q up to 1 + kSheetRollBow, within 25 % where it binds (the steep crests: within 3 % from p 1.5 on, where the warp leaves the shape's own).
    {
        const double qMax = 1.0 + H::kSheetRollBow;
        double worstOver = 0.0, loosest = 0.0;
        for (double p = 1.0; p <= H::kSheetRollSteepHigh + 1e-9; p += 0.05)
            for (int qi = 0; qi <= 8; ++qi) {
                const double q = 1.0 + (qMax - 1.0) * qi / 8.0;
                double steepest = 0.0, prev = shape(0.0, p);
                for (int k = 1; k <= 100000; ++k) {
                    const double s0 = k / 100000.0, w = shape(std::pow(s0, q), p);
                    steepest = std::max(steepest, std::fabs(w - prev) * 100000.0);
                    prev = w;
                }
                const double bound = H::SheetRollWarpSlope(static_cast<float>(p), static_cast<float>(qMax));
                worstOver = std::max(worstOver, steepest / bound);
                if (qi == 8) loosest = std::max(loosest, bound / steepest);
            }
        std::printf("    warped roll shape: steepest over its bound at most %.4f; the bound at most %.3f times the steepest at q %.1f\n", worstOver,
                    loosest, qMax);
        RR_CHECK(worstOver <= 1.0);
        RR_CHECK(loosest < 1.35);
        // where the crest stands: back along the wings
        double peak1 = 0.0, peakQ = 0.0, best1 = -1.0, bestQ = -1.0;
        for (int k = 0; k <= 100000; ++k) {
            const double s0 = k / 100000.0, w1 = shape(s0, H::kSheetRollSteepHigh), wq = shape(std::pow(s0, qMax), H::kSheetRollSteepHigh);
            if (w1 > best1) best1 = w1, peak1 = s0;
            if (wq > bestQ) bestQ = wq, peakQ = s0;
        }
        std::printf("    the steepest crest's peak at %.3f of the wavelength, %.3f at a hump's end (%.1f mm back)\n", peak1, peakQ,
                    (peakQ - peak1) * H::kSheetRollLengthMm);
        RR_CHECK((peakQ - peak1) * H::kSheetRollLengthMm > 3.0);
    }
    // The value noises: 0..1, their slope at most 1.5 per cell along each axis, and periodic along x; SheetNoise2's pair from one lattice.
    double noiseSlope = 0.0, lo = 1.0, hi = 0.0, pairSlope = 0.0, pairLo = 1.0, pairHi = 0.0, sxy = 0.0, sxx = 0.0, syy = 0.0, mx = 0.0, my = 0.0;
    const int samples = 200000;
    for (int k = 0; k < samples; ++k) {
        const H::float2 p(100.0f + 50.0f * H::rr_unorm(H::rr_hash(3u * k)), 100.0f + 50.0f * H::rr_unorm(H::rr_hash(3u * k + 1u)));
        const float a = H::SheetNoise(p, 0u, 99u), b = H::SheetNoise(p + H::float2(1e-3f, 0.0f), 0u, 99u), c = H::SheetNoise(p + H::float2(0.0f, 1e-3f), 0u, 99u);
        noiseSlope = std::max(noiseSlope, static_cast<double>(std::max(std::fabs(b - a), std::fabs(c - a)) / 1e-3f));
        lo = std::min(lo, static_cast<double>(a));
        hi = std::max(hi, static_cast<double>(a));
        const float periodic = H::SheetNoise(p, 72u, 5u), shifted = H::SheetNoise(p + H::float2(72.0f, 0.0f), 72u, 5u);
        RR_CHECK(std::fabs(periodic - shifted) < 1e-4f);
        const H::float2 n0 = H::SheetNoise2(p, 0u, 77u), nx = H::SheetNoise2(p + H::float2(1e-3f, 0.0f), 0u, 77u), ny = H::SheetNoise2(p + H::float2(0.0f, 1e-3f), 0u, 77u);
        pairSlope = std::max({pairSlope, static_cast<double>(std::fabs(nx.x - n0.x)) / 1e-3, static_cast<double>(std::fabs(ny.x - n0.x)) / 1e-3,
                              static_cast<double>(std::fabs(nx.y - n0.y)) / 1e-3, static_cast<double>(std::fabs(ny.y - n0.y)) / 1e-3});
        pairLo = std::min({pairLo, static_cast<double>(n0.x), static_cast<double>(n0.y)});
        pairHi = std::max({pairHi, static_cast<double>(n0.x), static_cast<double>(n0.y)});
        const H::float2 pp = H::SheetNoise2(p, 80u, 3u), ps = H::SheetNoise2(p + H::float2(80.0f, 0.0f), 80u, 3u);
        RR_CHECK(std::fabs(pp.x - ps.x) < 1e-4f && std::fabs(pp.y - ps.y) < 1e-4f);
        mx += n0.x;
        my += n0.y;
        sxy += static_cast<double>(n0.x) * n0.y;
        sxx += static_cast<double>(n0.x) * n0.x;
        syy += static_cast<double>(n0.y) * n0.y;
    }
    mx /= samples;
    my /= samples;
    const double pairCorr = (sxy / samples - mx * my) / std::sqrt(std::max((sxx / samples - mx * mx) * (syy / samples - my * my), 1e-30));
    std::printf("    value noise: %.4f .. %.4f, steepest %.4f per cell; the pair: %.4f .. %.4f, steepest %.4f, correlation %.3f\n", lo, hi, noiseSlope,
                pairLo, pairHi, pairSlope, pairCorr);
    RR_CHECK(lo >= 0.0 && hi < 1.0);
    RR_CHECK(noiseSlope <= 1.5 + 1e-3);
    RR_CHECK(pairLo >= 0.0 && pairHi < 1.0);
    RR_CHECK(pairSlope <= 1.5 + 1e-3);
    RR_CHECK(std::fabs(pairCorr) < 0.05); // two independent noises
}

RR_TEST(SheetSurface_WavesAreIntermittentAndIrregular) {
    // The roll waves are humps that come and go, not a corrugation (the review's RV3-1): on a uniform sheet 40-60 % of the film lies flat
    // between them where 65-80 % of the crests stand, less where all of them do; their spacing wanders over 12-25 mm (p10-p90 of the
    // local wavelength); a column of the field (along the flow) no longer repeats two wavelengths on; the steep fronts lie ahead.
    const float amp = 0.18f;
    // (each share the mean over three times of the clock: a 600 mm patch holds some 33 crests of a class, which stand or not together over
    // 160 mm)
    double flat100 = 0.0, flat075 = 0.0, flat065 = 0.0, r1 = 0.0, r2 = 0.0;
    for (float travel : {500.0f, 2300.0f, 6100.0f}) {
        const Field f075 = RollField(-300.0f, 900.0f, 1200, 1200, 0.5f, amp, 0.75f, travel);
        flat100 += FlatShare(RollField(-300.0f, 900.0f, 1200, 1200, 0.5f, amp, 1.0f, travel)) / 3.0;
        flat075 += FlatShare(f075) / 3.0;
        flat065 += FlatShare(RollField(-300.0f, 900.0f, 1200, 1200, 0.5f, amp, 0.65f, travel)) / 3.0;
        r1 += ColumnCorrelation(f075, H::kSheetRollLengthMm) / 3.0;
        r2 += ColumnCorrelation(f075, 2.0 * H::kSheetRollLengthMm) / 3.0;
    }
    const Field f100 = RollField(-300.0f, 900.0f, 1200, 600, 0.5f, amp, 1.0f, 500.0f);
    // The local wavelength along a class: one over the phase's gradient along its direction.
    std::vector<double> lambda;
    for (int k = 0; k < 40000; ++k) {
        const unsigned j = k % H::kSheetWaveClasses;
        const H::float2 e = H::SheetWaveDirection(j);
        const H::float2 g(-1100.0f + 2200.0f * H::rr_unorm(H::rr_hash(7u * k + 1u)), 1000.0f * H::rr_unorm(H::rr_hash(7u * k + 2u)));
        const double dphi = (H::SheetRollPhase(g - e * 0.05f, j, 211.0f, kSalt) - H::SheetRollPhase(g + e * 0.05f, j, 211.0f, kSalt)) / 0.1;
        RR_CHECK(dphi > 0.0); // the phase falls along the direction everywhere: no crest folds back
        lambda.push_back(1.0 / std::max(dphi, 1e-9));
    }
    const double l10 = Percentile(lambda, 0.1), l50 = Percentile(lambda, 0.5), l90 = Percentile(lambda, 0.9);
    std::printf("    flat share (18 mm boxes): %.1f / %.1f / %.1f %% with all / 0.75 / 0.65 of the crests standing; spacing p10/50/90 %.1f / %.1f / "
                "%.1f mm; column autocorrelation at 1 / 2 wavelengths %.2f / %.2f\n",
                100.0 * flat100, 100.0 * flat075, 100.0 * flat065, l10, l50, l90, r1, r2);
    RR_CHECK(flat075 >= 0.30 && flat075 <= 0.60);
    RR_CHECK(flat065 >= 0.36 && flat065 <= 0.66);
    RR_CHECK(flat100 < flat075 && flat075 < flat065);
    RR_CHECK(flat100 < 0.36);
    RR_CHECK(l10 >= 12.0 && l90 <= 26.0);
    RR_CHECK(l90 - l10 >= 7.0);
    RR_CHECK(r2 < 0.3);
    // The front: along the flow the field falls steeply ahead of each crest and rises gently behind it.
    double fall = 0.0, rise = 0.0;
    for (int x = 0; x < f100.w; x += 7)
        for (int y = 1; y < f100.h; ++y) {
            const double d = (f100.At(x, y - 1) - f100.At(x, y)) / f100.step; // up the glass: ahead
            fall = std::max(fall, -d);
            rise = std::max(rise, d);
        }
    std::printf("    steepest fall ahead %.4f, rise behind %.4f\n", fall, rise);
    RR_CHECK(fall > 1.3 * rise);
}

RR_TEST(SheetSurface_CrestsRunFasterThanTheWater) {
    // The clock carries every class rigidly: after dt at speed c the crests stand c dt further on, exactly (their phase is the travel's);
    // they run at kSheetRollSpeedGain (ripples kSheetRippleSpeedGain) times the water's mean speed, faster than the water. What stands,
    // and the humps along it, change slowly over the travel (kSheetRollSegmentLifeMm): the field a step on is the one behind
    // up to that change.
    RR_CHECK(H::kSheetRollSpeedGain > 1.0f && H::kSheetRippleSpeedGain > 1.0f);
    const float water = 0.12f, c = H::kSheetRollSpeedGain * water, dt = 1.0f / 60.0f;
    const float t0 = 731.0f, t1 = H::SheetWaveTravel(t0, c, dt);
    RR_CHECK_NEAR(t1 - t0, 1000.0 * c * dt, 1e-3);
    const unsigned j = 7;
    const H::float2 e = H::SheetWaveDirection(j), g0(-80.0f, 510.0f);
    double worstPhase = 0.0, worstRipple = 0.0;
    for (int k = 0; k < 4000; ++k) {
        const float x = 0.1f * k;
        worstPhase = std::max(worstPhase, static_cast<double>(std::fabs(H::SheetRollPhase(g0 + e * x, j, t1, kSalt) -
                                                                         H::SheetRollPhase(g0 + e * (x - (t1 - t0)), j, t0, kSalt))));
        const float r1 = H::SheetRipplePhase(g0 + e * x, j, t1, 9u), r0 = H::SheetRipplePhase(g0 + e * (x - (t1 - t0)), j, t0, 9u);
        worstRipple = std::max(worstRipple, static_cast<double>(std::fabs(r1 - r0)));
    }
    std::printf("    a step of %.3f mm: the phase c dt behind differs by %.2e, the ripples by %.2e\n", t1 - t0, worstPhase, worstRipple);
    // (the position along the class is a float of some 1e4 mm: one rounding step, 2 um, at the phase's steepest gradient)
    RR_CHECK(worstPhase < 1e-3);
    RR_CHECK(worstRipple < 5e-3);
    // The crests found along the direction (the phase's whole numbers, where the shape is 0 and its crest 0.3-0.45 of a spacing behind)
    // moved by c dt (5 mm at 0.3 m/s and 60 Hz) while the water moved 2 mm.
    auto troughs = [&](float travel) {
        std::vector<double> out;
        double prev = H::SheetRollPhase(g0, j, travel, kSalt);
        for (int k = 1; k < 20000; ++k) {
            const double ph = H::SheetRollPhase(g0 + e * (0.02f * k), j, travel, kSalt);
            if (std::floor(ph) != std::floor(prev)) out.push_back(0.02 * k);
            prev = ph;
        }
        return out;
    };
    const std::vector<double> a = troughs(t0), b = troughs(t1);
    double shift = 0.0;
    int matched = 0;
    for (double x : a) {
        double best = 1e9;
        for (double y : b)
            if (y > x && y - x < best) best = y - x;
        if (best < 9.0) {
            shift += best;
            ++matched;
        }
    }
    RR_CHECK(matched > 15);
    shift /= std::max(matched, 1);
    std::printf("    %d crests moved %.3f mm in one 60 Hz frame (c dt %.3f mm; the water %.3f mm)\n", matched, shift, 1000.0 * c * dt, 1000.0 * water * dt);
    RR_CHECK_NEAR(shift, 1000.0 * c * dt, 0.05);
    RR_CHECK(shift > 1000.0 * water * dt);
    // The field itself a step on: the one c dt behind up to its humps changing over that travel - their progress u by at most the noise's
    // 1.5 per lattice over the taper's width per mm of travel, which moves the hump's height (the smoothstep's 1.5) and its wings' warp (the
    // shape's steepest slope over e, q by 2 bow), times the amplitude and the crest's height.
    double worstField = 0.0;
    const float amp = 0.1f;
    for (int k = 0; k < 4000; ++k) {
        const H::float2 g = g0 + e * (0.1f * k);
        const H::float2 up(e.x * 0.1f, e.y * 0.1f);
        auto roll = [&](H::float2 p, float travel) { return H::SheetWaves(Uniform(p, up, amp, 0.0f, travel, 0.0f, 0.8f)).height; };
        worstField = std::max(worstField, static_cast<double>(std::fabs(roll(g, t1) - roll(g - e * (t1 - t0), t0))));
    }
    const double uRate = 1.5 / (H::kSheetRollSegmentWidth * H::kSheetRollSegmentLifeMm);
    const double evolution = amp * H::kSheetRollCrestHigh * H::SheetCrestAcross(H::kSheetRollKind, H::kSheetRollSteepHigh, static_cast<float>(uRate)) * (t1 - t0);
    std::printf("    the field a step on against the one behind: %.2e mm (bound %.2e)\n", worstField, evolution);
    RR_CHECK(worstField <= evolution * 1.01 + 2e-4);
}

RR_TEST(SheetSurface_WavesAreContinuousInTime) {
    // No phase is reset: the clock runs on and wraps after kSheetWaveLoopMm, a whole number of every lattice, wavelength, crest life and
    // segment life, so the waves at a point change smoothly at every time, the wrap included.
    const H::float2 u(0.03f, 0.11f);
    const float loop = H::kSheetWaveLoopMm;
    double worstStep = 0.0, worstWrap = 0.0;
    for (int p = 0; p < 300; ++p) {
        const H::float2 g(-900.0f + 6.1f * p, 80.0f + 3.3f * p);
        const float step = 0.05f; // mm of travel: 0.17 ms at 0.3 m/s
        float prev = H::SheetWaves(Uniform(g, u, 0.06f, 0.012f, loop - 40.0f * step, loop - 40.0f * step)).height;
        for (int k = -39; k <= 40; ++k) {
            const float t = loop + k * step;
            const float tw = t - loop * std::floor(t / loop); // the clock as CSSheetWaves keeps it
            const float h = H::SheetWaves(Uniform(g, u, 0.06f, 0.012f, tw, tw)).height;
            const double jump = std::fabs(h - prev);
            worstStep = std::max(worstStep, jump);
            if (k == 0 || k == 1) worstWrap = std::max(worstWrap, jump);
            prev = h;
        }
    }
    std::printf("    largest change per 0.05 mm of travel: %.2e mm (at the wrap %.2e mm)\n", worstStep, worstWrap);
    // The waves slope under kSheetWaveSlopeCap: under 0.006 mm per 0.05 mm of travel, with what stands changing.
    RR_CHECK(worstStep < 0.006);
    RR_CHECK(worstWrap < 0.006);
    RR_CHECK(worstWrap <= worstStep * 1.5 + 1e-4);
    // And the clock wraps continuously.
    RR_CHECK_NEAR(H::SheetWaveTravel(loop - 1.0f, 0.3f, 0.01f), 2.0, 1e-3);
}

RR_TEST(SheetSurface_SlopeNeverExceedsTheCap) {
    // The waves' total slope stays under kSheetWaveSlopeCap: every crest of both kinds under its own bound (common/sheet_surface.hlsli
    // SheetCrestClass, SheetWaveLimit); both kinds at their largest amplitudes, every roll crest standing or most, flows on a class
    // and between two (where both classes' crests meet in the 4-norm), at 150000 points spread over a windshield; and across a front,
    // where the amplitudes rise from the contact line (their change along the glass counts too).
    const float stepMm = 0.1f;
    double worst = 0.0, worstFront = 0.0;
    for (float angleDeg : {0.0f, 7.5f, 33.0f, 97.5f, 181.0f, 262.5f}) {
        const float a = angleDeg * 3.14159265f / 180.0f;
        const H::float2 u(0.2f * std::cos(a), 0.2f * std::sin(a));
        for (int k = 0; k < 25000; ++k) {
            const H::float2 g(-1150.0f + 2300.0f * H::rr_unorm(H::rr_hash(2u * k + 5u)), 1050.0f * H::rr_unorm(H::rr_hash(2u * k + 6u)));
            const float take = (k & 1) ? 1.0f : 0.75f;
            auto h = [&](H::float2 p) { return H::SheetWaves(Uniform(p, u, H::kSheetRollCapMm, H::kSheetRippleCapMm, 517.0f, 211.0f, take)).height; };
            const double sx = (h(g + H::float2(0.5f * stepMm, 0.0f)) - h(g - H::float2(0.5f * stepMm, 0.0f))) / stepMm;
            const double sy = (h(g + H::float2(0.0f, 0.5f * stepMm)) - h(g - H::float2(0.0f, 0.5f * stepMm))) / stepMm;
            worst = std::max(worst, std::hypot(sx, sy));
        }
    }
    // A front: the depth rises from h_e at y = 0 into a 0.2 mm sheet over 6 mm (the B-spline of a step), its amplitudes and the take
    // from 0 within 4 mm of the line, their gradients by differences as the resolve takes them.
    auto depthAt = [](float y) { return y <= 0.0f ? 0.0f : H::kSheetEdgeMm + (0.2f - H::kSheetEdgeMm) * H::smoothstep(0.0f, 6.0f, y); };
    auto ampsAt = [&](float y, float& roll, float& ripple, float& take) {
        const float hb = depthAt(y);
        const float slope = (depthAt(y + 0.05f) - depthAt(y - 0.05f)) / 0.1f;
        const float d = H::SheetEdgeDistance(hb, slope);
        const float drive = H::smoothstep(0.0f, 0.15f, hb);
        roll = H::SheetRollAmplitude(hb, drive, d);
        ripple = H::SheetRippleAmplitude(hb, 0.2f, 30.0f, drive, d);
        take = H::SheetRollTake(drive);
    };
    const H::float2 uf(0.0f, -0.2f);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 60; ++x) {
            auto h = [&](float px, float py) {
                float r, s, t, r1, s1, t1, r0, s0, t0;
                ampsAt(py, r, s, t);
                ampsAt(py + 0.5f, r1, s1, t1);
                ampsAt(py - 0.5f, r0, s0, t0);
                H::SheetWaveInput w = Uniform(H::float2(px, py + 500.0f), uf, r, s, 517.0f, 211.0f, t);
                w.gradRoll = std::fabs(r1 - r0); // per mm, one height texel apart as the resolve's ddx_fine
                w.gradRipple = std::fabs(s1 - s0);
                w.gradTake = std::fabs(t1 - t0);
                return H::SheetWaves(w).height;
            };
            const float px = 10.0f + stepMm * x, py = 0.05f + stepMm * y;
            const double sx = (h(px + 0.5f * stepMm, py) - h(px - 0.5f * stepMm, py)) / stepMm;
            const double sy = (h(px, py + 0.5f * stepMm) - h(px, py - 0.5f * stepMm)) / stepMm;
            worstFront = std::max(worstFront, std::hypot(sx, sy));
        }
    std::printf("    steepest wave slope: %.4f at the largest amplitudes, %.4f across a front (cap %.2f)\n", worst, worstFront, H::kSheetWaveSlopeCap);
    RR_CHECK(worst <= H::kSheetWaveSlopeCap * 1.005); // the 0.1 mm differences' own rounding
    RR_CHECK(worstFront <= H::kSheetWaveSlopeCap * 1.005);
    // The cap is approached, not undercut by far. (Ripples drawn on the humps' fronts reserve their whole share of it, their window's change
    // in their bound: the roll waves keep about half the cap where both are drawn, all of it where a frame shows no ripples.)
    RR_CHECK(worst > 0.3 * H::kSheetWaveSlopeCap);
}

RR_TEST(SheetSurface_ClassesFollowTheFlow) {
    // The two classes around the flow's direction, the weight smooth across a class: at a class's own direction it is that class alone.
    for (unsigned j = 0; j < H::kSheetWaveClasses; ++j) {
        const H::float2 e = H::SheetWaveDirection(j);
        const H::SheetWavePair p = H::SheetWaveClassesOf(e * 0.1f);
        const bool alone = (p.ja == j && p.wb < 1e-4f) || (p.jb == j && p.wb > 1.0f - 1e-4f);
        RR_CHECK(alone);
    }
    // Halfway between two classes, half each.
    const float a = (2.5f / H::kSheetWaveClasses) * 6.2831853f;
    const H::SheetWavePair mid = H::SheetWaveClassesOf(H::float2(std::cos(a), std::sin(a)));
    RR_CHECK(mid.ja == 2u && mid.jb == 3u);
    RR_CHECK_NEAR(mid.wb, 0.5, 1e-3);
    // Straight down without a flow.
    const H::SheetWavePair none = H::SheetWaveClassesOf(H::float2(0.0f, 0.0f));
    RR_CHECK((none.ja == 18u && none.wb < 1e-3f) || (none.jb == 18u && none.wb > 0.999f));
    // Halfway the two classes take turns: as many crests stand as on one class (the flat share within a few percent), none at half height.
    const float amp = 0.15f;
    Field one, turn;
    one.w = turn.w = 1200;
    one.h = turn.h = 1200;
    one.v.resize(1440000);
    turn.v.resize(1440000);
    const float b = (6.5f / H::kSheetWaveClasses) * 6.2831853f;
    for (int y = 0; y < 1200; ++y)
        for (int x = 0; x < 1200; ++x) {
            const H::float2 g(-300.0f + 0.5f * x, 900.0f - 0.5f * y);
            one.v[static_cast<size_t>(y) * 1200 + x] = H::SheetWaves(Uniform(g, H::float2(0.0f, 0.1f), amp, 0.0f, 300.0f, 0.0f, 0.75f)).height;
            turn.v[static_cast<size_t>(y) * 1200 + x] = H::SheetWaves(Uniform(g, H::float2(std::cos(b), std::sin(b)), amp, 0.0f, 300.0f, 0.0f, 0.75f)).height;
        }
    double topOne = 0.0, topTurn = 0.0;
    for (double v : one.v) topOne = std::max(topOne, v);
    for (double v : turn.v) topTurn = std::max(topTurn, v);
    const double flatOne = FlatShare(one), flatTurn = FlatShare(turn);
    std::printf("    on one class: flat %.1f %%, highest %.4f mm; halfway between two: flat %.1f %%, highest %.4f mm\n", 100.0 * flatOne, topOne, 100.0 * flatTurn, topTurn);
    RR_CHECK(std::fabs(flatTurn - flatOne) < 0.12);
    RR_CHECK(topTurn > 0.8 * topOne);
}

RR_TEST(SheetSurface_CrestsHaveTheirOwnHeights) {
    // Every crest is a hump of its own height and shape (kSheetRollCrestLow .. High times the amplitude, its front steeper the higher it
    // is), broken into segments along itself that reach nothing (30-60 % of a crest's length flat); two crests' segments unalike; a crest
    // keeps all of it when the clock wraps.
    const unsigned j = 6; // straight up the glass
    const float amp = 0.1f;
    // The highest point of each crest along x = const (whole: take 1, segment whole where the noise allows), over 2 m of crests.
    std::vector<double> peaks;
    for (int col = 0; col < 40; ++col) {
        double best = 0.0, prevPhase = std::floor(H::SheetRollPhase(H::float2(-500.0f + 25.0f * col, 0.0f), j, 37.0f, kSalt));
        for (int k = 0; k <= 20000; ++k) {
            const H::float2 g(-500.0f + 25.0f * col, 0.1f * k);
            const double ph = std::floor(H::SheetRollPhase(g, j, 37.0f, kSalt));
            if (ph != prevPhase) {
                if (best > 0.0) peaks.push_back(best / amp);
                best = 0.0;
                prevPhase = ph;
            }
            best = std::max(best, static_cast<double>(RollUp(g, amp, 1.0f, 37.0f)));
        }
    }
    double lo = 9.0, hi = 0.0;
    for (double v : peaks) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    std::sort(peaks.begin(), peaks.end());
    const double p90 = Percentile(peaks, 0.9);
    std::printf("    %zu crest peaks: %.3f .. %.3f of the amplitude, p90 %.3f\n", peaks.size(), lo, hi, p90);
    RR_CHECK(peaks.size() > 500);
    RR_CHECK(hi <= H::kSheetRollCrestHigh + 1e-3);
    RR_CHECK(p90 > 0.95 * H::kSheetRollCrestLow); // whole crests reach their own heights
    // Along one crest (fixed phase), its segments: the share of its length where it is nothing, and two crests unalike.
    std::vector<double> c0, c1;
    int flat0 = 0, n0 = 0;
    for (int k = 0; k < 40000; ++k) {
        const float b = 0.1f * k;
        // (the crest's hump at its middle: a point of the crest, the phase held there by the bend - sampled along b at the crest's own
        // phase via the class's frame)
        const H::float2 e = H::SheetWaveDirection(j);
        const H::float2 g(-2000.0f + b, 0.0f);
        double best0 = 0.0, best1 = 0.0;
        for (int s = 0; s < 40; ++s) {
            const H::float2 p = g + e * (0.5f * s);
            const double ph = H::SheetRollPhase(p, j, 0.0f, kSalt);
            const double v = RollUp(p, amp, 1.0f, 0.0f);
            if (std::floor(ph) == std::floor(H::SheetRollPhase(g, j, 0.0f, kSalt))) best0 = std::max(best0, v);
            else best1 = std::max(best1, v);
        }
        c0.push_back(best0);
        c1.push_back(best1);
        flat0 += best0 < 0.02 * amp ? 1 : 0;
        ++n0;
    }
    double m0 = 0.0, m1 = 0.0;
    for (size_t k = 0; k < c0.size(); ++k) {
        m0 += c0[k];
        m1 += c1[k];
    }
    m0 /= c0.size();
    m1 /= c1.size();
    double cov = 0.0, v0 = 0.0, v1 = 0.0;
    for (size_t k = 0; k < c0.size(); ++k) {
        cov += (c0[k] - m0) * (c1[k] - m1);
        v0 += (c0[k] - m0) * (c0[k] - m0);
        v1 += (c1[k] - m1) * (c1[k] - m1);
    }
    const double corr = cov / std::sqrt(std::max(v0 * v1, 1e-30));
    std::printf("    along a crest: flat over %.1f %% of its length; its hump against the next crest's: correlation %.3f\n", 100.0 * flat0 / n0, corr);
    RR_CHECK(static_cast<double>(flat0) / n0 > 0.15 && static_cast<double>(flat0) / n0 < 0.65);
    RR_CHECK(std::fabs(corr) < 0.35);
    // The front: a crest's shape is steeper the higher it is.
    RR_CHECK(H::SheetRollShapeSlope(H::kSheetRollSteepHigh) > 1.4f * H::SheetRollShapeSlope(H::kSheetRollSteepLow));
    // The wrap: a travel a loop on draws the same crests at the same heights.
    double worstWrap = 0.0;
    for (int k = 0; k < 5000; ++k) {
        const H::float2 g(-1100.0f + 0.44f * k, 50.0f + 0.19f * k);
        const H::float2 u(0.03f, 0.1f);
        worstWrap = std::max(worstWrap, static_cast<double>(std::fabs(H::SheetWaves(Uniform(g, u, amp, 0.0f, 12.5f, 0.0f, 0.8f)).height -
                                                                       H::SheetWaves(Uniform(g, u, amp, 0.0f, 12.5f + H::kSheetWaveLoopMm, 0.0f, 0.8f)).height)));
    }
    std::printf("    a loop of travel on: largest difference %.2e\n", worstWrap);
    RR_CHECK(worstWrap < 2e-3); // (a position of some 1e4 mm in float: a rounding step at the steepest slope)
}

RR_TEST(SheetSurface_DriveIsTheFilmsOwnFlow) {
    // The film's own flow (common/sheet_flux.hlsli SheetDriveFlow): gravity alone drains it at rho g h^2 / (3 mu), the air alone drags it
    // at h tau / (2 mu), against each other it stands still at h* = 3 tau / (2 rho g) - the substeps' u(h) without the spray's push. Its
    // kinematic waves, which the crests are drawn across, run at dq/dh: 3 u under gravity, 2 u under the air, and down where the water
    // stands still, as fast as gravity alone would move it.
    const float h = 0.1e-3f, g = 9.6f;
    const H::SheetDrive drain = H::SheetDriveFlow(h, H::float2(0.0f, 0.0f), H::float2(0.0f, -g));
    RR_CHECK_NEAR(drain.u.x, 0.0, 1e-9);
    RR_CHECK_NEAR(drain.u.y, -H::kSheetDensity * g * h * h / (3.0f * H::kSheetViscosity), 1e-6);
    RR_CHECK_NEAR(drain.c.y, 3.0 * drain.u.y, 1e-6);
    const H::float2 air(0.0f, 12.0f);
    const float tau = H::SheetAirShear(air).y * H::SheetWaveFactor(h);
    const H::SheetDrive drag = H::SheetDriveFlow(h, air, H::float2(0.0f, 0.0f));
    RR_CHECK_NEAR(drag.u.y, h * tau / (2.0f * H::kSheetViscosity), 1e-6);
    RR_CHECK_NEAR(drag.c.y, 2.0 * drag.u.y, 1e-6);
    float lo = 0.02e-3f, hi = 0.6e-3f; // where the water's vertical flow turns, by bisection
    for (int k = 0; k < 60; ++k) {
        const float mid = 0.5f * (lo + hi);
        (H::SheetDriveFlow(mid, air, H::float2(0.0f, -g)).u.y > 0.0f ? lo : hi) = mid;
    }
    const float hStar = 0.5f * (lo + hi);
    const float tauStar = H::SheetAirShear(air).y * H::SheetWaveFactor(hStar);
    const H::SheetDrive still = H::SheetDriveFlow(hStar, air, H::float2(0.0f, -g));
    std::printf("    drain %.4f m/s at 0.1 mm, drag %.4f m/s under 12 m/s of air; the water stands still at %.4f mm (3 tau / (2 rho g) %.4f mm), "
                "its waves run there at %.4f m/s\n", -drain.u.y, drag.u.y, 1e3f * hStar, 1e3 * 3.0 * tauStar / (2.0 * H::kSheetDensity * g), still.c.y);
    RR_CHECK_NEAR(hStar, 3.0 * tauStar / (2.0 * H::kSheetDensity * g), 2e-6);
    RR_CHECK(still.c.y < 0.0f); // down
    RR_CHECK_NEAR(still.c.y, -H::kSheetDensity * g * hStar * hStar / (3.0f * H::kSheetViscosity), 2e-4);
    // The waves' drive: none on a still film under still air; it follows the film's Reynolds number from 1 to 15 (a pass's driven sheet
    // runs at 2-19) or the air's shear from 0.2 to 1.5 Pa, where the waves run at 3 cm/s or more; none where they stand.
    RR_CHECK(H::SheetRollDrive(0.1f, 0.0f, 0.0f, 0.1f) == 0.0f);
    RR_CHECK(H::SheetRollDrive(0.1f, 0.01f, 0.2f, 0.1f) == 0.0f); // Re 1, 0.2 Pa
    RR_CHECK_NEAR(H::SheetRollDrive(0.1f, 0.2f, 0.0f, 0.1f), 1.0, 1e-6);  // Re 20
    RR_CHECK_NEAR(H::SheetRollDrive(0.1f, 0.0f, 2.0f, 0.1f), 1.0, 1e-6);
    RR_CHECK(H::SheetRollDrive(0.1f, 0.0f, 2.0f, 0.005f) == 0.0f);
    const float re5 = H::SheetRollDrive(0.1f, 0.05f, 0.0f, 0.1f), re10 = H::SheetRollDrive(0.1f, 0.1f, 0.0f, 0.1f);
    std::printf("    drive at Re 5 / 10: %.3f / %.3f; at 1 Pa: %.3f\n", re5, re10, H::SheetRollDrive(0.1f, 0.0f, 1.0f, 0.1f));
    RR_CHECK(re5 > 0.0f && re5 < re10 && re10 < 1.0f);
    // What stands follows it: from kSheetRollTakeFloor to all.
    RR_CHECK_NEAR(H::SheetRollTake(0.0f), H::kSheetRollTakeFloor, 1e-6);
    RR_CHECK_NEAR(H::SheetRollTake(1.0f), 1.0, 1e-6);
    RR_CHECK(H::SheetRollTake(0.25f) > H::SheetRollTake(0.1f));
}

RR_TEST(SheetSurface_ClockStepsAreCapped) {
    // The ripples' clock carries their true travel and the resolve draws them at what a frame's exposure keeps of it (the review's R4S-1:
    // capped at 1.8 mm a frame they crawled at 0.027-0.108 m/s at 15-60 Hz, slower than the water they ride, at 0.858 of their height); what
    // the exposure loses is a spread (SheetRippleFadedSlope), so a frame keeps all of their slope variance, drawn or spread. The roll waves'
    // clock carries their true travel (up to kSheetRollExposureMax exposure samples), and the resolve draws them at as many times within
    // the frame as keep each under kSheetWaveStepMax of the mean wavelength (the review's RV3-5: capped at 0.3 wavelength a frame they ran
    // 0.081 m/s at 15 Hz, slower than the water's 0.12). Two samples hold the true travel at 30 Hz and up; at 15 Hz the step stops at 0.6
    // wavelength, 0.162 m/s, still faster than the water.
    const float speed = 0.217f; // m/s: spray_truck_80's crest clock at pass + 0.4 s
    const float water = 0.12f;  // m/s: the water there
    RR_CHECK_NEAR(H::SheetRippleFrameStep(0.3f, 1.0f / 60.0f), 5.0, 1e-4);
    RR_CHECK(H::SheetRippleFrameStep(-1.0f, 0.1f) == 0.0f);
    for (float hz : {15.0f, 30.0f, 60.0f, 144.0f}) {
        const float step = H::SheetRollFrameStep(speed, 1.0f / hz);
        const unsigned samples = H::SheetRollExposureSamples(step);
        const float shown = H::SheetWaveSteady(step / samples, H::kSheetRollLengthMm);
        const float rippleStep = H::SheetRippleFrameStep(0.3f, 1.0f / hz);
        const float ripple = H::SheetWaveSteady(rippleStep, H::kSheetRippleLengthMm);
        const float amp = H::kSheetRippleCapMm, rms = H::kSheetRippleRmsSlope * amp;
        const float drawn = ripple * rms, spread = H::SheetRippleFadedSlope(amp, ripple, 1.0f);
        std::printf("    %3.0f Hz: the roll waves run %.2f mm a frame (%.3f m/s) in %u exposure samples, each showing %.3f of them; the ripples at "
                    "0.3 m/s run %.2f mm (%.3f m/s), shown %.3f, the rest a spread of slope %.4f\n", hz, step, step * hz / 1000.0f, samples, shown,
                    rippleStep, rippleStep * hz / 1000.0f, ripple, spread);
        RR_CHECK_NEAR(step, std::min(1000.0 * speed / hz, static_cast<double>(H::kSheetRollExposureMax * H::kSheetWaveStepMax * H::kSheetRollLengthMm)),
                      1e-3);
        RR_CHECK(step * hz / 1000.0f > water); // the crests outrun the water at every rate
        RR_CHECK(step / samples <= H::kSheetWaveStepMax * H::kSheetRollLengthMm + 1e-4f);
        RR_CHECK(samples >= 1u && samples <= H::kSheetRollExposureMax);
        RR_CHECK(shown >= 0.85f);
        RR_CHECK_NEAR(rippleStep * hz / 1000.0f, 0.3, 1e-4); // the ripples run at their own speed at every rate
        RR_CHECK_NEAR(drawn * drawn + spread * spread, rms * rms, 1e-9); // drawn or spread, none of their slope variance is lost
    }
    // At 0.3 m/s a 60 Hz frame shows none of them (five sixths of a wavelength a frame: strobing), a 144 Hz frame most.
    RR_CHECK(H::SheetWaveSteady(H::SheetRippleFrameStep(0.3f, 1.0f / 60.0f), H::kSheetRippleLengthMm) == 0.0f);
    RR_CHECK(H::SheetWaveSteady(H::SheetRippleFrameStep(0.3f, 1.0f / 144.0f), H::kSheetRippleLengthMm) > 0.5f);
    RR_CHECK_EQ(H::SheetRollExposureSamples(1000.0f * speed / 60.0f), 1u); // 60 Hz draws one
    RR_CHECK_NEAR(H::SheetRollFrameStep(2.0f, 0.1f), H::kSheetRollExposureMax * H::kSheetWaveStepMax * H::kSheetRollLengthMm, 1e-4);
    // The samples' travels: their middles over the frame's step, kept under the loop.
    RR_CHECK_NEAR(H::SheetRollExposureTravel(100.0f, 12.0f, 0u, 3u), 98.0, 1e-4);
    RR_CHECK_NEAR(H::SheetRollExposureTravel(100.0f, 12.0f, 2u, 3u), 90.0, 1e-4);
    RR_CHECK_NEAR(H::SheetRollExposureTravel(1.0f, 12.0f, 0u, 1u), H::kSheetWaveLoopMm - 5.0, 1e-3);
    RR_CHECK_NEAR(H::SheetWaveCarry(H::kSheetWaveLoopMm - 1.0f, 3.0f), 2.0, 1e-3);
}

RR_TEST(SheetSurface_ImpactsAreCratersThatOpenAndDie) {
    // A fresh hit's craters (common/sheet_surface.hlsli SheetImpacts): the profile, how many sites hold one against the turbidity at their
    // centres, a crater's life, the clock's wrap, and the slope the cap's bound promises.
    RR_CHECK_NEAR(H::SheetImpactProfile(0.0f), -1.0, 1e-6);
    RR_CHECK(H::SheetImpactProfile(2.0f) == 0.0f && H::SheetImpactProfile(3.5f) == 0.0f);
    double steep = 0.0, rim = -1.0, rimAt = 0.0;
    for (int k = 1; k < 20000; ++k) {
        const double x = 2.0 * k / 20000.0, dx = 1e-3;
        steep = std::max(steep, std::fabs(H::SheetImpactProfile(static_cast<float>(x + dx)) - H::SheetImpactProfile(static_cast<float>(x - dx))) / (2.0 * dx));
        if (H::SheetImpactProfile(static_cast<float>(x)) > rim) {
            rim = H::SheetImpactProfile(static_cast<float>(x));
            rimAt = x;
        }
    }
    // A crater's life: its relief open^2 x fade, its slope open x fade (the radius grows with open), at their largest.
    double lifeSlope = 0.0, lifeRelief = 0.0;
    for (int k = 0; k <= 40000; ++k) {
        const double age = H::kSheetImpactLife * k / 40000.0, open = 1.0 - std::exp(-age / H::kSheetImpactOpen), fade = 1.0 - age / H::kSheetImpactLife;
        lifeSlope = std::max(lifeSlope, open * fade);
        lifeRelief = std::max(lifeRelief, open * open * fade);
    }
    std::printf("    crater profile: steepest %.4f per radius, rim %.4f at %.3f radii; a crater's life at its most: relief %.4f, slope %.4f\n", steep, rim,
                rimAt, lifeRelief, lifeSlope);
    RR_CHECK_NEAR(steep, 2.0214, 2e-3);
    RR_CHECK_NEAR(rim, 0.4946, 1e-3);
    RR_CHECK_NEAR(H::kSheetImpactSlope, 1.5 * steep * lifeSlope / ((1.0 - H::kSheetImpactRadiusSpread) * H::kSheetImpactRadiusMm), 2e-3);
    auto all = [](float t) { return H::float4(t, t, t, t); };
    // Under the turbidity they start at, none; above it a growing share of the glass holds a crater at a time.
    double share[3] = {};
    const float turbs[3] = {0.15f, 0.4f, 0.8f};
    for (int t = 0; t < 3; ++t) {
        int lit = 0, n = 0;
        for (int k = 0; k < 40000; ++k) {
            const H::float2 g(-900.0f + 0.0371f * k * 47.0f, 100.0f + 0.0213f * k * 31.0f);
            const float clock = 0.0137f * k;
            lit += std::fabs(H::SheetImpacts(g, clock, 0.0f, all(turbs[t]), 1u, 5u)) > 1e-6f ? 1 : 0;
            ++n;
        }
        share[t] = static_cast<double>(lit) / n;
    }
    std::printf("    share of points under a crater: %.3f / %.3f / %.3f at turbidity 0.15 / 0.4 / 0.8\n", share[0], share[1], share[2]);
    RR_CHECK(share[0] == 0.0);
    RR_CHECK(share[1] > 0.05 && share[2] > share[1]);
    // A crater is gone kSheetImpactLife after it struck: every site's relief is 0 for the rest of its cycle, at any turbidity.
    double worstLate = 0.0;
    for (int k = 0; k < 20000; ++k) {
        const H::float2 g(-300.0f + 0.73f * k, 400.0f + 0.37f * k);
        // (the four sites nearest the point reach it, each at its own phase: points and times where all four are past their life)
        const H::float2 q = g * (1.0f / H::kSheetImpactCellMm) - H::float2(0.5f, 0.5f);
        const float clock = 0.01f * k;
        bool allLate = true;
        const H::float2 base(std::floor(q.x), std::floor(q.y));
        for (int s = 0; s < 4; ++s) {
            const H::float2 cs = base + H::float2(static_cast<float>(s & 1), static_cast<float>(s >> 1));
            const unsigned site = H::SheetImpactSite(cs, 5u);
            const float t = clock / H::kSheetImpactCycle + H::rr_unorm(site);
            if ((t - std::floor(t)) * H::kSheetImpactCycle < H::kSheetImpactLife) allLate = false;
        }
        if (allLate) worstLate = std::max(worstLate, static_cast<double>(std::fabs(H::SheetImpacts(g, clock, 0.0f, all(1.0f), 1u, 5u))));
    }
    RR_CHECK(worstLate == 0.0);
    // The wrap of the clock: the same craters at the same ages.
    double worstWrap = 0.0;
    for (int k = 0; k < 20000; ++k) {
        const H::float2 g(-500.0f + 0.051f * k, 300.0f + 0.023f * k);
        const float clock = 0.003f + 1e-5f * k;
        worstWrap = std::max(worstWrap, static_cast<double>(std::fabs(H::SheetImpacts(g, clock, 0.0f, all(1.0f), 1u, 5u) -
                                                                       H::SheetImpacts(g, clock + H::kSheetImpactLoop, 0.0f, all(1.0f), 1u, 5u))));
    }
    std::printf("    the clock's wrap: largest difference %.2e\n", worstWrap);
    RR_CHECK(worstWrap < 0.02); // (60 s in float: some 4 us of a crater's age)
    // The slope: never over the bound the cap uses (per mm of relief), on a 0.05 mm grid at many times, with and without the exposure.
    double worstSlope = 0.0;
    for (int k = 0; k < 400; ++k) {
        const float clock = 0.0011f * k;
        const unsigned samples = (k & 1) ? 3u : 1u;
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 40; ++x) {
                const H::float2 g(13.0f + 0.5f * x + 0.017f * k, 27.0f + 0.5f * y);
                auto rel = [&](H::float2 p) { return H::SheetImpacts(p, clock, 0.033f, all(1.0f), samples, 5u); };
                const float sx = (rel(g + H::float2(0.025f, 0.0f)) - rel(g - H::float2(0.025f, 0.0f))) / 0.05f;
                const float sy = (rel(g + H::float2(0.0f, 0.025f)) - rel(g - H::float2(0.0f, 0.025f))) / 0.05f;
                worstSlope = std::max(worstSlope, std::hypot(static_cast<double>(sx), static_cast<double>(sy)));
            }
    }
    std::printf("    steepest crater slope %.4f per mm of relief (the cap's bound %.4f)\n", worstSlope, H::kSheetImpactSlope);
    RR_CHECK(worstSlope <= H::kSheetImpactSlope);
    RR_CHECK(worstSlope > 0.3 * H::kSheetImpactSlope);
    // The amplitude: a share of the depth, capped, faded at the contact line.
    RR_CHECK_NEAR(H::SheetImpactAmplitude(0.1f, 10.0f), H::kSheetImpactShare * 0.1, 1e-6);
    RR_CHECK_NEAR(H::SheetImpactAmplitude(1.0f, 10.0f), H::kSheetImpactCapMm, 1e-6);
    RR_CHECK(H::SheetImpactAmplitude(0.1f, 0.0f) == 0.0f);
}

RR_TEST(SheetSurface_CratersAreDecidedPerSiteAndExposed) {
    // Each site decides from the turbidity at its own centre (the review's RV3-4): a crater is whole or not - its relief at every point it
    // reaches is the same whatever the point, and taking one site's turbidity away removes that site's craters and nothing else. Each
    // frame shows the craters averaged over its exposure (R3S-2): at 30 Hz consecutive frames share their craters (sampled at one instant
    // they shared none), and a falling turbidity fades a crater instead of cutting it off mid-life.
    // 1. Per site: the field with site 2's turbidity at 0 equals the full field less that site's own contribution.
    double worstSplit = 0.0;
    int litBySite2 = 0;
    for (int k = 0; k < 20000; ++k) {
        const H::float2 g(-400.0f + 0.37f * k, 200.0f + 0.11f * k);
        const float clock = 0.0023f * k;
        const float full = H::SheetImpacts(g, clock, 0.0f, H::float4(0.9f, 0.9f, 0.9f, 0.9f), 1u, 5u);
        const float without = H::SheetImpacts(g, clock, 0.0f, H::float4(0.9f, 0.9f, 0.0f, 0.9f), 1u, 5u);
        const float only = H::SheetImpacts(g, clock, 0.0f, H::float4(0.0f, 0.0f, 0.9f, 0.0f), 1u, 5u);
        worstSplit = std::max(worstSplit, static_cast<double>(std::fabs(full - without - only)));
        litBySite2 += std::fabs(only) > 1e-6f ? 1 : 0;
    }
    std::printf("    a site's craters apart: largest |full - without it - it alone| %.2e (%d points lit by it alone)\n", worstSplit, litBySite2);
    RR_CHECK(worstSplit < 1e-5);
    RR_CHECK(litBySite2 > 100);
    // 2. Whole or not: across sites of every turbidity from none to full (each its own, as the resolve reads it at the site's centre) the
    //    relief is smooth along a line - no step larger than the slope bound allows over 0.05 mm, where a pixel's own turbidity would cut
    //    a crater along an arc.
    auto siteTurb = [](H::float2 g) {
        const H::float2 base = H::SheetImpactBase(g);
        float t[4];
        for (int k = 0; k < 4; ++k) {
            const H::float2 c = base + H::float2(static_cast<float>(k & 1), static_cast<float>(k >> 1));
            t[k] = H::rr_unorm(H::SheetImpactSite(c, 0x51EDu)); // 0..1, a site's own
        }
        return H::float4(t[0], t[1], t[2], t[3]);
    };
    double worstStep = 0.0;
    for (int k = 0; k < 600; ++k) {
        const float clock = 0.0071f * k;
        const float y = 3.0f + 0.37f * k;
        float prev = H::SheetImpacts(H::float2(0.0f, y), clock, 0.0f, siteTurb(H::float2(0.0f, y)), 1u, 7u);
        for (int s = 1; s <= 2000; ++s) {
            const H::float2 g(0.05f * s, y);
            const float now = H::SheetImpacts(g, clock, 0.0f, siteTurb(g), 1u, 7u);
            worstStep = std::max(worstStep, static_cast<double>(std::fabs(now - prev)));
            prev = now;
        }
    }
    std::printf("    across sites of their own turbidities: largest step over 0.05 mm %.4f (the bound allows %.4f)\n", worstStep, H::kSheetImpactSlope * 0.05);
    RR_CHECK(worstStep <= H::kSheetImpactSlope * 0.05 * 1.01);
    // 3. The exposure: the frame-to-frame correlation of the craters' field at 30 Hz, one sample against the frame's average.
    auto correlation = [](unsigned samples, float frame) {
        double sab = 0.0, saa = 0.0, sbb = 0.0;
        for (int f = 0; f < 30; ++f) {
            const float t0 = 1.0f + frame * f, t1 = t0 + frame;
            for (int y = 0; y < 60; ++y)
                for (int x = 0; x < 60; ++x) {
                    const H::float2 g(0.7f * x, 0.7f * y);
                    const double a = H::SheetImpacts(g, t0, frame, H::float4(0.8f, 0.8f, 0.8f, 0.8f), samples, 3u);
                    const double b = H::SheetImpacts(g, t1, frame, H::float4(0.8f, 0.8f, 0.8f, 0.8f), samples, 3u);
                    sab += a * b;
                    saa += a * a;
                    sbb += b * b;
                }
        }
        return sab / std::sqrt(std::max(saa * sbb, 1e-30));
    };
    const float frame30 = 1.0f / 30.0f;
    const unsigned samples30 = H::SheetImpactExposureSamples(frame30);
    const double c1 = correlation(1u, frame30), cx = correlation(samples30, frame30);
    std::printf("    craters at 30 Hz: frame-to-frame correlation %.3f with one instant, %.3f with %u exposure samples\n", c1, cx, samples30);
    RR_CHECK(samples30 >= 2u);
    RR_CHECK(cx > c1 + 0.15);
    RR_CHECK_EQ(H::SheetImpactExposureSamples(1.0f / 144.0f), 1u);
    RR_CHECK_EQ(H::SheetImpactExposureSamples(1.0f / 60.0f), 1u);
    RR_CHECK_EQ(H::SheetImpactExposureSamples(1.0f / 15.0f), H::kSheetImpactExposureMax);
    // 4. Fading: as the turbidity falls through a crater's life its relief shrinks smoothly (a draw near the take fades over
    //    kSheetImpactFade), never dropping from whole to nothing between two close turbidities.
    double worstFade = 0.0;
    for (int k = 0; k < 4000; ++k) {
        const H::float2 g(-100.0f + 0.31f * k, 40.0f + 0.07f * k);
        const float clock = 0.0019f * k;
        for (float t = 0.2f; t < 0.95f; t += 0.01f) {
            const float a = H::SheetImpacts(g, clock, 0.0f, H::float4(t, t, t, t), 1u, 9u);
            const float b = H::SheetImpacts(g, clock, 0.0f, H::float4(t + 0.01f, t + 0.01f, t + 0.01f, t + 0.01f), 1u, 9u);
            worstFade = std::max(worstFade, static_cast<double>(std::fabs(b - a)));
        }
    }
    std::printf("    the largest change of a point's relief for 0.01 of turbidity: %.4f (a whole crater's relief reaches 0.64)\n", worstFade);
    RR_CHECK(worstFade < 0.3);
}

RR_TEST(SheetSurface_ContactLineBandsAreOneToTwoPixels) {
    // The contact line's bands in screen space (common/sheet_surface.hlsli SheetLineBands; the reviews' R3S-5 and RV4-5): a dark band from
    // the line inward, a bright one beyond it, each as wide as it is on screen held to 1-2 px at any resolution and zoom and as strong as the
    // share of a pixel it covers, no feather (their edges as sharp as the box they are read over), the dark one where the line is; the
    // distance hand-over round trip.
    for (float mmPerPx : {0.05f, 0.2f, 0.55f, 0.86f, 1.6f, 3.0f}) { // a door window up close at 4K ... a far windshield at 720p
        for (float hLine : {0.035f, 0.06f, 0.23f}) {                // a thin film's edge, an advancing one, a driven sheet's
            const float rim = hLine - H::kSheetEdgeMm;
            const double meniscusPx = H::SheetMeniscusMm(hLine) / mmPerPx, rimPx = H::kSheetRimReachMm / mmPerPx;
            const double share = rim > 0.02f ? 1.0 : 0.5; // (the composite draws the rim's band whole: 1; a weaker one checks the weight)
            // Integrated over a sweep of the distance with a small box: the dark band gives its meniscus's width in px of full darkness
            // (2 at the most), the bright one its width held to 1-2 px times its lens.
            double dark = 0.0, bright = 0.0, overlap = 0.0;
            const double step = 0.001;
            for (double d = -5.0; d < 10.0; d += step) {
                const H::float2 c = H::SheetLineBands(static_cast<float>(d), 0.05f, static_cast<float>(meniscusPx), static_cast<float>(rimPx),
                                                      static_cast<float>(share));
                dark += c.x * step;
                bright += c.y * step;
                overlap += std::min(c.x, c.y) * step;
                RR_CHECK(c.x >= 0.0f && c.x <= 1.0f + 1e-6f && c.y >= 0.0f && c.y <= 1.0f + 1e-6f);
                RR_CHECK(c.x + c.y <= 1.0f + 1e-5f);
            }
            const double wb = std::clamp(rimPx, static_cast<double>(H::kSheetLinePxMin), static_cast<double>(H::kSheetLinePxMax));
            if (hLine == 0.06f)
                std::printf("    %.2f mm a pixel, the water at the line %.3f mm: meniscus %.3f px, dark band %.3f px of darkness; bright %.3f px "
                            "(weight %.2f)\n", mmPerPx, hLine, meniscusPx, dark, bright, share);
            RR_CHECK_NEAR(dark, std::min(meniscusPx, 2.0), 0.01);
            RR_CHECK_NEAR(bright, wb * share, 0.01);
            RR_CHECK(overlap < 0.03);
            // No feather: read over a box of a pixel, the dark band is at its strength from half a pixel inside the line on, nothing a
            // pixel outside it.
            const float m = static_cast<float>(meniscusPx), r = static_cast<float>(rimPx), s = static_cast<float>(share);
            RR_CHECK_NEAR(H::SheetLineBands(0.5f, 1.0f, m, r, s).x, std::min(meniscusPx, 1.0), 1e-5);
            RR_CHECK_NEAR(H::SheetLineBands(-1.0f, 1.0f, m, r, s).x, 0.0, 1e-6);
            RR_CHECK_NEAR(H::SheetLineBands(-1.0f, 1.0f, m, r, s).y, 0.0, 1e-6);
            RR_CHECK_NEAR(H::SheetLineBands(static_cast<float>(4.0 + 1.0), 1.0f, m, r, s).y, 0.0, 1e-6);
            // Half a pixel off the line, half its strength.
            RR_CHECK_NEAR(H::SheetLineBands(0.0f, 1.0f, m, r, s).x, 0.5 * std::min(meniscusPx, 1.0), 1e-5);
        }
    }
    // The review's RV4-5 at 1080p and a metre (0.86 mm a pixel, 386 px of refraction per unit of slope at 50 deg of vertical field of
    // view): the receding edge of a 40 um film (rim a quarter of 0.8 of its depth) darkens under a tenth of a pixel, its advancing edge
    // under a sixth, and its rim's lens sweeps a few px of the scene (its band shows its own neighbourhood); a driven sheet's line is half a
    // pixel of darkness and a rim's band of tens of px of scene averaged.
    const float mm = 0.86f, pxPerSlope = 0.333f * 1158.0f;
    const float recede = H::kSheetEdgeMm + H::SheetRim(0.04f, 0.0f, 0.0f), advance = H::kSheetEdgeMm + H::SheetRim(0.04f, 0.0f, 1.0f);
    const float driven = H::kSheetEdgeMm + H::SheetRim(H::SheetDepthBehind(0.2f, 0.02f), 0.0f, 1.0f);
    std::printf("    at 0.86 mm a pixel: a 40 um film's edge darkens %.3f / %.3f px (receding / advancing), its rim sweeps %.1f / %.1f px of scene; a "
                "driven sheet's %.3f px, %.1f px\n", H::SheetMeniscusMm(recede) / mm, H::SheetMeniscusMm(advance) / mm,
                H::SheetRimSweepPx(recede - H::kSheetEdgeMm, pxPerSlope), H::SheetRimSweepPx(advance - H::kSheetEdgeMm, pxPerSlope),
                H::SheetMeniscusMm(driven) / mm, H::SheetRimSweepPx(driven - H::kSheetEdgeMm, pxPerSlope));
    RR_CHECK(H::SheetMeniscusMm(recede) / mm < 0.11);
    RR_CHECK(H::SheetMeniscusMm(advance) / mm < 0.17);
    RR_CHECK(H::SheetRimSweepPx(advance - H::kSheetEdgeMm, pxPerSlope) < 10.0f);
    RR_CHECK(H::SheetMeniscusMm(driven) / mm > 0.4);
    RR_CHECK(H::SheetRimSweepPx(driven - H::kSheetEdgeMm, pxPerSlope) > 40.0f);
    // The rim's depth behind a thin film's line: no deeper than the film's own cells (the review's R4S-2: a cell back along the slope stood
    // 54 um behind the edge of a 40 um film).
    RR_CHECK_NEAR(H::SheetDepthBehindAt(H::kSheetEdgeMm, 0.0053f, 0.04f), 0.04, 1e-7);
    RR_CHECK(H::SheetDepthBehind(H::kSheetEdgeMm, 0.0053f) > 0.053f);
    RR_CHECK_NEAR(H::SheetDepthBehindAt(0.1f, 0.02f, 0.25f), H::SheetDepthBehind(0.1f, 0.02f), 1e-7); // a sheet's peak leaves it as it was
    // The hand-over: the code's round trip within the range, 0.5 at the line, saturated past it.
    for (float d : {-7.5f, -2.0f, 0.0f, 0.3f, 3.0f, 7.9f}) RR_CHECK_NEAR(H::SheetLineDistance(H::SheetLineCode(d)), d, 1e-5);
    RR_CHECK_NEAR(H::SheetLineCode(0.0f), 0.5, 1e-7);
    RR_CHECK_NEAR(H::SheetLineCode(50.0f), 1.0, 1e-7);
    RR_CHECK_NEAR(H::SheetLineCode(-50.0f), 0.0, 1e-7);
    // The composite's edge softness leaves the sheet unfeathered where its code is 0.5 or more (smoothstep(0, 0.5, code) = 1).
    RR_CHECK_NEAR(H::smoothstep(0.0f, 0.5f, H::SheetLineCode(0.0f)), 1.0, 1e-6);
}

RR_TEST(SheetSurface_NoLineAcrossASheetDrainedFlat) {
    // The contact line's bands only where the water ends with a slope (common/sheet_surface.hlsli SheetLineReach): a sheet drained to
    // within micrometres of h_e over a flat stretch (sheet_uniform_130 at 5.9 s: slopes of 1e-5 - 7e-5) put the whole stretch within the
    // bands' reach through the distance's slope floor - bands 25-40 px wide. Across a stretch of such water, the bands' share of its
    // pixels; at a pass's edges (slopes 1e-3 - 0.02) the bands are untouched; between, they only thin.
    const float mmPerPx = 0.55f;
    // (the bands at full strength: a meniscus and a rim's reach over a pixel, a whole lens)
    const float menPx = 1.5f, rimPx = H::kSheetRimReachMm / mmPerPx;
    auto bandShare = [&](float slope) {
        double covered = 0.0;
        int n = 0;
        for (int k = 1; k <= 400; ++k) {           // the water over h_e, to h_e + 4 um
            const float hb = H::kSheetEdgeMm + 1e-5f * k;
            const float d = H::SheetEdgeDistance(hb, slope);
            const float dPx = H::SheetLineDistance(H::SheetLineCode(H::SheetLineReach(d, slope))) / mmPerPx;
            const H::float2 b = H::SheetLineBands(dPx, 1.0f, menPx, rimPx, 1.0f);
            covered += b.x + b.y;
            ++n;
        }
        return covered / n;
    };
    const double flat = bandShare(3e-5f), sharp = bandShare(2e-3f);
    std::printf("    bands' share of the water within 4 um of h_e: slope 3e-5 %.4f, 2e-3 %.4f\n", flat, sharp);
    RR_CHECK(flat < 1e-3);
    // Without the gate the flat stretch's distance (over the 1e-3 floor) is under 4 um / 1e-3 = 4 mm: about half of it in the bands.
    double ungated = 0.0;
    for (int k = 1; k <= 400; ++k) {
        const float d = H::SheetEdgeDistance(H::kSheetEdgeMm + 1e-5f * k, 3e-5f);
        const H::float2 b = H::SheetLineBands(H::SheetLineDistance(H::SheetLineCode(d)) / mmPerPx, 1.0f, menPx, rimPx, 1.0f);
        ungated += (b.x + b.y) / 400.0;
    }
    std::printf("    the same stretch without the gate: %.4f\n", ungated);
    RR_CHECK(ungated > 0.3);
    // A sharp edge's distance is handed over as it is; the gate is monotone between.
    for (float slope : {1e-3f, 2e-3f, 0.02f})
        for (float d : {0.0f, 0.4f, 1.7f, 6.0f}) RR_CHECK_NEAR(H::SheetLineReach(d, slope), d, 1e-6);
    float prev = 1e9f;
    for (int k = 0; k <= 100; ++k) {
        const float r = H::SheetLineReach(1.0f, 2e-4f + 1e-5f * k);
        RR_CHECK(r <= prev + 1e-6f);
        prev = r;
    }
    RR_CHECK(H::SheetLineReach(1.0f, 1e-4f) >= 999.0f);
}

RR_TEST(SheetSurface_FixStepBounds) {
    // The fix steps' bounds on what the resolve draws (common/sheet_surface.hlsli).
    // 1. The sheet stands no higher than a puddle (the review's F3): 2.26 mm at the glass's 49.5 deg; a blade's 17.4 mm band is drawn
    //    under it, a 1 mm head nearly as it is; monotone.
    const float puddle = H::SheetPuddleMm(49.5f * 3.14159265f / 180.0f);
    RR_CHECK_NEAR(puddle, 2.26, 0.01);
    RR_CHECK(H::SheetFlatten(17.41f, puddle) <= puddle);
    RR_CHECK(H::SheetFlatten(17.41f, puddle) > 0.99f * puddle);
    RR_CHECK_NEAR(H::SheetFlatten(1.0f, puddle), 0.99, 0.02);
    RR_CHECK_NEAR(H::SheetFlatten(0.1f, puddle), 0.1, 1e-5);
    float prev = 0.0f;
    int falls = 0;
    for (int k = 1; k <= 4000; ++k) { // (to 40 mm: it nears the puddle height closer than a float's step there)
        const float f = H::SheetFlatten(0.01f * k, puddle);
        falls += f < prev - 1e-6f ? 1 : 0; // (float rounding near the asymptote: a micrometre's millionth)
        prev = f;
    }
    RR_CHECK_EQ(falls, 0);
    // 2. A frame shows a wave kind by its exposure (the review's V3): whole when still, sinc(pi x) a little after, nothing from half a
    //    wavelength a frame on (it would be seen running backward), never rising again past it.
    RR_CHECK_NEAR(H::SheetWaveSteady(0.0f, 18.0f), 1.0, 1e-6);
    RR_CHECK_NEAR(H::SheetWaveSteady(0.2f * 18.0f, 18.0f), std::sin(0.2 * 3.14159265) / (0.2 * 3.14159265), 1e-4);
    float last = 1.0f;
    for (int k = 0; k <= 300; ++k) {
        const float s = H::SheetWaveSteady(0.005f * k * 18.0f, 18.0f);
        RR_CHECK(s <= last + 1e-6f);
        RR_CHECK(s >= 0.0f);
        last = s;
    }
    RR_CHECK(H::SheetWaveSteady(0.5f * 18.0f, 18.0f) == 0.0f);
    RR_CHECK(H::SheetWaveSteady(1.3f * 18.0f, 18.0f) == 0.0f);
    // 3. A thin film's ripples stay under 2 px of refraction at 1080p (the plan's 5.6; the review's F5): the steepest slope a ripple crest
    //    can have, its amplitude times its kind's bound, under 2 / (0.333 x 935) below 50 um; on the driven sheet they reach their cap.
    double worstThin = 0.0;
    for (int k = 1; k <= 50; ++k) {
        const float hb = 0.001f * k;
        worstThin = std::max(worstThin, static_cast<double>(H::SheetCrestBound(H::kSheetRippleKind, H::SheetRippleAmplitude(hb, 0.2f, 30.0f, 1.0f, 10.0f), 0.0f, 0.0f, 0.0f)));
    }
    std::printf("    steepest ripple slope on films under 50 um: %.4f (2 px: %.4f); on a 0.15 mm sheet %.4f\n", worstThin, 2.0 / (0.333 * 935.0),
                H::SheetCrestBound(H::kSheetRippleKind, H::SheetRippleAmplitude(0.15f, 0.2f, 30.0f, 0.0f, 10.0f), 0.0f, 0.0f, 0.0f));
    RR_CHECK(worstThin <= 2.0 / (0.333 * 935.0));
    RR_CHECK_NEAR(H::SheetRippleAmplitude(0.005f, 0.2f, 30.0f, 0.0f, 10.0f), H::kSheetRippleShare * 0.005, 1e-6); // a share of a 5 um film
    RR_CHECK_NEAR(H::SheetRippleAmplitude(0.15f, 0.2f, 30.0f, 0.0f, 10.0f), H::kSheetRippleCapMm, 1e-6);
    RR_CHECK(H::SheetRippleAmplitude(0.15f, 0.2f, 2.0f, 0.0f, 10.0f) == 0.0f); // still air, no roll drive: none
    RR_CHECK_NEAR(H::SheetRippleAmplitude(0.15f, 0.2f, 2.0f, 1.0f, 10.0f), H::kSheetRippleCapMm, 1e-6); // the roll waves' capillary trains
    RR_CHECK(H::SheetCrestBound(H::kSheetRippleKind, H::kSheetRippleCapMm, 0.0f, 0.0f, 0.0f) * H::kSheetCrestOverlap <=
             H::kSheetRippleCapShare * H::kSheetWaveSlopeCap * 1.02); // the driven sheet's ripples fit their share of the cap
    // 4. Roll waves on the hit's own depths (the review's V2): none at 0.04 mm, in full by 0.10 mm, times the square root of the drive.
    RR_CHECK(H::SheetRollAmplitude(0.04f, 1.0f, 10.0f) == 0.0f);
    RR_CHECK_NEAR(H::SheetRollAmplitude(0.12f, 1.0f, 10.0f), H::kSheetRollShare * 0.12, 1e-6);
    RR_CHECK_NEAR(H::SheetRollAmplitude(0.12f, 0.25f, 10.0f), H::kSheetRollShare * 0.06, 1e-6);
    RR_CHECK_NEAR(H::SheetRollAmplitude(0.6f, 1.0f, 10.0f), H::kSheetRollCapMm, 1e-6);
    RR_CHECK(H::SheetRollAmplitude(0.07f, 1.0f, 10.0f) > 0.0f);
    RR_CHECK(H::SheetRollAmplitude(0.12f, 1.0f, 2.0f) < H::SheetRollAmplitude(0.12f, 1.0f, 10.0f)); // faded at the contact line
    // 5. The rim takes the water behind the line (the review's V7; a sheet cell back, the look step): at the line, half of h_e + a
    //    cell times the slope.
    const float slope = 0.02f;
    RR_CHECK_NEAR(H::SheetDepthBehind(H::kSheetEdgeMm, slope), H::kSheetEdgeMm + H::kSheetRimBehindMm * slope, 1e-7);
    RR_CHECK_NEAR(H::SheetRim(H::SheetDepthBehind(H::kSheetEdgeMm, slope), 0.0f, 1.0f), H::kSheetRimShare * (0.03 + 4.5 * 0.02), 1e-6);
    // 6. Drawn no higher than a running rivulet's head (the look step; the review's R2V6): water up to 0.45 mm as it is, a blade's
    //    band of millimetres under kSheetDrawCapMm.
    const float cap = std::min(puddle, H::kSheetDrawCapMm);
    RR_CHECK_NEAR(H::SheetFlatten(0.45f, cap), 0.4455, 0.0005);
    RR_CHECK_NEAR(H::SheetFlatten(0.3f, cap), 0.3, 0.001);
    RR_CHECK(H::SheetFlatten(7.3f, cap) <= H::kSheetDrawCapMm);
    RR_CHECK(H::SheetFlatten(7.3f, cap) > 0.99f * H::kSheetDrawCapMm);
}

RR_TEST(SheetSurface_NoNanAtZero) {
    // Zero gradient, zero velocity, zero depth: finite everywhere.
    const float c = H::SheetContactCover(0.0f, 0.0f), d = H::SheetEdgeDistance(0.0f, 0.0f), r = H::SheetRim(0.0f, d, H::SheetAdvancing(H::float2(0.0f, 0.0f), H::float2(0.0f, 0.0f)));
    RR_CHECK(std::isfinite(c) && std::isfinite(d) && std::isfinite(r));
    RR_CHECK(c == 0.0f && r == 0.0f);
    RR_CHECK(std::isfinite(H::SheetRim(0.2f, H::SheetEdgeDistance(0.2f, 0.0f), 1.0f)));
    for (float hb : {0.0f, 0.05f, 0.2f}) {
        const float ar = H::SheetRollAmplitude(hb, 0.0f, H::SheetEdgeDistance(hb, 0.0f));
        const float as = H::SheetRippleAmplitude(hb, 0.0f, 0.0f, 0.0f, H::SheetEdgeDistance(hb, 0.0f));
        RR_CHECK(std::isfinite(ar) && std::isfinite(as));
        RR_CHECK(ar == 0.0f && as == 0.0f); // no flow, no waves
        H::SheetWaveInput w = Uniform(H::float2(0.0f, 0.0f), H::float2(0.0f, 0.0f), 0.05f, 0.01f, 0.0f, 0.0f);
        const H::SheetWaveOut o = H::SheetWaves(w);
        RR_CHECK(std::isfinite(o.height) && std::isfinite(o.rippleCap) && std::isfinite(o.rollCap));
        w.ampRoll = w.ampRipple = 0.0f;
        RR_CHECK(H::SheetWaves(w).height == 0.0f);
        w.ampRoll = 0.05f;
        w.take = 0.0f;
        RR_CHECK(H::SheetWaves(w).height == 0.0f); // no crest stands
    }
    RR_CHECK(std::isfinite(H::SheetWaveTravel(0.0f, 0.0f, 0.0f)));
    RR_CHECK(std::isfinite(H::SheetImpacts(H::float2(0.0f, 0.0f), 0.0f, 0.0f, H::float4(0.0f, 0.0f, 0.0f, 0.0f), 1u, 1u)));
    const H::float2 bands = H::SheetLineBands(0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    RR_CHECK(std::isfinite(bands.x) && std::isfinite(bands.y));
    RR_CHECK(H::SheetRoughness(0.0f, 0.0f, 0.0f) == 0.0f && H::SheetRoughOf(H::SheetLensCode(0.0f)) == 0.0f);
    RR_CHECK(std::isfinite(H::SheetRoughSpread(0.0f, 0.0f, 0.0f, 0.0f, 0.0f)));
}

RR_TEST(SheetSurface_RoughnessFollowsTheWater) {
    // The sheet's sub-texel roughness (common/sheet_surface.hlsli SheetRoughness; the review's RV4-1): what the resolved surface cannot carry,
    // from the water's own impacts, depth and flow, each at its own time scale; the composite spreads the view over 0.333 sigma f px.
    const double focal = 1158.0; // px: 50 deg of vertical field of view at 1080p (rain_lab)
    auto px = [&](double sigma) { return 0.333 * focal * sigma; };
    // 1. The impacts: the churned share (the turbidity) and the craters' amplitude - the depth, no deeper than its cap, none at the line.
    RR_CHECK(H::SheetChurnSlope(0.0f, 0.12f) == 0.0f);
    RR_CHECK(H::SheetChurnSlope(0.9f, H::SheetImpactAmplitude(0.12f, 0.0f)) == 0.0f);
    RR_CHECK_NEAR(H::SheetChurnSlope(1.0f, 0.1f), H::kSheetChurnSlope * 0.1, 1e-7);
    RR_CHECK_NEAR(H::SheetChurnSlope(0.25f, 0.1f), 0.5 * H::kSheetChurnSlope * 0.1, 1e-7); // its variance is the churned share's
    RR_CHECK(H::SheetChurnSlope(0.9f, H::SheetImpactAmplitude(0.6f, 10.0f)) == H::SheetChurnSlope(0.9f, H::SheetImpactAmplitude(0.25f, 10.0f)));
    RR_CHECK_NEAR(H::kSheetChurnSlope, 2.0 * 3.14159265358979 * H::kSheetChurnRelief / (H::kSheetChurnLengthMm * std::sqrt(2.0)), 1e-6);
    float prev = -1.0f;
    for (int k = 0; k <= 100; ++k) {
        const float s = H::SheetChurnSlope(0.01f * k, H::SheetImpactAmplitude(0.15f, 10.0f));
        RR_CHECK(s >= prev);
        prev = s;
    }
    // 2. A hit against the rain's own churn, through the turbidity's own ODE (common/sheet_deposit.hlsli SprayTurbidity) at 60 Hz on 0.13 mm
    //    of water: the splash's 300 um/s of impacts for 0.4 s over a heavy rain's 36 um/s striking the drawn sheet (60 um/s laid at speed,
    //    impact_visibility.md, 0.6 of it striking), then the rain alone.
    const float dt = 1.0f / 60.0f, amp = H::SheetImpactAmplitude(0.13f, 10.0f);
    float w = 0.0f;
    double hitLo = 1e9, hitHi = 0.0, back = -1.0, rainPx = 0.0;
    const double rainW = (36.0 * H::kSprayTurbidSeconds / H::kSprayTurbidDepthUm) / (1.0 + 36.0 * H::kSprayTurbidSeconds / H::kSprayTurbidDepthUm);
    const double rainSigma = std::sqrt(rainW) * H::kSheetChurnSlope * amp;
    for (int f = 1; f <= 240; ++f) {
        const double t = f * dt;
        const float flux = t <= 0.4 ? 336.0f : 36.0f;
        w = H::SprayTurbidity(w, flux * dt, 0.0f, dt);
        const double sigma = H::SheetChurnSlope(w, amp);
        if (t >= 0.1 && t <= 0.4) {
            hitLo = std::min(hitLo, px(sigma));
            hitHi = std::max(hitHi, px(sigma));
        }
        if (t > 0.4 && back < 0.0 && sigma < 1.1 * rainSigma) back = t - 0.4;
        rainPx = px(sigma);
    }
    std::printf("    a hit on 0.13 mm: %.1f-%.1f px of spread at pass + 0.1-0.4 s; the rain's own churn %.1f px (turbidity %.2f), back within a tenth "
                "of it %.2f s after the splash ends\n", hitLo, hitHi, rainPx, rainW, back);
    RR_CHECK(hitLo >= 4.0 && hitHi <= 8.0);   // plan 5.6: a fresh hit 4-8 px
    RR_CHECK(rainPx >= 2.0 && rainPx <= 4.0); // its driven sheet 2-4 px
    RR_CHECK(back > 0.15 && back < 0.8);      // the turbidity's e-fold 0.2 s (and the rain's churn)
    // 3. The air's short ripples: none on a thin film or under a still air, whole from 0.15 mm under 1.5 Pa, none at the contact line.
    RR_CHECK(H::SheetFlowSlope(0.06f, 2.0f, 10.0f) == 0.0f);
    RR_CHECK(H::SheetFlowSlope(0.2f, 0.1f, 10.0f) == 0.0f);
    RR_CHECK(H::SheetFlowSlope(0.2f, 2.0f, 0.0f) == 0.0f);
    RR_CHECK_NEAR(H::SheetFlowSlope(0.2f, 2.0f, 10.0f), H::kSheetFlowSlope, 1e-7);
    RR_CHECK(px(H::kSheetFlowSlope) < 2.0);
    // 4. The ripples a frame cannot show: their RMS slope where a hump's front carries them, as the frame's exposure loses it.
    RR_CHECK(H::SheetRippleFadedSlope(0.045f, 1.0f, 1.0f) == 0.0f);
    RR_CHECK_NEAR(H::SheetRippleFadedSlope(0.045f, 0.0f, 1.0f), H::kSheetRippleRmsSlope * 0.045, 1e-7);
    RR_CHECK(H::SheetRippleFadedSlope(0.045f, 0.0f, 0.0f) == 0.0f); // off the humps' fronts
    RR_CHECK_NEAR(H::kSheetRippleRmsSlope, 3.14159265358979 / (H::kSheetRippleLengthMm * std::sqrt(2.0)) * std::sqrt(0.6), 1e-4);
    // 5. Their variances add.
    RR_CHECK_NEAR(H::SheetRoughness(0.003f, 0.004f, 0.0f), 0.005, 1e-7);
}

RR_TEST(SheetSurface_RoughnessCodeAndSpread) {
    // The roughness handed to the composite in the surface's radius channel (common/sheet_surface.hlsli SheetLensCode, SheetRoughOf) and the
    // spread the composite reads the scene with (SheetRoughSpread).
    double worst = 0.0, worstHalf = 0.0;
    float prev = 0.0f;
    for (int k = 0; k <= 1000; ++k) {
        const float s = 5e-5f * k; // 0 .. 0.05
        const float code = H::SheetLensCode(s);
        RR_CHECK(code >= prev && code <= H::kSheetLensMm + H::kSheetRoughCodeMm);
        prev = code;
        worst = std::max(worst, static_cast<double>(std::fabs(H::SheetRoughOf(code) - s)));
        // through the height map's half floats (10 bits of mantissa): the code rounded to its step there
        const double stepHalf = std::ldexp(1.0, static_cast<int>(std::floor(std::log2(code))) - 10);
        const float stored = static_cast<float>(std::round(code / stepHalf) * stepHalf);
        if (s >= 0.002f) worstHalf = std::max(worstHalf, static_cast<double>(std::fabs(H::SheetRoughOf(stored) - s) / s));
    }
    std::printf("    the roughness's code round trip: worst %.2e; through a half float worst %.2f %% (sigma 0.002-0.05)\n", worst, 100.0 * worstHalf);
    RR_CHECK(worst < 1e-5);
    RR_CHECK(worstHalf < 0.05);
    RR_CHECK(H::SheetRoughOf(10.0f) == 0.0f); // a blend leaning to a drop: none
    RR_CHECK(H::SheetRoughOf(3.0f) == 0.0f);
    // A drop of 2 mm covering 78 % of a tap beside the roughest sheet still reads as a drop (the composite: the sheet's share from 6 mm of
    // radius, whole at 12).
    const float blend = 0.78f * 2.0f + 0.22f * (H::kSheetLensMm + H::kSheetRoughCodeMm);
    RR_CHECK(H::saturate((blend - 6.0f) / 6.0f) <= 0.0f);
    // The spread: none added without roughness; a variance joining the footprint's; for a film (dDev 0.333, no deviation) 1.6 x 0.333 f
    // sigma px of mip width, which a B-spline mip read blurs by 0.64 of: about the 0.333 f sigma px the slope spread refracts into.
    RR_CHECK_NEAR(H::SheetRoughSpread(3.0f, 0.0f, 1158.0f, 0.333f, 1.0f), 3.0, 1e-6);
    const float sigma = 0.0104f, w = H::SheetRoughSpread(0.0f, sigma, 1158.0f, 0.333f, 1.0f);
    std::printf("    sigma %.4f: mip width %.2f px, its B-spline read's blur %.2f px against the refracted spread's %.2f px\n", sigma, w, 0.64 * w,
                0.333 * 1158.0 * sigma);
    RR_CHECK_NEAR(0.64 * w, 0.333 * 1158.0 * sigma, 0.03 * 0.333 * 1158.0 * sigma);
    RR_CHECK_NEAR(H::SheetRoughSpread(3.0f, sigma, 1158.0f, 0.333f, 1.0f), std::hypot(3.0, static_cast<double>(w)), 1e-4);
}

RR_TEST(SheetSurface_DrawnAmplitudeGate) {
    // A wave kind that would refract under kSheetDrawnPxMin is not evaluated (common/sheet_surface.hlsli SheetDraws; the review's RV4-6).
    const float px1080 = 0.333f * 1158.0f, px2160 = 2.0f * px1080; // px per unit of slope at 50 deg of vertical field of view
    RR_CHECK(H::SheetDraws(0.0f, 0.0f));   // no screen known: everything draws
    RR_CHECK(H::SheetDraws(1e-6f, 0.0f));
    RR_CHECK(!H::SheetDraws(0.7e-3f, px1080));
    RR_CHECK(H::SheetDraws(0.8e-3f, px1080));
    RR_CHECK(H::SheetDraws(0.4e-3f, px2160)); // a finer screen draws less slope
    // The roll waves of a 42 um film (its humps a few micrometres) are skipped at 1080p; those of a driven sheet of 0.1 mm draw; a thin
    // film's craters (its depth, a slope of a few hundredths) draw.
    const float bound = H::SheetCrestBound(H::kSheetRollKind, 1.0f, 0.0f, 0.0f, 0.0f);
    const float thin = H::SheetRollAmplitude(0.042f, 1.0f, 10.0f), driven = H::SheetRollAmplitude(0.1f, 0.46f, 10.0f);
    std::printf("    roll waves at 1080p: 42 um film %.2f px, 0.1 mm sheet %.1f px; a 40 um film's craters %.1f px\n", thin * bound * px1080,
                driven * bound * px1080, H::SheetImpactAmplitude(0.04f, 10.0f) * H::kSheetImpactSlope * px1080);
    RR_CHECK(!H::SheetDraws(thin * bound, px1080));
    RR_CHECK(H::SheetDraws(driven * bound, px1080));
    RR_CHECK(H::SheetDraws(H::SheetImpactAmplitude(0.04f, 10.0f) * H::kSheetImpactSlope, px1080));
}

RR_TEST(SheetSurface_HumpsTaperAndBow) {
    // The crests as roll waves' humps (common/sheet_surface.hlsli SheetCrestClass; the review's RV4-7): along a crest each hump tapers over a
    // wavelength or more and its crest moves back along its wings (a horseshoe, the middle ahead), and as objects they are no longer long
    // bars all alike.
    const unsigned j = 6; // straight up the glass: the crests run along x
    const float amp = 0.15f, travel = 211.0f;
    // Along one crest (its phase line), each point's hump: the highest relief over the crest's wavelength along y and where it stands in it.
    std::vector<double> top, at;
    const double yBase = 400.0;
    const double crestPhase = std::floor(H::SheetRollPhase(H::float2(0.0f, static_cast<float>(yBase)), j, travel, kSalt));
    for (int k = 0; k < 6000; ++k) {
        const float x = -1500.0f + 0.5f * k;
        double best = 0.0, bestS = -1.0;
        for (int s = -160; s <= 160; ++s) { // (the crest's line wanders by up to a wavelength or two over metres)
            const H::float2 g(x, static_cast<float>(yBase + 0.25 * s));
            const double ph = H::SheetRollPhase(g, j, travel, kSalt);
            if (std::floor(ph) != crestPhase) continue;
            const double v = RollUp(g, amp, 1.0f, travel);
            if (v > best) best = v, bestS = ph - crestPhase;
        }
        top.push_back(best);
        at.push_back(bestS);
    }
    // Its humps: runs over a tenth of the crest's top; the taper of each end from a tenth to nine tenths of its hump's top, and the share of
    // its length within a tenth of its top (a bar's plateau).
    double crestTop = 0.0;
    for (double v : top) crestTop = std::max(crestTop, v);
    std::vector<double> tapers, plateaus;
    int humps = 0;
    double sHigh = 0.0, sLow = 0.0;
    int nHigh = 0, nLow = 0;
    for (size_t k = 0; k < top.size();) {
        if (top[k] < 0.1 * crestTop) { ++k; continue; }
        size_t e = k;
        double hTop = 0.0;
        while (e < top.size() && top[e] >= 0.1 * crestTop) hTop = std::max(hTop, top[e]), ++e;
        if (k > 0 && e < top.size() && e - k > 10) {
            ++humps;
            size_t i9 = k;
            while (i9 < e && top[i9] < 0.9 * hTop) ++i9;
            size_t j9 = e - 1;
            while (j9 > k && top[j9] < 0.9 * hTop) --j9;
            tapers.push_back(0.5 * static_cast<double>(i9 - k));
            tapers.push_back(0.5 * static_cast<double>(e - 1 - j9));
            plateaus.push_back(static_cast<double>(j9 >= i9 ? j9 - i9 + 1 : 0) / static_cast<double>(e - k));
            for (size_t q = k; q < e; ++q) {
                if (at[q] < 0.0) continue;
                if (top[q] >= 0.9 * hTop) sHigh += at[q], ++nHigh;
                else if (top[q] <= 0.4 * hTop) sLow += at[q], ++nLow;
            }
        }
        k = e;
    }
    std::sort(tapers.begin(), tapers.end());
    std::sort(plateaus.begin(), plateaus.end());
    const double taperMedian = tapers.empty() ? 0.0 : tapers[tapers.size() / 2];
    const double plateauMedian = plateaus.empty() ? 1.0 : plateaus[plateaus.size() / 2];
    const double backMm = (nHigh && nLow) ? (sLow / nLow - sHigh / nHigh) * H::kSheetRollLengthMm : 0.0;
    std::printf("    along a crest over 3 m: %d humps; their ends taper over a median %.1f mm, %.0f %% of a hump's length within a tenth of its top; "
                "the crest stands %.2f mm further back where the hump is under 0.4 of its top than within a tenth of it\n", humps, taperMedian,
                100.0 * plateauMedian, backMm);
    RR_CHECK(humps > 20);
    RR_CHECK(taperMedian >= 0.5 * H::kSheetRollLengthMm); // tapering ends, no round-ended bar
    RR_CHECK(plateauMedian < 0.3);
    RR_CHECK(backMm > 1.0);
    // As objects: the field's relief over 40 um in 8-connected blobs, their length and width from second moments (review4_visual's
    // dashes.py on the GPU's surface measured an aspect of 3.0-4.2 at the median for fix3b's bars).
    const int n = 1200;
    const float step = 0.5f;
    std::vector<unsigned char> mask(static_cast<size_t>(n) * n);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            mask[static_cast<size_t>(y) * n + x] = RollUp(H::float2(-300.0f + step * x, 900.0f - step * y), 0.18f, 0.85f, travel) > 0.04f ? 1 : 0;
    std::vector<int> seen(mask.size(), 0);
    std::vector<double> aspects;
    for (int y0 = 0; y0 < n; ++y0)
        for (int x0 = 0; x0 < n; ++x0) {
            if (!mask[static_cast<size_t>(y0) * n + x0] || seen[static_cast<size_t>(y0) * n + x0]) continue;
            std::vector<std::pair<int, int>> stack{{x0, y0}}, pts;
            seen[static_cast<size_t>(y0) * n + x0] = 1;
            while (!stack.empty()) {
                const auto [cx, cy] = stack.back();
                stack.pop_back();
                pts.push_back({cx, cy});
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= n || ny >= n) continue;
                        const size_t id = static_cast<size_t>(ny) * n + nx;
                        if (mask[id] && !seen[id]) seen[id] = 1, stack.push_back({nx, ny});
                    }
            }
            if (pts.size() < 80) continue; // 20 texels of 1.1 mm
            double mx = 0.0, my = 0.0;
            for (auto& p : pts) mx += p.first, my += p.second;
            mx /= pts.size();
            my /= pts.size();
            double sxx = 0.0, syy = 0.0, sxy = 0.0;
            for (auto& p : pts) {
                sxx += (p.first - mx) * (p.first - mx);
                syy += (p.second - my) * (p.second - my);
                sxy += (p.first - mx) * (p.second - my);
            }
            sxx /= pts.size();
            syy /= pts.size();
            sxy /= pts.size();
            const double tr = sxx + syy, det = sxx * syy - sxy * sxy, disc = std::sqrt(std::max(0.25 * tr * tr - det, 0.0));
            const double l1 = 0.5 * tr + disc, l2 = std::max(0.5 * tr - disc, 1e-9);
            aspects.push_back(std::sqrt(l1 / l2));
        }
    std::sort(aspects.begin(), aspects.end());
    const double aspect50 = aspects.empty() ? 0.0 : aspects[aspects.size() / 2];
    std::printf("    relief over 40 um of a uniform 0.18 mm sheet: %zu blobs, aspect p50 %.2f\n", aspects.size(), aspect50);
    RR_CHECK(aspects.size() > 100);
    RR_CHECK(aspect50 < 3.0);
}

RR_TEST(SheetSurface_SplineGradientIsExact) {
    // The resolve's depth and its gradient as the exact cubic B-spline of the sheet's cells (common/sheet_surface.hlsli SheetSplineWeights,
    // SheetSplineSlopes; shaders/splat.hlsl SheetDepthAt from four gathers): the weights are the spline's (CubicTaps' pairs), the slopes
    // its derivative, smooth across texels - where the pixels' derivatives were constant over each 2 x 2 quad and stepped between (R4S-4).
    for (int k = 0; k < 64; ++k) {
        const float f = k / 64.0f;
        const H::float4 w = H::SheetSplineWeights(f), d = H::SheetSplineSlopes(f);
        RR_CHECK_NEAR(w.x + w.y + w.z + w.w, 1.0, 1e-6);
        RR_CHECK_NEAR(d.x + d.y + d.z + d.w, 0.0, 1e-6);
        const H::Cubic c = H::CubicTaps(H::float2((5.0f + f + 0.5f) / 16.0f, 0.5f), H::float2(16.0f, 16.0f));
        RR_CHECK_NEAR(w.x + w.y, c.g0.x, 2e-6);
        RR_CHECK_NEAR(w.z + w.w, c.g1.x, 2e-6);
    }
    // The resolve's sum over a 4 x 4 block (as SheetDepthAt assembles it from its gathers) against the spline and its finite difference.
    const Grid g = RandomGrid(13, 9, 21u);
    auto depthAt = [&](double u, double v, double& gx, double& gy) {
        const double sx = u * g.w - 0.5, sy = v * g.h - 0.5;
        const int ix = static_cast<int>(std::floor(sx)), iy = static_cast<int>(std::floor(sy));
        const H::float4 wx = H::SheetSplineWeights(static_cast<float>(sx - ix)), wy = H::SheetSplineWeights(static_cast<float>(sy - iy));
        const H::float4 dx = H::SheetSplineSlopes(static_cast<float>(sx - ix)), dy = H::SheetSplineSlopes(static_cast<float>(sy - iy));
        const float wxa[4] = {wx.x, wx.y, wx.z, wx.w}, wya[4] = {wy.x, wy.y, wy.z, wy.w}, dxa[4] = {dx.x, dx.y, dx.z, dx.w}, dya[4] = {dy.x, dy.y, dy.z, dy.w};
        double h = 0.0;
        gx = gy = 0.0;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                const double t = g.At(ix - 1 + c, iy - 1 + r);
                h += wxa[c] * wya[r] * t;
                gx += dxa[c] * wya[r] * t;
                gy += wxa[c] * dya[r] * t;
            }
        return h;
    };
    double worstValue = 0.0, worstSlope = 0.0, worstJump = 0.0;
    for (int k = 0; k < 4000; ++k) {
        const double u = 0.15 + 0.7 * H::rr_unorm(H::rr_hash(5u * k + 1u)), v = 0.15 + 0.7 * H::rr_unorm(H::rr_hash(5u * k + 2u));
        double gx, gy, gx1, gy1, gx0, gy0;
        const double h = depthAt(u, v, gx, gy);
        worstValue = std::max(worstValue, std::fabs(h - g.Spline(u, v)));
        const double e = 1e-4;
        const double fdx = (g.Spline(u + e / g.w, v) - g.Spline(u - e / g.w, v)) / (2.0 * e); // per texel
        const double fdy = (g.Spline(u, v + e / g.h) - g.Spline(u, v - e / g.h)) / (2.0 * e);
        worstSlope = std::max({worstSlope, std::fabs(gx - fdx), std::fabs(gy - fdy)});
        // across a sixty-fourth of a texel the gradient barely moves: no step anywhere
        depthAt(u + 1.0 / (64.0 * g.w), v, gx1, gy1);
        depthAt(u, v, gx0, gy0);
        worstJump = std::max(worstJump, std::hypot(gx1 - gx0, gy1 - gy0));
    }
    std::printf("    spline from the gathers' sum: worst value %.2e, worst slope against differences %.2e, largest change over 1/64 texel %.4f\n",
                worstValue, worstSlope, worstJump);
    RR_CHECK(worstValue < 2e-6);
    RR_CHECK(worstSlope < 1e-4);
    RR_CHECK(worstJump < 0.05); // values 0..0.3 a texel: a quad step would jump by the slope's own size
}

RR_TEST(SheetSurface_LineBandsAlongTheNormal) {
    // The contact line's bands measured along its normal on screen (shaders/composite.hlsl: px per mm along the code's gradient through the
    // inverse of the glass-to-screen Jacobian; the review's R4S-6): on a pane seen at 60 deg the isotropic footprint put a 1 px band at
    // 0.71 px and a 2 px band at 2.8 px across a line whose normal runs along the foreshortened axis. A replica of the composite's
    // arithmetic for a glass footprint fp0 m a pixel, foreshortened by 1 / cos theta along x.
    for (double deg : {0.0, 45.0, 60.0}) {
        const double cosT = std::cos(deg * 3.14159265358979 / 180.0), fp0 = 0.86e-3;
        // dgdx, dgdy: glass metres per screen pixel along x and y (the composite's), and its glassToPx (the inverse)
        const double ax = fp0 / cosT, ay = 0.0, bx = 0.0, by = fp0;
        const double det = ax * by - bx * ay;
        const double footprint = std::sqrt(std::fabs(det));
        auto pxPerMm = [&](double nx, double ny) { // |glassToPx n| / 1000
            const double px = (by * nx - bx * ny) / det, py = (-ay * nx + ax * ny) / det;
            return 1e-3 * std::hypot(px, py);
        };
        const double along = H::kSheetRimReachMm * pxPerMm(1.0, 0.0), across = H::kSheetRimReachMm * pxPerMm(0.0, 1.0);
        const double isotropic = H::kSheetRimReachMm / (1000.0 * footprint);
        std::printf("    %2.0f deg: the rim's 1.5 mm is %.2f px across the foreshortened axis, %.2f px along the other; the isotropic footprint "
                    "gave %.2f px for both\n", deg, along, across, isotropic);
        RR_CHECK_NEAR(along, H::kSheetRimReachMm * 1e-3 * cosT / fp0, 1e-9);
        RR_CHECK_NEAR(across, H::kSheetRimReachMm * 1e-3 / fp0, 1e-9);
        if (deg >= 60.0) RR_CHECK(isotropic / along > 1.4); // the error the review measured
    }
}
