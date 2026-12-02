#include "simulation/rain_model.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {
namespace {

struct Anchor {
    double intensity;
    double rate;
};
// Meteorological categories (AMS glossary): drizzle < 1, light < 2.5, moderate 2.5-7.6, heavy > 7.6, violent > 50 mm/h.
constexpr Anchor kAnchors[] = {{0.10, 0.5}, {0.30, 2.5}, {0.50, 7.5}, {0.75, 20.0}, {1.00, 60.0}};

constexpr double kRhoWater = 1000.0;  // kg/m^3
constexpr double kSigmaWater = 0.072; // N/m
constexpr double kMuWater = 1.0e-3;   // Pa s

} // namespace

double RainRateFromIntensity(double intensity) {
    intensity = Clamp(intensity, 0.0, 1.0);
    if (intensity <= 0.0) return 0.0;
    if (intensity < kAnchors[0].intensity) {
        // Below drizzle: linear ramp to zero so the slider bottom is truly "no rain".
        return kAnchors[0].rate * intensity / kAnchors[0].intensity;
    }
    for (size_t i = 1; i < std::size(kAnchors); ++i) {
        if (intensity <= kAnchors[i].intensity) {
            const double t = (intensity - kAnchors[i - 1].intensity) / (kAnchors[i].intensity - kAnchors[i - 1].intensity);
            return std::exp(Lerp(std::log(kAnchors[i - 1].rate), std::log(kAnchors[i].rate), t));
        }
    }
    return kAnchors[std::size(kAnchors) - 1].rate;
}

double IntensityFromRainRate(double rate) {
    if (rate <= 0.0) return 0.0;
    if (rate < kAnchors[0].rate) return kAnchors[0].intensity * rate / kAnchors[0].rate;
    for (size_t i = 1; i < std::size(kAnchors); ++i) {
        if (rate <= kAnchors[i].rate) {
            const double t = (std::log(rate) - std::log(kAnchors[i - 1].rate)) / (std::log(kAnchors[i].rate) - std::log(kAnchors[i - 1].rate));
            return Lerp(kAnchors[i - 1].intensity, kAnchors[i].intensity, t);
        }
    }
    return 1.0;
}

DropSizeDistribution MarshallPalmer(double rainRate) {
    DropSizeDistribution d;
    d.n0 = 8000.0;
    d.lambda = rainRate > 1e-6 ? 4.1 * std::pow(rainRate, -0.21) : 1e3;
    return d;
}

DropSizeDistribution RainDropSizeDistribution(double rainRate) {
    DropSizeDistribution d = MarshallPalmer(rainRate);
    if (rainRate <= 1e-6) return d;
    const double w = Clamp((2.5 - rainRate) / 2.0, 0.0, 1.0); // 1 at <= 0.5 mm/h (drizzle), 0 at >= 2.5 mm/h (rain)
    d.n0 = std::exp(std::log(8000.0) + (std::log(30000.0) - std::log(8000.0)) * w);
    d.lambda = (4.1 + (5.7 - 4.1) * w) * std::pow(rainRate, -0.21);
    return d;
}

double TerminalVelocity(double diameterMm) {
    return std::max(0.0, 9.65 - 10.3 * std::exp(-0.6 * diameterMm));
}

double DropVolumeUl(double diameterMm) { return kPi / 6.0 * diameterMm * diameterMm * diameterMm; }
double DiameterFromVolumeUl(double volumeUl) { return std::cbrt(std::max(0.0, volumeUl) * 6.0 / kPi); }

double ConcentrationBetween(const DropSizeDistribution& dsd, double d0, double d1) {
    if (d1 <= d0) return 0.0;
    return dsd.n0 / dsd.lambda * (std::exp(-dsd.lambda * d0) - std::exp(-dsd.lambda * d1));
}

double SampleDiameter(const DropSizeDistribution& dsd, double u, double d0, double d1) {
    const double e0 = std::exp(-dsd.lambda * d0);
    const double e1 = std::exp(-dsd.lambda * d1);
    const double e = e0 - Clamp(u, 0.0, 1.0) * (e0 - e1);
    return Clamp(-std::log(std::max(e, 1e-300)) / dsd.lambda, d0, d1);
}

double SplashParameter(double diameterMm, double normalSpeed) {
    const double d = diameterMm * 1e-3;
    const double v = std::max(0.0, normalSpeed);
    const double we = kRhoWater * v * v * d / kSigmaWater;
    const double re = kRhoWater * v * d / kMuWater;
    return std::sqrt(we) * std::pow(re, 0.25);
}

PositiveMoments PositivePartMoments(double mean, double sigma) {
    if (sigma <= 1e-9) {
        const double p = std::max(0.0, mean);
        return {p, p * p};
    }
    const double z = mean / sigma;
    const double pdf = std::exp(-0.5 * z * z) / std::sqrt(kTwoPi);
    const double cdf = 0.5 * std::erfc(-z / std::sqrt(2.0));
    return {mean * cdf + sigma * pdf, (mean * mean + sigma * sigma) * cdf + mean * sigma * pdf};
}

namespace {
// The cab's wake on a leeward pane. Separated regions behind bluff bodies carry a reverse flow of 10-30 % of the free stream
// at the wall, slow along it. A drop is caught when it slows down to the wake's air within kWakeCapture of travel: its
// relaxation time is v_t/g (linear drag), so the share caught is 1 - exp(-kWakeCapture g / (U v_t)). With these values a
// side window in a 16 m/s crosswind takes about 6 % of the windward window's small drops (D < 0.7 mm) and 1 % of the
// larger ones, and a windshield with a light tailwind keeps about half of its calm-air rain.
constexpr double kWakeReverse = 0.1; // reverse flow at the glass, share of the outward free-stream speed
constexpr double kWakeAlong = 0.3;   // flow along the glass in the wake, share of the free stream's
constexpr double kWakeCapture = 0.5; // m
constexpr double kGravity = 9.81;
} // namespace

ImpactStats ComputeImpactStats(const ImpactInputs& in) {
    ImpactStats s;
    if (in.rainRateMmH <= 0.0 && !in.dsd) return s;
    const DropSizeDistribution dsd = in.dsd ? *in.dsd : RainDropSizeDistribution(in.rainRateMmH);
    const double dMin = std::max(in.minDiameter, 0.005);
    const double dSplit = Clamp(in.particleMinDiameter, dMin, in.maxDiameter);

    // Drops drift with the horizontal air and fall at their terminal speed. On a leeward pane a share of them is caught by
    // the cab's wake and moves with its air instead. Only where the air clearly leaves the glass: a side window at speed,
    // with the air streaming along it, is not in such a wake.
    const Vec3 air = in.windAndVehicleAir;
    const double outward = Dot(air, in.glassNormal);
    const double leeward = outward > 0.0 ? SmoothStep(0.1, 0.5, outward / Length(air)) : 0.0;
    const Vec3 wakeAir = (air - in.glassNormal * outward) * kWakeAlong - in.glassNormal * (kWakeReverse * outward);
    struct Stream {
        Vec3 v;             // drop velocity relative to the glass
        double share = 0.0; // of the drops of this size
    };
    auto streams = [&](double d, Stream (&st)[2]) {
        const double vt = TerminalVelocity(d) * in.fallScale;
        const double caught = leeward > 0.0 ? leeward * (1.0 - std::exp(-kWakeCapture * kGravity / (outward * std::max(vt, 0.05)))) : 0.0;
        st[0] = {Vec3{air.x, air.y - vt, air.z}, 1.0 - caught};
        st[1] = {Vec3{wakeAir.x, wakeAir.y - vt, wakeAir.z}, caught};
    };
    auto integrate = [&](double a, double b, int steps, auto&& fn) {
        // Composite Simpson on [a,b]; fn(d, weight) accumulates.
        if (b <= a) return;
        steps += steps & 1;
        const double h = (b - a) / steps;
        for (int i = 0; i <= steps; ++i) {
            const double w = (i == 0 || i == steps) ? 1.0 : ((i & 1) ? 4.0 : 2.0);
            fn(a + h * i, w * h / 3.0);
        }
    };

    // Micro drops (below the particle threshold): number and volume flux only.
    integrate(dMin, dSplit, 32, [&](double d, double w) {
        Stream st[2];
        streams(d, st);
        double vn = 0.0;
        for (const Stream& k : st)
            if (k.share > 0.0) vn += k.share * PositivePartMoments(-Dot(k.v, in.glassNormal), in.turbulence).m1;
        const double n = dsd.n0 * std::exp(-dsd.lambda * d) * vn * w; // drops / (m^2 s)
        s.microRate += n;
        s.microVolumeFlux += n * DropVolumeUl(d) * 1e-9; // m^3 / (m^2 s) = m/s
        // Footprint of the deposited cap (contact angle ~45 deg: V = 0.688 a^3).
        const double aMm = std::cbrt(DropVolumeUl(d) / 0.688);
        s.microAreaFlux += n * kPi * aMm * aMm * 1e-6;
    });

    // Particle drops: binned so the spawner can sample diameters proportionally to their impact flux.
    double weightedVn = 0.0;
    Vec2 weightedTangent;
    double cumulative = 0.0;
    for (int b = 0; b <= ImpactStats::kBins; ++b)
        s.binEdges[b] = dSplit + (in.maxDiameter - dSplit) * static_cast<double>(b) / ImpactStats::kBins;
    for (int b = 0; b < ImpactStats::kBins; ++b) {
        double binRate = 0.0;
        double binVnSum = 0.0;
        integrate(s.binEdges[b], s.binEdges[b + 1], 8, [&](double d, double w) {
            Stream st[2];
            streams(d, st);
            for (const Stream& k : st) {
                if (k.share <= 0.0) continue;
                const PositiveMoments vn = PositivePartMoments(-Dot(k.v, in.glassNormal), in.turbulence);
                const double nd = dsd.n0 * std::exp(-dsd.lambda * d) * w * k.share;
                const double n = nd * vn.m1;
                binRate += n;
                binVnSum += nd * vn.m2; // flux-weighted normal speed of the drops that do hit
                s.particleVolumeFlux += n * DropVolumeUl(d) * 1e-9;
                weightedTangent += Vec2{Dot(k.v, in.glassTangentU), Dot(k.v, in.glassTangentV)} * n;
            }
        });
        cumulative += binRate;
        s.binCdf[b] = cumulative;
        s.binNormalSpeed[b] = binRate > 0.0 ? binVnSum / binRate : 0.0;
        weightedVn += binVnSum;
    }
    s.particleRate = cumulative;
    if (cumulative > 0.0) {
        for (auto& c : s.binCdf) c /= cumulative;
        s.meanNormalSpeed = weightedVn / cumulative;
        s.meanTangentialVelocity = weightedTangent / cumulative;
    }
    return s;
}

double SampleImpactDiameter(const ImpactStats& stats, double u1, double u2) {
    int bin = 0;
    while (bin < ImpactStats::kBins - 1 && stats.binCdf[bin] < u1) ++bin;
    return Lerp(stats.binEdges[bin], stats.binEdges[bin + 1], Clamp(u2, 0.0, 1.0));
}

} // namespace rr::sim
