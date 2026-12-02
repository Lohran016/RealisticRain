#include "simulation/wind_model.h"

#include <algorithm>
#include <cmath>

#include "common/random.hlsli"

namespace rr::sim {
namespace {
double Hash01(std::int64_t i, std::uint32_t seed) {
    return hlsl::rr_unorm(hlsl::rr_hash2(static_cast<std::uint32_t>(i), seed));
}
} // namespace

void WindModel::Configure(double speed, double directionFromDeg, double gustiness, std::uint32_t seed) {
    speed_ = std::max(0.0, speed);
    dirFrom_ = directionFromDeg;
    gust_ = std::clamp(gustiness, 0.0, 1.0);
    seed_ = seed;
}

double WindModel::StormShare(double rainIntensity) {
    const double x = std::clamp((rainIntensity - kStormWindFrom) / (1.0 - kStormWindFrom), 0.0, 1.0);
    return x * x;
}

StormEpisode WindModel::Episode(double t, double heavy, std::uint32_t seed) {
    StormEpisode e;
    heavy = std::clamp(heavy, 0.0, 1.0);
    if (heavy <= 0.0) return e;
    const auto smooth = [](double a, double b, double x) {
        const double u = std::clamp((x - a) / (b - a), 0.0, 1.0);
        return u * u * (3.0 - 2.0 * u);
    };
    // One slow pattern (SmoothNoise's octaves at t / 20: about two minutes and thirty seconds) picks the episode: its low sixth or so a
    // lull, its high sixth a gust front (the pattern's quantiles over eight seeds: 20 % below -0.39, 20 % above 0.34).
    const double p = SmoothNoise(t / 20.0, seed);
    const double lull = smooth(-0.3, -0.5, p);
    const double front = smooth(0.25, 0.45, p);
    e.speedFactor = 1.0 + heavy * (0.6 * front - 0.75 * lull);
    // (which way a front swings: another slow pattern, eased through zero so the wind turns rather than jumps)
    const double side = std::clamp(3.0 * SmoothNoise(t / 37.0 + 17.0, seed ^ 0x51DEu), -1.0, 1.0);
    e.swingDeg = heavy * front * 70.0 * side;
    e.kind = lull > 0.5 ? -1 : (front > 0.5 ? 1 : 0);
    return e;
}

double WindModel::SmoothNoise(double t, std::uint32_t seed) {
    // Two octaves of smoothstep-interpolated value noise: periods ~6 s (gust envelopes) and ~1.5 s (turbulence).
    auto octave = [&](double x, std::uint32_t s) {
        const double i = std::floor(x);
        const double f = x - i;
        const double u = f * f * (3.0 - 2.0 * f);
        const double a = Hash01(static_cast<std::int64_t>(i), s);
        const double b = Hash01(static_cast<std::int64_t>(i) + 1, s);
        return (a + (b - a) * u) * 2.0 - 1.0;
    };
    return 0.7 * octave(t / 6.0, seed) + 0.3 * octave(t / 1.5, seed ^ 0x5bd1e995u);
}

Vec3 WindModel::Sample(double t) const {
    if (speed_ <= 0.0) return {};
    // Gusts raise the speed more than they lower it (skewed), the direction wanders a little.
    const double g = SmoothNoise(t, seed_);
    const double speed = speed_ * std::max(0.1, 1.0 + gust_ * (g > 0.0 ? 0.9 * g : 0.45 * g));
    const double dir = (dirFrom_ + gust_ * 18.0 * SmoothNoise(t * 0.5 + 101.0, seed_ ^ 0x9e3779b9u)) * kPi / 180.0;
    // FROM north (0 deg) = air moving south (+Z); FROM east (90 deg) = air moving west (-X).
    return {-std::sin(dir) * speed, 0.0, std::cos(dir) * speed};
}

} // namespace rr::sim
