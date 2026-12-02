// The spray's hit on the water sheet (plan section 6): the pattern, the sweep, the slaps and the turbidity of
// shaders/common/sheet_deposit.hlsli (the same code the sheet's events pass runs), and the host's routing (sim::SprayOnGlass,
// sim::PlaceSlap).
#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "common/sheet_deposit.hlsli"
#include "simulation/spray_model.h"

using namespace rr;
using namespace rr::sim;
namespace H = rr::hlsl;

namespace {

// The lab's windshield: 2.3 x 1.05 m, 512 x 256 cells (4.49 x 4.10 mm).
constexpr double kW = 2.3, kH = 1.05;
constexpr int kNx = 512, kNy = 256;

H::float2 CellCentre(int x, int y) {
    return H::float2(static_cast<float>(((x + 0.5) / kNx - 0.5) * kW), static_cast<float>((1.0 - (y + 0.5) / kNy) * kH));
}

// The pattern S at a cell, as the events pass lays it (shaders/sheet.hlsl DepositAt), near side on the left.
double Pattern(int x, int y, H::float2 dir, unsigned seed, float front, float frontPrev, bool side = true) {
    const double fromNear = (x + 0.5) / kNx;
    const double s = side ? H::SpraySide(static_cast<float>(fromNear)) * H::SpraySweep(static_cast<float>(fromNear * kW), front, frontPrev) : 1.0;
    return s * H::SprayUneven(CellCentre(x, y), dir, seed);
}

double MeanPattern(H::float2 dir, unsigned seed, float front, float frontPrev, bool side, int x0 = 0, int x1 = kNx) {
    double sum = 0.0;
    for (int y = 0; y < kNy; ++y)
        for (int x = x0; x < x1; ++x) sum += Pattern(x, y, dir, seed, front, frontPrev, side);
    return sum / (static_cast<double>(kNy) * (x1 - x0));
}

} // namespace

RR_TEST(SheetDeposit_PatternHasMeanOne) {
    // Once the sweep has crossed the glass the pattern's mean is 1: the glass gets F A dt. The side factor is normalised exactly;
    // the unevenness has mean 1 by its symmetry, so a pass's mean is 1 up to the pattern's own sample (some 600 patches).
    const H::float2 dirs[3] = {H::float2(0.0f, 1.0f), H::normalize(H::float2(6.7f, 14.6f)), H::float2(1.0f, 0.0f)};
    double sumAll = 0.0, worst = 0.0;
    int n = 0;
    for (unsigned seed = 1; seed <= 8; ++seed)
        for (const H::float2& d : dirs) {
            const double m = MeanPattern(d, seed * 7919u, H::kSprayNoSweep, H::kSprayNoSweep, true);
            worst = std::max(worst, std::fabs(m - 1.0));
            sumAll += m;
            ++n;
        }
    std::printf("    pattern mean over the glass: worst |m - 1| %.4f over %d passes, all %.4f\n", worst, n, sumAll / n);
    RR_CHECK(worst < 0.08);
    RR_CHECK_NEAR(sumAll / n, 1.0, 0.02);
    // No side (the spray from ahead): no side factor, no sweep.
    RR_CHECK_NEAR(MeanPattern(dirs[0], 99u, H::kSprayNoSweep, H::kSprayNoSweep, false), 1.0, 0.08);
    // Mid-sweep nothing has arrived beyond the front; behind it the full pattern.
    double beyond = 0.0, behind = 0.0;
    for (int x = 0; x < kNx; ++x) {
        const double at = (x + 0.5) / kNx * kW;
        if (at > 0.8 + 1e-3) beyond = std::max(beyond, Pattern(x, 10, dirs[1], 5u, 0.8f, 0.69f));
        if (at < 0.69 - H::kSpraySweepEdge - 1e-3)
            behind = std::max(behind, std::fabs(Pattern(x, 10, dirs[1], 5u, 0.8f, 0.69f) - Pattern(x, 10, dirs[1], 5u, H::kSprayNoSweep, H::kSprayNoSweep)));
    }
    RR_CHECK_NEAR(beyond, 0.0, 1e-9);
    RR_CHECK_NEAR(behind, 0.0, 1e-5); // the frame mean in float: 1 to rounding
    std::printf("    mid-sweep (front 0.69 -> 0.80 m): mean %.4f of the full pattern's\n", MeanPattern(dirs[1], 5u, 0.8f, 0.69f, true));
}

RR_TEST(SheetDeposit_NearSideTakesMoreInStreaks) {
    const H::float2 dir = H::normalize(H::float2(6.7f, 14.6f));
    // Near half against far half: the side factor alone gives (1 + 0.675) / (0.675 + 0.35) = 1.634.
    const double nearHalf = MeanPattern(dir, 31u, H::kSprayNoSweep, H::kSprayNoSweep, true, 0, kNx / 2);
    const double farHalf = MeanPattern(dir, 31u, H::kSprayNoSweep, H::kSprayNoSweep, true, kNx / 2, kNx);
    std::printf("    near half %.3f, far half %.3f of the mean (x%.3f)\n", nearHalf, farHalf, nearHalf / farHalf);
    RR_CHECK_RANGE(nearHalf / farHalf, 1.45, 1.85);
    RR_CHECK_NEAR(H::SpraySide(0.0f), 1.0 / 0.675, 1e-5);
    RR_CHECK_NEAR(H::SpraySide(1.0f), 0.35 / 0.675, 1e-5);
    // Streaks: the unevenness changes 2.5 times faster across the spray's way than along it.
    const H::float2 perp(-dir.y, dir.x);
    double dAlong = 0.0, dAcross = 0.0;
    int n = 0;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 400; ++x) {
            const H::float2 g(static_cast<float>(-1.0 + 0.005 * x), static_cast<float>(0.02 + 0.005 * y));
            const float u0 = H::SprayUneven(g, dir, 31u);
            dAlong += std::fabs(H::SprayUneven(g + dir * 0.005f, dir, 31u) - u0);
            dAcross += std::fabs(H::SprayUneven(g + perp * 0.005f, dir, 31u) - u0);
            ++n;
        }
    std::printf("    mean |change| over 5 mm: along %.4f, across %.4f (x%.2f)\n", dAlong / n, dAcross / n, dAcross / dAlong);
    RR_CHECK_RANGE(dAcross / dAlong, 1.8, 3.2);
    // Its range: 0.3 .. 1.7.
    double lo = 9.0, hi = 0.0;
    for (int k = 0; k < 20000; ++k) {
        const float v = H::SprayUneven(H::float2(0.0137f * k, 0.3f + 0.0071f * (k % 97)), dir, 77u);
        lo = std::min(lo, static_cast<double>(v));
        hi = std::max(hi, static_cast<double>(v));
    }
    RR_CHECK(lo >= 0.3 - 1e-6 && hi <= 1.7 + 1e-6);
    RR_CHECK(hi - lo > 1.2);
    // One pattern per pass: another seed lays other streaks.
    double diff = 0.0;
    for (int x = 0; x < kNx; x += 4) diff += std::fabs(H::SprayUneven(CellCentre(x, 100), dir, 31u) - H::SprayUneven(CellCentre(x, 100), dir, 32u));
    RR_CHECK(diff / (kNx / 4) > 0.1);
}

RR_TEST(SheetDeposit_SweepCrossesFromTheNearEdge) {
    // The closed form against the mean over many fronts between.
    double worst = 0.0;
    for (int k = 0; k < 200; ++k) {
        const float x = 0.01f * k, f0 = 0.3f + 0.004f * k, f1 = f0 + 0.11f;
        double m = 0.0;
        const int n = 4000;
        for (int j = 0; j < n; ++j) m += H::smoothstep(0.0f, H::kSpraySweepEdge, f0 + (f1 - f0) * (j + 0.5f) / n - x);
        worst = std::max(worst, std::fabs(m / n - H::SpraySweep(x, f1, f0)));
    }
    RR_CHECK(worst < 2e-4);
    // A frame rate's own sweep: a pass whose flux is steady lays the same profile across the glass at any rate. Splash at 6.7 m/s,
    // 0.6 s, frames of whole milliseconds; the profile (uneven 1) against a 1000 fps reference.
    auto profile = [](int frameMs) {
        std::vector<double> laid(kNx, 0.0);
        const double v = 6.7, dt = frameMs * 1e-3;
        double front = 0.0;
        for (int k = 0; k < 600 / frameMs; ++k) {
            const double prev = front;
            front += v * dt;
            for (int x = 0; x < kNx; ++x) {
                const double fromNear = (x + 0.5) / kNx;
                laid[x] += dt * H::SpraySide(static_cast<float>(fromNear)) *
                           H::SpraySweep(static_cast<float>(fromNear * kW), static_cast<float>(front), static_cast<float>(prev));
            }
        }
        return laid;
    };
    const std::vector<double> ref = profile(1);
    double total = 0.0;
    for (double l : ref) total += l / kNx;
    // The front crosses 2.3 m in 0.35 s: the glass gets that time's water where it has arrived (its near side first, where the side
    // factor is high: some 0.58 of it), all of it afterwards: about 0.6 - 0.35 x 0.42 = 0.45 s.
    std::printf("    a steady flux over 0.6 s from the onset lays %.4f s of it on the glass (the sweep's share)\n", total);
    RR_CHECK_RANGE(total, 0.40, 0.48);
    for (int frameMs : {75, 60, 30, 15, 6}) { // frames that divide the 0.6 s (13 to 167 fps)
        const std::vector<double> p = profile(frameMs);
        double dev = 0.0;
        for (int x = 0; x < kNx; ++x) dev = std::max(dev, std::fabs(p[x] - ref[x]) / total);
        std::printf("    %2d ms frames: the profile off the 1 ms one by at most %.3f %% of its mean\n", frameMs, 100.0 * dev);
        RR_CHECK(dev < 0.01);
    }
    // While the front crosses the near edge takes more: 0.1 s in, nothing beyond the front.
    const float f1 = 0.67f, f0 = 0.67f - 0.11f;
    RR_CHECK_NEAR(H::SpraySweep(f1 + 0.01f, f1, f0), 0.0, 1e-9);
    RR_CHECK_NEAR(H::SpraySweep(0.0f, f1, f0), 1.0, 1e-6);
}

RR_TEST(SheetDeposit_SlapHoldsItsVolume) {
    const double cell = 0.5 * (kW / kNx + kH / kNy);
    const Vec2 splashWay{6.7, 14.6};
    int placed = 0;
    for (int k = 0; k < 24; ++k) {
        SprayWaterSlap s;
        s.volumeMl = 5.0 + 10.0 * (k % 6) / 5.0;
        s.axle = k % 5;
        s.passId = -1 - k;
        s.seed = PassSeed(s.passId, 11.375 + k);
        const int side = k % 2 ? 1 : -1;
        const SlapOnGlass g = PlaceSlap(s, kW, kH, side, splashWay, cell);
        RR_CHECK(g.depthMm > 0.0);
        // 0.30-0.50 m long, 1.5-2 times as long as wide, along the splash's way.
        RR_CHECK_RANGE(2.0 * g.along, 0.30, 0.50);
        RR_CHECK_RANGE(g.along / g.across, 1.5, 2.0);
        RR_CHECK_NEAR(Dot(g.dir, Normalize(splashWay)), 1.0, 1e-9);
        // The upper half of the near half (side -1: the left, x < 0).
        RR_CHECK(g.centre.x * side > 0.0);
        RR_CHECK(g.centre.y >= 0.5 * kH);
        // Its depth inside: 0.05-0.20 mm.
        RR_CHECK_RANGE(g.depthMm, 0.05, 0.20);
        // Laid on the sheet's cells (as the events pass lays it), it holds its volume.
        double ml = 0.0, centreShape = 0.0, rimShape = 0.0;
        const H::float2 c(static_cast<float>(g.centre.x), static_cast<float>(g.centre.y)), d(static_cast<float>(g.dir.x), static_cast<float>(g.dir.y));
        for (int y = 0; y < kNy; ++y)
            for (int x = 0; x < kNx; ++x)
                ml += g.depthMm * H::SpraySlapShape(CellCentre(x, y), c, d, static_cast<float>(g.along), static_cast<float>(g.across), g.seed,
                                                    static_cast<float>(cell));
        ml *= (kW / kNx) * (kH / kNy) * 1e3; // mm x m^2 = 1e-3 m^3 = 1e3 mL
        RR_CHECK_NEAR(ml, s.volumeMl, 0.03 * s.volumeMl);
        centreShape = H::SpraySlapShape(c, c, d, static_cast<float>(g.along), static_cast<float>(g.across), g.seed, static_cast<float>(cell));
        // The rim: the deepest point on a ray from the centre across its way, just inside the torn edge.
        const H::float2 perp(-d.y, d.x);
        for (float q = 0.0f; q < 1.1f; q += 0.002f)
            rimShape = std::max(rimShape, static_cast<double>(H::SpraySlapShape(c + perp * (static_cast<float>(g.across) * q), c, d, static_cast<float>(g.along),
                                                                                static_cast<float>(g.across), g.seed, static_cast<float>(cell))));
        RR_CHECK_NEAR(centreShape, 1.0, 1e-6);
        RR_CHECK_NEAR(rimShape, 1.6, 0.02);
        if (k < 3)
            std::printf("    slap %.1f mL: %.2f x %.2f m at (%+.2f, %.2f), %.3f mm inside, %.3f mL laid on the cells\n", s.volumeMl, 2.0 * g.along,
                        2.0 * g.across, g.centre.x, g.centre.y, g.depthMm, ml);
        ++placed;
        // The same slap twice is placed the same; another axle elsewhere.
        const SlapOnGlass again = PlaceSlap(s, kW, kH, side, splashWay, cell);
        RR_CHECK(again.centre.x == g.centre.x && again.centre.y == g.centre.y && again.depthMm == g.depthMm && again.seed == g.seed);
        SprayWaterSlap other = s;
        other.axle = s.axle + 1;
        const SlapOnGlass o = PlaceSlap(other, kW, kH, side, splashWay, cell);
        RR_CHECK(o.centre.x != g.centre.x || o.centre.y != g.centre.y || o.along != g.along);
    }
    RR_CHECK_EQ(placed, 24);
    // The torn edge: the radius across the ellipse varies around it, by a few percent.
    SprayWaterSlap s;
    s.volumeMl = 10.0;
    s.seed = 12345u;
    const SlapOnGlass g = PlaceSlap(s, kW, kH, -1, splashWay, 0.001);
    const H::float2 c(static_cast<float>(g.centre.x), static_cast<float>(g.centre.y)), d(static_cast<float>(g.dir.x), static_cast<float>(g.dir.y));
    std::vector<double> radius;
    for (int a = 0; a < 90; ++a) {
        const double th = 6.283185307 * a / 90.0;
        const double ca = std::cos(th), sa = std::sin(th);
        double r = 0.0;
        for (double q = 0.8; q < 1.1; q += 0.0005) {
            const H::float2 p = c + d * static_cast<float>(ca * g.along * q) + H::float2(-d.y, d.x) * static_cast<float>(sa * g.across * q);
            if (H::SpraySlapShape(p, c, d, static_cast<float>(g.along), static_cast<float>(g.across), g.seed, 0.001f) > 0.5f) r = q;
        }
        radius.push_back(r);
    }
    double mean = 0.0, var = 0.0;
    for (double r : radius) mean += r / radius.size();
    for (double r : radius) var += (r - mean) * (r - mean) / radius.size();
    std::printf("    torn edge: radius %.3f +- %.3f of the ellipse's\n", mean, std::sqrt(var));
    RR_CHECK_NEAR(mean, 1.0, 0.03);
    RR_CHECK_RANGE(std::sqrt(var), 0.005, 0.06);
    // No side, no slap.
    RR_CHECK_NEAR(PlaceSlap(s, kW, kH, 0, splashWay, cell).depthMm, 0.0, 1e-12);
}

RR_TEST(SheetDeposit_RoutesMistAndSplashIntoOneFlux) {
    SprayAtCab s;
    s.mistLwc = 1.0;
    s.splashLwc = 0.5;
    // A windshield facing -z (forward), u right, v up; the water streaming back at the cab.
    const Vec3 n{0.0, 0.0, -1.0}, u{1.0, 0.0, 0.0}, v{0.0, 1.0, 0.0};
    const Vec3 mist{1.5, 0.3, 33.0}, splash{6.7, 1.0, 40.0};
    const SprayOnPane g1 = SprayOnGlass(s, mist, splash, n, u, v, 0.0, 1.0);
    // The mist collected kMistCollection of it, every splash drop: um/s = g/m^3 x m/s.
    RR_CHECK_NEAR(g1.mistUmPerSecond, kMistCollection * 1.0 * 33.0, 1e-9);
    RR_CHECK_NEAR(g1.splashUmPerSecond, 0.5 * 40.0, 1e-9);
    RR_CHECK_NEAR(g1.fluxUmPerSecond, 0.2 * 33.0 + 20.0, 1e-9);
    // The dose gain multiplies the flux.
    const SprayOnPane gG = SprayOnGlass(s, mist, splash, n, u, v, 0.0);
    RR_CHECK_NEAR(gG.fluxUmPerSecond, kSprayDoseGain * g1.fluxUmPerSecond, 1e-9 * gG.fluxUmPerSecond);
    // The way along the glass and the lateral sweep: flux-weighted.
    const double wm = 6.6 / 26.6, ws = 20.0 / 26.6;
    RR_CHECK_NEAR(g1.way.x, wm * 1.5 + ws * 6.7, 1e-9);
    RR_CHECK_NEAR(g1.way.y, wm * 0.3 + ws * 1.0, 1e-9);
    RR_CHECK_NEAR(g1.sweepSpeed, wm * 1.5 + ws * 6.7, 1e-9);
    RR_CHECK_NEAR(g1.splashWay.x, 6.7, 1e-12);
    // Its momentum: rho_w F v_t.
    RR_CHECK_NEAR(g1.shear.x, 998.0 * 1e-6 * (6.6 * 1.5 + 20.0 * 6.7), 1e-9);
    RR_CHECK_NEAR(g1.shear.y, 998.0 * 1e-6 * (6.6 * 0.3 + 20.0 * 1.0), 1e-9);
    // The plan's example: 100 um/s at 6.7 m/s along the glass, 0.67 Pa.
    SprayAtCab only;
    only.splashLwc = 100.0 / 40.0;
    const SprayOnPane ex = SprayOnGlass(only, mist, Vec3{6.7, 0.0, 40.0}, n, u, v, 0.0, 1.0);
    RR_CHECK_NEAR(ex.fluxUmPerSecond, 100.0, 1e-9);
    RR_CHECK_NEAR(Length(ex.shear), 0.6687, 1e-4);
    // Capped at 3 Pa, in its direction.
    const SprayOnPane big = SprayOnGlass(s, mist, splash, n, u, v, 0.0, 100.0);
    RR_CHECK_NEAR(Length(big.shear), H::kSheetSprayShearCap, 1e-6);
    RR_CHECK_NEAR(Dot(Normalize(big.shear), Normalize(g1.shear)), 1.0, 1e-9);
    // A pane facing away gets only the gusts' share; none at all without them.
    const SprayOnPane away = SprayOnGlass(s, mist, splash, Vec3{0.0, 0.0, 1.0}, u, v, 0.0, 1.0);
    RR_CHECK_NEAR(away.fluxUmPerSecond, 0.0, 1e-12);
    RR_CHECK_NEAR(Length(away.shear), 0.0, 1e-12);
    const SprayOnPane gusty = SprayOnGlass(s, mist, splash, Vec3{0.0, 0.0, 1.0}, u, v, 2.0, 1.0);
    RR_CHECK_NEAR(gusty.fluxUmPerSecond, 0.2 * 1.0 * 2.0 + 0.5 * 2.0, 1e-9);
    // Nothing in the air, nothing laid.
    RR_CHECK_NEAR(SprayOnGlass(SprayAtCab{}, mist, splash, n, u, v, 2.0).fluxUmPerSecond, 0.0, 1e-12);
    std::printf("    flux %.1f um/s at G = 1 (mist %.1f, splash %.1f), shear %.3f Pa, sweep %.2f m/s\n", g1.fluxUmPerSecond, g1.mistUmPerSecond,
                g1.splashUmPerSecond, Length(g1.shear), g1.sweepSpeed);
}

RR_TEST(SheetDeposit_TurbidityDoesNotDependOnTheFrameRate) {
    // The turbidity is the air impacts entrain (the review's RV3-3): the splash's flux, the slaps and the drops that join churn the
    // water, the mist does not (its share of the flux is not an impact: CSSheetEvents passes the splash's part alone). Steady under an
    // impact flux F (um/s): x / (1 + x), x = F tau / h (tau 0.2 s, h 20 um) - 2/3 at 200 um/s, 1/3 at 50 - at every frame rate.
    const double tau = H::kSprayTurbidSeconds, h = H::kSprayTurbidDepthUm;
    for (double fps : {15.0, 60.0, 144.0}) {
        const float dt = static_cast<float>(1.0 / fps);
        float w = 0.0f, w50 = 0.0f;
        for (int k = 0; k < static_cast<int>(3.0 * fps); ++k) {
            w = H::SprayTurbidity(w, 200.0f * dt, 0.0f, dt);
            w50 = H::SprayTurbidity(w50, 50.0f * dt, 0.0f, dt);
        }
        RR_CHECK_NEAR(w, 200.0 * tau / h / (1.0 + 200.0 * tau / h), 1e-4);
        RR_CHECK_NEAR(w50, 50.0 * tau / h / (1.0 + 50.0 * tau / h), 1e-4);
    }
    // After 0.6 s of a splash of 100 um/s from clear water, the exact solution at every rate (it is exact over each frame).
    for (double fps : {15.0, 60.0, 150.0}) {
        float w = 0.0f;
        const int frames = static_cast<int>(std::lround(0.6 * fps));
        for (int k = 0; k < frames; ++k) w = H::SprayTurbidity(w, static_cast<float>(100.0 / fps), 0.0f, static_cast<float>(1.0 / fps));
        const double rate = 100.0 / h + 1.0 / tau, steady = 100.0 / h / rate;
        RR_CHECK_NEAR(w, steady * (1.0 - std::exp(-rate * frames / fps)), 1e-4);
    }
    // A drop joining: the depth it adds churns 1 - exp(-d / h) of the clear surface at once (a 1.2 uL drop on one 4.49 x 4.10 mm cell,
    // 65 um: 96 %), less what leaves within the frame - nearly the same at 15 and at 144 Hz.
    const float drop = 1.2f / (4.49f * 4.10f) * 1000.0f; // um
    const float w144 = H::SprayTurbidity(0.0f, drop, 0.0f, 1.0f / 144.0f), w15 = H::SprayTurbidity(0.0f, drop, 0.0f, 1.0f / 15.0f);
    std::printf("    a 1.2 uL drop on a cell (%.1f um): turbidity %.3f at 144 Hz, %.3f at 15 Hz; steady at 200 um/s %.3f\n", drop, w144, w15,
                200.0 * tau / h / (1.0 + 200.0 * tau / h));
    RR_CHECK_RANGE(w144, 0.93, 1.0 - std::exp(-drop / h) + 1e-6);
    RR_CHECK_RANGE(w15, 0.85, w144);
    // Without an impact it clears over 0.2 s, at any rate (from 0.9: 0.9 e^(-t / 0.2 s)); a slap adds 0.6.
    for (double fps : {15.0, 60.0, 144.0}) {
        float w = 0.9f;
        const int frames = static_cast<int>(std::lround(0.3 * fps));
        for (int k = 0; k < frames; ++k) w = H::SprayTurbidity(w, 0.0f, 0.0f, static_cast<float>(1.0 / fps));
        RR_CHECK_NEAR(w, 0.9 * std::exp(-frames / fps / tau), 1e-4);
    }
    RR_CHECK_NEAR(H::SprayTurbidity(0.5f, 0.0f, 0.0f, 0.2f), 0.5 * std::exp(-1.0), 1e-6);
    RR_CHECK_NEAR(H::SprayTurbidity(0.0f, 0.0f, 1.0f, 1.0f / 60.0f), 0.6, 1e-6);
    RR_CHECK_NEAR(H::SprayTurbidity(0.9f, 0.0f, 1.0f, 1.0f / 60.0f), 1.0, 1e-6);
}
