#include "test_framework.h"

#include "simulation/rain_model.h"
#include "utils/random.h"
#include "utils/vec.h"

using namespace rr;
using namespace rr::sim;

namespace {
// Windshield raked back by `rakeDeg` from vertical: outward normal points forward (-Z) and slightly up.
ImpactInputs GlassInputs(double rakeDeg, Vec3 air, double rate) {
    const double t = rakeDeg * kPi / 180.0;
    ImpactInputs in;
    in.rainRateMmH = rate;
    in.windAndVehicleAir = air;
    in.glassNormal = {0, std::sin(t), -std::cos(t)};
    in.glassTangentU = {1, 0, 0};
    in.glassTangentV = {0, std::cos(t), std::sin(t)};
    return in;
}
} // namespace

RR_TEST(Rain_IntensityAnchorsAndInverse) {
    RR_CHECK_NEAR(RainRateFromIntensity(0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(RainRateFromIntensity(0.10), 0.5, 1e-9);
    RR_CHECK_NEAR(RainRateFromIntensity(0.30), 2.5, 1e-9);
    RR_CHECK_NEAR(RainRateFromIntensity(0.50), 7.5, 1e-9);
    RR_CHECK_NEAR(RainRateFromIntensity(0.75), 20.0, 1e-9);
    RR_CHECK_NEAR(RainRateFromIntensity(1.00), 60.0, 1e-9);
    double prev = -1.0;
    for (int i = 0; i <= 100; ++i) {
        const double x = i / 100.0;
        const double r = RainRateFromIntensity(x);
        RR_CHECK(r >= prev); // monotonic
        prev = r;
        RR_CHECK_NEAR(IntensityFromRainRate(r), x, 1e-9);
    }
}

RR_TEST(Rain_TerminalVelocityMatchesGunnKinzer) {
    // Gunn & Kinzer (1949) measurements: 1 mm 4.03 m/s, 2 mm 6.49 m/s, 3 mm 8.06 m/s, 5 mm 9.09 m/s.
    RR_CHECK_NEAR(TerminalVelocity(1.0), 4.03, 0.15);
    RR_CHECK_NEAR(TerminalVelocity(2.0), 6.49, 0.15);
    RR_CHECK_NEAR(TerminalVelocity(3.0), 8.06, 0.15);
    RR_CHECK_NEAR(TerminalVelocity(5.0), 9.09, 0.15);
    RR_CHECK_NEAR(TerminalVelocity(0.0), 0.0, 1e-12); // clamped, never negative
}

RR_TEST(Rain_MarshallPalmerConcentration) {
    const auto dsd = MarshallPalmer(1.0);
    RR_CHECK_NEAR(dsd.lambda, 4.1, 1e-12);
    RR_CHECK_NEAR(ConcentrationBetween(dsd, 0.0, 100.0), dsd.n0 / dsd.lambda, 1e-6);
    const auto heavy = MarshallPalmer(20.0);
    RR_CHECK(heavy.lambda < dsd.lambda); // heavier rain -> bigger drops
    RR_CHECK(ConcentrationBetween(heavy, 2.0, 6.0) > ConcentrationBetween(dsd, 2.0, 6.0));
}

RR_TEST(Rain_SampleDiameterMatchesTruncatedMean) {
    const auto dsd = MarshallPalmer(7.5);
    Pcg32 rng(1337);
    const double d0 = 0.7, d1 = 6.0;
    double sum = 0.0;
    const int n = 200000;
    for (int i = 0; i < n; ++i) {
        const double d = SampleDiameter(dsd, rng.NextDouble01(), d0, d1);
        RR_CHECK(d >= d0 && d <= d1);
        sum += d;
    }
    // Analytic mean of the truncated exponential.
    const double l = dsd.lambda;
    const double num = (d0 + 1.0 / l) * std::exp(-l * d0) - (d1 + 1.0 / l) * std::exp(-l * d1);
    const double den = std::exp(-l * d0) - std::exp(-l * d1);
    RR_CHECK_NEAR(sum / n, num / den, 0.01);
}

RR_TEST(Rain_SplashThreshold) {
    // A 2 mm drop grazing a near-vertical windshield at rest (normal speed ~1.3 m/s) deposits intact...
    RR_CHECK(SplashParameter(2.0, 1.3) < kSplashThresholdK);
    // ...but at highway speed (normal speed ~24 m/s) it splashes.
    RR_CHECK(SplashParameter(2.0, 24.0) > kSplashThresholdK);
    RR_CHECK(SplashParameter(2.0, 3.0) > kSplashThresholdK);
}

RR_TEST(Rain_ImpactFluxGrowsWithSpeedAndVanishesReversing) {
    const double rate = 7.5;
    const auto rest = ComputeImpactStats(GlassInputs(15.0, {0, 0, 0}, rate));
    const auto slow = ComputeImpactStats(GlassInputs(15.0, {0, 0, 20.0 / 3.6}, rate));
    const auto highway = ComputeImpactStats(GlassInputs(15.0, {0, 0, 90.0 / 3.6}, rate));
    RR_CHECK(rest.particleRate > 0.0);
    RR_CHECK(slow.particleRate > rest.particleRate);
    RR_CHECK(highway.particleRate > slow.particleRate);
    // Vertical rain on a 15 deg raked glass vs 25 m/s headwind: ~ (25 cos15 + vt sin15) / (vt sin15) > 10x
    RR_CHECK(highway.particleRate / rest.particleRate > 10.0);
    RR_CHECK(highway.meanNormalSpeed > 20.0);
    // At rest the drops slide in from above: tangential impact velocity points down the glass.
    RR_CHECK(rest.meanTangentialVelocity.y < 0.0);
    // At speed the relative air pushes the impact up the glass (+v).
    RR_CHECK(highway.meanTangentialVelocity.y > 0.0);
    // Reversing at 30 km/h: rain hits the back of the cab; the windshield, in the cab's wake, gets only the drops the wake
    // catches (about a fifth of the rain at rest).
    const auto reverse = ComputeImpactStats(GlassInputs(15.0, {0, 0, -30.0 / 3.6}, rate));
    RR_CHECK(reverse.particleRate < rest.particleRate * 0.3);
    RR_CHECK(reverse.particleRate < slow.particleRate * 0.2);
}

RR_TEST(Rain_TurbulenceWetsShelteredGlassAndFadesAtSpeed) {
    // Positive part of a Gaussian: exact limits.
    RR_CHECK_NEAR(PositivePartMoments(2.0, 0.0).m1, 2.0, 1e-12);
    RR_CHECK_NEAR(PositivePartMoments(-2.0, 0.0).m1, 0.0, 1e-12);
    RR_CHECK_NEAR(PositivePartMoments(0.0, 1.0).m1, 1.0 / std::sqrt(kTwoPi), 1e-9);
    RR_CHECK_NEAR(PositivePartMoments(0.0, 1.0).m2, 0.5, 1e-9);
    RR_CHECK_NEAR(PositivePartMoments(30.0, 1.0).m1, 30.0, 1e-9);
    // Parked with a tailwind the windshield lies in the cab's wake: the free stream carries the rain away from the glass,
    // the drops the wake catches (and the gusts) still bring some. A light breeze leaves about half of the calm-air rain, a
    // strong wind much less.
    const double rate = 7.5;
    ImpactInputs lee = GlassInputs(12.0, {0, 0, -2.5}, rate);
    const auto meanOnly = ComputeImpactStats(lee);
    lee.turbulence = 0.5 + 0.25 * 2.5;
    const auto gusty = ComputeImpactStats(lee);
    ImpactInputs calm = GlassInputs(12.0, {0, 0, 0}, rate);
    calm.turbulence = 0.5;
    const auto still = ComputeImpactStats(calm);
    ImpactInputs strong = GlassInputs(12.0, {0, 0, -10.0}, rate);
    strong.turbulence = 0.5 + 0.25 * 10.0;
    const auto blown = ComputeImpactStats(strong);
    RR_CHECK(gusty.particleRate > meanOnly.particleRate);
    RR_CHECK(gusty.particleRate > 0.3 * still.particleRate);
    RR_CHECK(gusty.particleRate < 0.8 * still.particleRate);
    RR_CHECK(blown.particleRate < 0.6 * gusty.particleRate);
    RR_CHECK(blown.particleRate > 0.05 * still.particleRate);
    // At highway speed the turbulence changes the impact rate by less than 1 %.
    ImpactInputs fast = GlassInputs(12.0, {0, 0, 25.0}, rate);
    const auto plain = ComputeImpactStats(fast);
    fast.turbulence = 0.5 + 0.03 * 25.0;
    const auto turbulent = ComputeImpactStats(fast);
    RR_CHECK_NEAR(turbulent.particleRate / plain.particleRate, 1.0, 0.01);
}

RR_TEST(Rain_LeewardSideWindowCatchesSmallDropsFromTheWake) {
    // Parked in a 16 m/s crosswind from the left (heavy rain): the left window takes the rain head-on, the right one sits
    // in the cab's wake. The wake brings a share of the small drops back onto the leeward glass; the large ones pass by.
    auto side = [](double sign, double rate) {
        ImpactInputs in;
        in.rainRateMmH = rate;
        in.windAndVehicleAir = {16.0, 0.0, 0.0};
        in.glassNormal = {sign, 0.0, 0.0}; // -1 left window, +1 right window
        in.glassTangentU = {0.0, 0.0, sign};
        in.glassTangentV = {0.0, 1.0, 0.0};
        in.turbulence = 0.5 + 0.25 * 16.0;
        return in;
    };
    const auto windward = ComputeImpactStats(side(-1.0, 60.0));
    const auto leeward = ComputeImpactStats(side(+1.0, 60.0));
    RR_CHECK(leeward.microRate > 0.03 * windward.microRate); // without the wake: under 0.1 %
    RR_CHECK(leeward.microRate < 0.15 * windward.microRate);
    RR_CHECK(leeward.particleRate > 0.003 * windward.particleRate);
    RR_CHECK(leeward.particleRate < 0.05 * windward.particleRate);
    // Mostly small drops: the large end of the particle sizes is a smaller share of the leeward impacts.
    auto largeShare = [](const ImpactStats& s) { return 1.0 - s.binCdf[ImpactStats::kBins / 2 - 1]; };
    RR_CHECK(largeShare(leeward) < 0.8 * largeShare(windward));
    // Gentle impacts: the reverse flow is slow.
    RR_CHECK(leeward.meanNormalSpeed < 0.5 * windward.meanNormalSpeed);
    // A side window at highway speed with the air streaming along it is not a leeward pane: a tilt of under 1 deg away
    // from the flow does not put it in a wake.
    ImpactInputs along = side(+1.0, 7.5);
    along.windAndVehicleAir = {0.3, 0.0, 25.0};
    along.turbulence = 0.5 + 0.03 * 25.0;
    ImpactInputs alongIn = along;
    alongIn.windAndVehicleAir = {-0.3, 0.0, 25.0};
    const auto away = ComputeImpactStats(along), toward = ComputeImpactStats(alongIn);
    RR_CHECK(away.microRate < toward.microRate); // the side the air leaves still gets less, as before
    RR_CHECK(away.microRate > 0.5 * toward.microRate);
}

RR_TEST(Rain_DrizzleHasManyMoreSmallDrops) {
    auto count = [](DropSizeDistribution d, double a, double b) { return d.n0 / d.lambda * (std::exp(-d.lambda * a) - std::exp(-d.lambda * b)); };
    const auto mp = MarshallPalmer(0.5), drizzle = RainDropSizeDistribution(0.5);
    RR_CHECK(count(drizzle, 0.1, 0.5) > 2.0 * count(mp, 0.1, 0.5));
    RR_CHECK(count(drizzle, 2.0, 6.0) < count(mp, 2.0, 6.0)); // and fewer big ones
    // Pure Marshall-Palmer for rain, continuous at the end of the blend.
    RR_CHECK_NEAR(RainDropSizeDistribution(7.5).lambda, MarshallPalmer(7.5).lambda, 1e-12);
    RR_CHECK_NEAR(RainDropSizeDistribution(2.5).n0, 8000.0, 1e-6);
}

RR_TEST(Rain_VerticalRainMissesVerticalGlass) {
    const auto s = ComputeImpactStats(GlassInputs(0.0, {0, 0, 0}, 20.0));
    RR_CHECK_NEAR(s.particleRate, 0.0, 1e-9);
    // Crosswind from the left (+X air) projects to a lateral tangential component.
    const auto cross = ComputeImpactStats(GlassInputs(15.0, {6.0, 0, 20.0}, 20.0));
    RR_CHECK(cross.meanTangentialVelocity.x > 1.0);
}

RR_TEST(Rain_WaterVolumeFluxIsPlausible) {
    // 7.5 mm/h falling on a horizontal surface = 2.08e-6 m/s. A glass facing straight up must receive about that.
    ImpactInputs in;
    in.rainRateMmH = 7.5;
    in.glassNormal = {0, 1, 0};
    in.glassTangentU = {1, 0, 0};
    in.glassTangentV = {0, 0, -1};
    in.particleMinDiameter = 0.1;
    const auto s = ComputeImpactStats(in);
    const double flux = s.particleVolumeFlux + s.microVolumeFlux;
    // Marshall-Palmer is only an empirical fit, so accept +-40 %.
    RR_CHECK_RANGE(flux, 2.08e-6 * 0.6, 2.08e-6 * 1.4);
}

RR_TEST(Rain_SampleImpactDiameterInRange) {
    const auto s = ComputeImpactStats(GlassInputs(15.0, {0, 0, 25.0}, 20.0));
    Pcg32 rng(7);
    for (int i = 0; i < 1000; ++i) {
        const double d = SampleImpactDiameter(s, rng.NextDouble01(), rng.NextDouble01());
        RR_CHECK(d >= 0.7 - 1e-9 && d <= 6.0 + 1e-9);
    }
}

RR_TEST(Vec_SdkEulerConventions) {
    // heading 0.25 = 90 deg counter-clockwise from above: forward (-Z, north) turns to west (-X).
    const Vec3 fwd{0, 0, -1};
    const Vec3 left = Rotate(Euler{0.25, 0, 0}, fwd);
    RR_CHECK_NEAR(left.x, -1.0, 1e-12);
    RR_CHECK_NEAR(left.z, 0.0, 1e-12);
    // pitch 0.25 = nose straight up.
    const Vec3 up = Rotate(Euler{0, 0.25, 0}, fwd);
    RR_CHECK_NEAR(up.y, 1.0, 1e-12);
    // Inverse really inverts a compound rotation.
    const Euler e{0.137, -0.021, 0.013};
    const Vec3 v{0.3, -1.2, 2.5};
    const Vec3 back = RotateInverse(e, Rotate(e, v));
    RR_CHECK_NEAR(back.x, v.x, 1e-12);
    RR_CHECK_NEAR(back.y, v.y, 1e-12);
    RR_CHECK_NEAR(back.z, v.z, 1e-12);
}

RR_TEST(Random_PoissonMeanAndVariance) {
    Pcg32 rng(42);
    for (double lambda : {0.3, 4.0, 25.0, 400.0}) {
        double sum = 0, sum2 = 0;
        const int n = 50000;
        for (int i = 0; i < n; ++i) {
            const double k = SamplePoisson(lambda, rng);
            sum += k;
            sum2 += k * k;
        }
        const double mean = sum / n;
        const double var = sum2 / n - mean * mean;
        RR_CHECK_NEAR(mean, lambda, std::max(0.02, lambda * 0.02));
        RR_CHECK_NEAR(var, lambda, std::max(0.05, lambda * 0.06));
    }
}
