#include "simulation/micro_rain.h"

#include <algorithm>
#include <cmath>

#include "common/fxw_micro.hlsli"

namespace rr::sim {

namespace {
constexpr double kRhoWater = 1000.0;  // kg/m^3 (rain_model.cpp)
constexpr double kSigmaWater = 0.072; // N/m
constexpr double kSizeMost = 1.8;     // hlsl::kFxSizeMost
// The tail's slope: a 45 degree cap's contact radius is 0.913 D, the look draws a body 1.48 times a cap's radius, and a body's radius
// grows 2.169 mm a unit of size (DropSize 1, moderate rain): 0.623 of a size a millimetre of diameter.
constexpr double kTailSlope = 1.48 * 0.913 / 2.169;
} // namespace

double ImpactCdfAt(const ImpactStats& s, double d) {
    if (s.particleRate <= 0.0) return 0.0;
    if (d <= s.binEdges[0]) return 0.0;
    for (int b = 0; b < ImpactStats::kBins; ++b) {
        if (d < s.binEdges[b + 1]) {
            const double lo = b > 0 ? s.binCdf[b - 1] : 0.0;
            const double width = s.binEdges[b + 1] - s.binEdges[b];
            const double t = width > 0.0 ? (d - s.binEdges[b]) / width : 1.0;
            return lo + (s.binCdf[b] - lo) * t;
        }
    }
    return 1.0;
}

double ImpactQuantile(const ImpactStats& s, double u) {
    if (s.particleRate <= 0.0) return s.binEdges[0];
    u = std::clamp(u, 0.0, 1.0);
    for (int b = 0; b < ImpactStats::kBins; ++b) {
        if (s.binCdf[b] >= u || b == ImpactStats::kBins - 1) {
            const double lo = b > 0 ? s.binCdf[b - 1] : 0.0;
            const double span = s.binCdf[b] - lo;
            const double t = span > 1e-12 ? std::clamp((u - lo) / span, 0.0, 1.0) : 0.0;
            return s.binEdges[b] + (s.binEdges[b + 1] - s.binEdges[b]) * t;
        }
    }
    return s.binEdges[ImpactStats::kBins];
}

double BirthSizeOfDiameter(const ImpactStats& reference, double d, double tailFrom) {
    tailFrom = std::clamp(tailFrom, 0.5, 0.9999);
    const double dTail = ImpactQuantile(reference, tailFrom);
    if (d <= dTail) return 0.9 * ImpactCdfAt(reference, d);
    return std::min(0.9 * tailFrom + kTailSlope * (d - dTail), kSizeMost);
}

std::array<float, kBirthSizeEntries> BirthSizeTable(const ImpactStats& now, const ImpactStats& reference, double tailFrom) {
    std::array<float, kBirthSizeEntries> t{};
    const bool rain = now.particleRate > 0.0 && reference.particleRate > 0.0;
    for (int i = 0; i < kBirthSizeEntries; ++i) {
        const double u = hlsl::FxBirthU(static_cast<hlsl::uint>(i));
        t[static_cast<size_t>(i)] = static_cast<float>(rain ? BirthSizeOfDiameter(reference, ImpactQuantile(now, u), tailFrom) : 0.9 * u);
    }
    // (never falling: a quantile of a coarser rain read against the reference's steps stays in order, but rounding must not undo it)
    for (int i = 1; i < kBirthSizeEntries; ++i) t[static_cast<size_t>(i)] = std::max(t[static_cast<size_t>(i)], t[static_cast<size_t>(i - 1)]);
    return t;
}

double BirthSizeAt(const std::array<float, kBirthSizeEntries>& table, double u) {
    const double x = hlsl::FxBirthX(static_cast<float>(u));
    const int i = std::clamp(static_cast<int>(std::floor(x)), 0, kBirthSizeEntries - 1);
    const int j = std::min(i + 1, kBirthSizeEntries - 1);
    const double f = std::clamp(x - i, 0.0, 1.0);
    return table[static_cast<size_t>(i)] + (table[static_cast<size_t>(j)] - table[static_cast<size_t>(i)]) * f;
}

double BirthSizeMean(const std::array<float, kBirthSizeEntries>& table) {
    constexpr int kSteps = 4096;
    double sum = 0.0;
    for (int k = 0; k < kSteps; ++k) sum += BirthSizeAt(table, (k + 0.5) / kSteps);
    return sum / kSteps;
}

double BirthSizeShareUnder(const std::array<float, kBirthSizeEntries>& table, double size) {
    constexpr int kSteps = 4096;
    int under = 0;
    for (int k = 0; k < kSteps; ++k) under += BirthSizeAt(table, (k + 0.5) / kSteps) < size ? 1 : 0;
    return static_cast<double>(under) / kSteps;
}

double SplashShare(const ImpactStats& s) {
    double splash = 0.0, total = 0.0;
    for (int b = 0; b < ImpactStats::kBins; ++b) {
        const double w = s.binCdf[b] - (b ? s.binCdf[b - 1] : 0.0);
        const double d = 0.5 * (s.binEdges[b] + s.binEdges[b + 1]);
        if (SplashParameter(d, s.binNormalSpeed[b]) > kSplashThresholdK) splash += w;
        total += w;
    }
    return total > 0.0 ? splash / total : 0.0;
}

MicroRainInputs ComputeMicroRain(const MicroRainArgs& a) {
    MicroRainInputs o;
    // Drying (the classic's field0.y): tau 90 s at Evaporation 0.15 in rain, some 13 s ten minutes after it - and faster in the air over
    // the glass, as the classic's drops dry (rain_system.cpp evapPerMm: 1 + 0.15 sqrt|air|; at 90 km/h 1.75 times: the bench's rain
    // stopping at 90 km/h left a speckle that outlasted the parked one).
    o.decayRate = (1.0 - std::clamp(a.humidity, 0.0, 1.0)) / 0.35 / 90.0 * (1.0 + 40.0 * std::max(a.evaporation, 0.0)) *
                  (1.0 + 0.15 * std::sqrt(std::max(a.airSpeed, 0.0)));
    // A drying trail's beads (the classic's trail droplets: their size by TrailDroplets, none at 0).
    o.beadGain = a.trailDroplets > 0.0 ? std::max(a.beadGain, 0.0) : 0.0;
    o.beadRadiusMm = std::clamp(a.beadRadius * std::max(a.trailDroplets, 0.0), 0.05, 0.9);
    if (!a.pane || !a.level) return o;
    const ImpactStats& is = *a.pane;
    const ImpactStats& lv = *a.level;
    const double open = std::clamp(a.open, 0.0, 1.0);
    const double floor = std::max(a.floor, 0.0);
    // The pane's small drops (under the particles' split), or the storm floor's share of level glass's when that is more (round 8: the
    // storm's eddies bring small drops too - "uma chuva só").
    const double areaFloor = floor * lv.microAreaFlux;
    const bool floored = areaFloor > is.microAreaFlux;
    const double areaMicro = std::max(is.microAreaFlux, areaFloor);
    // (the floored particles land as this pane's own do - its slope, its air, its normal speeds -, more of them: level glass's bins made
    // every floored parked pane splash as a roof does, and in heavy rain the lamellae kept all of them wet and their droplets gone,
    // door and lee windows too - the round's review, finding 2. Level glass's only for a pane the rain does not reach at all.)
    const ImpactStats& particles = is.particleRate > 0.0 ? is : lv;
    const double rateFloored = std::max(is.particleRate, floor * lv.particleRate);
    // The splash's fine ejecta (~0.4 mm2 of droplets a splashing impact: spawner.cpp).
    o.splashShare = SplashShare(particles);
    const double splashArea = rateFloored * o.splashShare * 0.4e-6;
    // The deposit: the classic's kMistRate x microDepositPerSec, term for term - LINEAR in SmallDroplets and DropDensity as the classic
    // (the drops keep the cube root).
    o.depositRate = std::max(a.gain, 0.0) * (areaMicro + splashArea) * std::max(a.smallDroplets, 0.0) * std::max(a.dropDensity, 0.0) * open;
    // Their mean radius: the rain's small drops' footprints, area-weighted (a 45 degree cap: V = 0.688 a^3, so the area-weighted radius
    // is pi / 0.688 x the volume over the area), and 0.1 mm for the splash's.
    const ImpactStats& small = floored ? lv : is;
    const double rRain = small.microAreaFlux > 0.0 ? std::clamp(kPi / 0.688 * small.microVolumeFlux / small.microAreaFlux * 1000.0, 0.15, 0.7) : 0.4;
    o.radiusMm = areaMicro + splashArea > 0.0 ? (areaMicro * rRain + splashArea * 0.10) / (areaMicro + splashArea) : rRain;
    // The arrivals that coarsen the droplets: the physical rate (not the drawn one).
    o.coarsenRate = areaMicro * open;
    // The impacts the new look does not draw (it draws one in some ten of the physical particles): their footprints - a cap of 1.83 D for
    // an intact landing - and the spreading lamellae of the splashing ones (beta = 0.9 We^1/4) overrun the droplets, a statistical
    // stand-in for real water the new look represents by fewer, larger drops. Parked it is next to nothing; at speed in rain it keeps the
    // glass free of a lasting speckle, as the classic's film did.
    double kDep = 0.0, kSpl = 0.0;
    if (particles.particleRate > 0.0) {
        for (int b = 0; b < ImpactStats::kBins; ++b) {
            const double rate = particles.particleRate * (particles.binCdf[b] - (b ? particles.binCdf[b - 1] : 0.0));
            const double d = 0.5 * (particles.binEdges[b] + particles.binEdges[b + 1]); // mm
            const double vn = particles.binNormalSpeed[b];
            if (SplashParameter(d, vn) > kSplashThresholdK) {
                const double we = kRhoWater * vn * vn * d * 1e-3 / kSigmaWater;
                const double beta = std::max(1.83, 0.9 * std::pow(we, 0.25));
                kSpl += rate * kPi / 4.0 * (beta * d) * (beta * d) * 1e-6;
            } else {
                kDep += rate * kPi / 4.0 * (1.83 * d) * (1.83 * d) * 1e-6;
            }
        }
        const double scale = rateFloored / particles.particleRate;
        o.represented = std::min(1.0, std::max(a.candidates, 0.0) * (1.0 - std::clamp(a.fineShare, 0.0, 0.9)) / std::max(rateFloored * std::max(a.area, 1e-3), 1e-9));
        kDep *= scale * (1.0 - o.represented);
        kSpl *= scale * (1.0 - o.represented);
    }
    if (!a.overrun) kDep = kSpl = 0.0;
    o.overrunRate = (kDep + kSpl) * open;
    o.wet = 1.0 - std::exp(-kSpl * open * std::max(a.filmLife, 0.0));
    // (a trail beads only where it dewets: the splashing impacts' lamellae keep the glass they cover wet, so where they keep all of it a
    // drying trail does not break into droplets - without this, 90 km/h in moderate rain kept a 13 % speckle on its dry glass from the
    // drying tracks alone, where the physics and the classic show none)
    o.beadGain *= 1.0 - o.wet;
    return o;
}

} // namespace rr::sim
