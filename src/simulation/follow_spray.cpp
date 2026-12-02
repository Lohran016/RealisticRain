#include "simulation/follow_spray.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRhoW = 1000.0, kRhoA = 1.2, kMuA = 1.81e-5;
constexpr double kTrackWidth = 0.40;  // m: a car's two wheel tracks of 0.2 m (W_car)
constexpr double kPhiRef = 0.125;     // the airborne share at 25 m/s (with h_eff)
constexpr double kSpreadY = 1.0;      // m/s: the cloud widens (a_y)
constexpr double kSpreadZ = 0.5;      // m/s: and rises (a_z)
constexpr double kWakeShare = 0.15;   // of the lead's speed the wake's air still has at tau = 0
constexpr double kBinShare[kSprayBins] = {0.15, 0.45, 0.40};
constexpr double kSpot = 2.5;         // a spot's diameter over its drop's on partly wetting glass

double Smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double Hash01(unsigned x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return static_cast<double>(x & 0xFFFFFFu) / static_cast<double>(0xFFFFFF);
}

} // namespace

const char* ToString(LeadKind kind) {
    switch (kind) {
    case LeadKind::Car: return "car";
    case LeadKind::Van: return "van";
    case LeadKind::Bus: return "bus";
    default: return "semi";
    }
}

LeadClassData LeadClassOf(LeadKind kind) {
    switch (kind) {
    case LeadKind::Car: return {1.0, 1.8, 1.45};
    case LeadKind::Van: return {1.5, 2.0, 2.3};
    case LeadKind::Bus: return {3.0, 2.55, 3.6};
    default: return {4.5, 2.55, 4.0};
    }
}

double SprayHeightShare(double z, double cloudTop) {
    if (!(cloudTop > 0.0)) return 0.0;
    if (z <= cloudTop) return 1.0;
    const double e = (z - cloudTop) / (0.25 * cloudTop);
    return std::exp(-e * e);
}

double SprayHeightMean(double zLow, double zHigh, double cloudTop) {
    if (zHigh < zLow) std::swap(zLow, zHigh);
    constexpr int kSamples = 25;
    double sum = 0.0;
    for (int i = 0; i < kSamples; ++i) sum += SprayHeightShare(zLow + (zHigh - zLow) * (i + 0.5) / kSamples, cloudTop);
    return sum / kSamples;
}

double SprayLateralShare(double across, double axis, double sigma) {
    const double s = std::max(sigma, 0.05);
    const double d = across - axis;
    return std::exp(-d * d / (2.0 * s * s));
}

double SprayOnBand(const FollowSpray& s, const GlassBand& band, double across) {
    if (!s.active) return 0.0;
    return s.Total() * SprayHeightMean(band.zLow, band.zHigh, s.cloudTop) * SprayLateralShare(across, s.axis, s.sigma);
}

double SprayTerminalVelocity(double d) {
    d = std::max(d, 0.0);
    const double mm = d * 1e3;
    if (mm <= 0.06) return kRhoW * 9.81 * d * d / (18.0 * kMuA);
    static constexpr double kGk[][2] = {{0.1, 0.27}, {0.2, 0.72}, {0.3, 1.17}, {0.4, 1.62}, {0.5, 2.06}, {0.6, 2.47}, {0.8, 3.27}, {1.0, 4.03}};
    // (between 60 um and 0.1 mm: Stokes' value at 60 um joined to Gunn & Kinzer's at 0.1 mm)
    if (mm < kGk[0][0]) {
        const double v60 = kRhoW * 9.81 * 0.06e-3 * 0.06e-3 / (18.0 * kMuA);
        return v60 + (kGk[0][1] - v60) * (mm - 0.06) / (kGk[0][0] - 0.06);
    }
    for (size_t i = 1; i < std::size(kGk); ++i)
        if (mm <= kGk[i][0]) return kGk[i - 1][1] + (kGk[i][1] - kGk[i - 1][1]) * (mm - kGk[i - 1][0]) / (kGk[i][0] - kGk[i - 1][0]);
    return kGk[std::size(kGk) - 1][1];
}

double CollectionEfficiency(double d, double u, double length) {
    if (!(d > 0.0) || !(u > 0.0) || !(length > 0.0)) return 0.0;
    double stk = kRhoW * d * d * u / (18.0 * kMuA * length);
    const double rep = kRhoA * (0.5 * u) * d / kMuA;
    stk /= 1.0 + 0.15 * std::pow(rep, 0.687);
    const double e = stk / (stk + 0.25);
    return e * e;
}

FollowSpray EvaluateFollowSpray(const std::vector<LeadVehicle>& leads, const FollowSprayArgs& a) {
    FollowSpray out;
    const double strength = std::clamp(a.strength, 0.0, 2.0);
    const double hAvail = std::max(a.roadWaterMm, 0.0);
    if (strength <= 0.0 || hAvail <= 0.0) return out;
    const double hEff = hAvail / (1.0 + hAvail / 2.0) * 1e-3; // m: a deep road throws less than in proportion (the tyre's own wake saturates)
    const double vF = std::max(a.mySpeed, 0.0);
    double best = 0.0;
    for (const LeadVehicle& l : leads) {
        if (!(l.gap > 0.0) || !(l.speed > 0.0) || !(l.weight > 0.0)) continue;
        const LeadClassData k = LeadClassOf(l.kind);
        const double vL = l.speed;
        const double phi = kPhiRef * (vL / 25.0) * (vL / 25.0) * Smoothstep(8.0, 20.0, vL);
        if (phi <= 0.0) continue;
        const double m1 = kRhoW * kTrackWidth * k.emission * hEff * phi; // kg of airborne water per metre of road
        const double tau = l.gap / (0.85 * vL);
        const double sy = 0.5 * k.width + kSpreadY * tau;
        const double hc = k.height + kSpreadZ * tau;
        const double axis = l.lateral + a.crosswind * tau;
        const double u = std::max(vF - kWakeShare * vL / (1.0 + tau), 0.0);
        if (u <= 0.0) continue;
        const double dc = std::clamp(0.5e-3 * 25.0 / vL, 0.25e-3, 1.0e-3);
        const double d[kSprayBins] = {50e-6, 150e-6, dc};
        double flux[kSprayBins];
        double total = 0.0;
        for (int b = 0; b < kSprayBins; ++b) {
            const double settle = std::exp(-SprayTerminalVelocity(d[b]) * tau / (0.5 * hc));
            const double c = m1 * kBinShare[b] * settle / (std::sqrt(2.0 * kPi) * sy * hc); // kg/m^3 on the axis, below the top
            flux[b] = CollectionEfficiency(d[b], u, a.glass.length) * c * u * 1000.0 * strength * std::clamp(l.weight, 0.0, 1.0); // um/s
            total += flux[b];
        }
        for (int b = 0; b < kSprayBins; ++b) out.flux[b] += flux[b];
        // (the one with the most water at my glass sets the profile)
        const double here = total * SprayHeightMean(a.glass.zLow, a.glass.zHigh, hc) * SprayLateralShare(0.0, axis, sy);
        if (here > best) {
            best = here;
            out.cloudTop = hc;
            out.axis = axis;
            out.sigma = sy;
            out.tau = tau;
            out.relativeAir = u;
            out.kind = l.kind;
            out.leadGap = l.gap;
            out.leadSpeed = vL;
            out.diameterUm[2] = dc * 1e6;
        }
    }
    out.active = best > 1e-4;
    if (!out.active) out = FollowSpray{};
    return out;
}

SprayMicro SprayMicroRates(double fine, double medium) {
    SprayMicro m;
    fine = std::max(fine, 0.0);
    medium = std::max(medium, 0.0);
    const double kFine = 1.5 * fine * kSpot * kSpot / 50.0;
    const double kMedium = 1.5 * medium * kSpot * kSpot / 150.0;
    m.deposit = kFine + kMedium;
    // (the spots' radius: half their diameter, kSpot x the drop's - 0.06 mm of the mist's, 0.19 mm of the medium drops' -, weighted by
    // the coverage each lays)
    const double rFine = 0.5 * kSpot * 0.050, rMedium = 0.5 * kSpot * 0.150;
    m.radiusMm = m.deposit > 0.0 ? (kFine * rFine + kMedium * rMedium) / m.deposit : rMedium;
    m.coarsen = m.deposit;
    return m;
}

double SprayCoarseCandidates(double coarseUmS, double areaM2) { return kSprayCandidatesPerUm * std::max(coarseUmS, 0.0) * std::max(areaM2, 0.0); }

double SprayCoarseSize(double diameterUm) {
    // (a coarse drop of 0.5 mm spreads to a spot of some 1.25 mm: about a raindrop of 1.2 mm's on the reference's scale, 0.30; in proportion
    // to the diameter, held within the small drops' range)
    return std::clamp(0.30 * diameterUm / 500.0, 0.12, 0.6);
}

double SprayPulse(double t, unsigned seed) {
    // Two octaves of value noise (2.2 s and 0.9 s cells), smoothstepped between knots: 0.5..1.5.
    double sum = 0.0, weight = 0.0;
    const double cells[2] = {2.2, 0.9};
    const double weights[2] = {0.7, 0.3};
    for (int o = 0; o < 2; ++o) {
        const double x = t / cells[o];
        const double i = std::floor(x);
        const double f = x - i;
        const double w = f * f * (3.0 - 2.0 * f);
        const unsigned k = static_cast<unsigned>(static_cast<long long>(i));
        const double v0 = Hash01(k * 0x9E3779B9u + seed + static_cast<unsigned>(o) * 0x632BE5ABu);
        const double v1 = Hash01((k + 1u) * 0x9E3779B9u + seed + static_cast<unsigned>(o) * 0x632BE5ABu);
        sum += weights[o] * (v0 + (v1 - v0) * w);
        weight += weights[o];
    }
    return 0.5 + sum / weight;
}

} // namespace rr::sim
