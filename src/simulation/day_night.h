#pragma once
// Day and night by the game's clock (round 10b of the reference water, 2026-11-16). The halo the fine droplets spread round the
// lamps (composite.hlsl FxLook, scatterFilm) is a night picture: by day the screen's light map holds the bright sky too, and spreading
// it read as a haze over the trees (bench 10b: +1.8 grey levels on average) - the user wants no haze. The frame's own mean light
// (K.fogAmbient) could not tell it: its scale differs between the game's picture and the bench's.
// The hours are fitted to the games' dusk and dawn - dark from about 21:30 to 4:30, light from about 6:30 to 19:30, two-hour ramps
// between (HYP: not measured in either game). No game state here: tests/test_day_night.cpp drives it.

#include <algorithm>
#include <cmath>

namespace rr::sim {

inline constexpr double kDawnFrom = 4.5, kDawnTo = 6.5;   // hours: night to day
inline constexpr double kDuskFrom = 19.5, kDuskTo = 21.5; // hours: day to night

// How dark it is outside at a time of day (hours; any value, taken modulo 24): 0 by day, 1 at night, smooth at dusk and dawn.
inline double NightShare(double hours) {
    if (!std::isfinite(hours)) return 0.0;
    double h = std::fmod(hours, 24.0);
    if (h < 0.0) h += 24.0;
    const auto smooth = [](double from, double to, double x) {
        const double u = std::clamp((x - from) / (to - from), 0.0, 1.0);
        return u * u * (3.0 - 2.0 * u);
    };
    const double day = smooth(kDawnFrom, kDawnTo, h) * (1.0 - smooth(kDuskFrom, kDuskTo, h));
    return 1.0 - day;
}

} // namespace rr::sim
