#pragma once
// Ambient wind with gusts and slow direction changes (world space, deterministic for a seed).

#include <cstdint>

#include "utils/vec.h"

namespace rr::sim {

// A storm's own weather over tens of seconds (WindModel::Episode): its wind's speed as a factor of the mean, and how far it has swung
// round (degrees, either way).
struct StormEpisode {
    double speedFactor = 1.0;
    double swingDeg = 0.0;
    int kind = 0; // 0 the storm's mean wind, -1 a lull, 1 a gust front (for the log)
};

class WindModel {
public:
    // speed in m/s; directionFromDeg = where the wind blows FROM (0 north, 90 east); gustiness 0..1.
    void Configure(double speed, double directionFromDeg, double gustiness, std::uint32_t seed);
    // Air velocity (where the air moves to) in world space at time t (s). X east, Z south.
    Vec3 Sample(double t) const;
    // Smooth noise in [-1, 1] used for gusts (exposed for tests).
    static double SmoothNoise(double t, std::uint32_t seed);
    // How much of the storm's extra wind a rain intensity (0..1) brings: none up to heavy rain (kStormWindFrom), then
    // rising quadratically to all of it in a storm. Light and moderate rain keep the configured breeze.
    static constexpr double kStormWindFrom = 0.6;
    static double StormShare(double rainIntensity);
    // In heavy rain (`heavy` 0..1) the wind comes in episodes: lulls where it falls to a quarter and the rain comes down near vertical,
    // gust fronts where it rises by up to 60 % and swings round by up to 70 degrees - the rain driven at the glass from another side -,
    // each some tens of seconds, with the storm's mean wind between (deterministic for a seed; none without heavy rain).
    static StormEpisode Episode(double t, double heavy, std::uint32_t seed);

private:
    double speed_ = 0.0, dirFrom_ = 0.0, gust_ = 0.0;
    std::uint32_t seed_ = 1;
};

} // namespace rr::sim
