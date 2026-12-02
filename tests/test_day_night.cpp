#include "test_framework.h"

#include <cmath>

#include "simulation/day_night.h"

using namespace rr::sim;

// Day and night by the game's clock (round 10b): the fine droplets' halo round the lamps only in the dark.
RR_TEST(DayNight_DarkAtNightLightByDaySmoothBetween) {
    RR_CHECK_NEAR(NightShare(0.0), 1.0, 1e-9);
    RR_CHECK_NEAR(NightShare(3.0), 1.0, 1e-9);
    RR_CHECK_NEAR(NightShare(22.0), 1.0, 1e-9);
    RR_CHECK_NEAR(NightShare(13.0), 0.0, 1e-9);
    RR_CHECK_NEAR(NightShare(8.0), 0.0, 1e-9);
    RR_CHECK_NEAR(NightShare(18.0), 0.0, 1e-9);
    // Half-way through dusk and dawn.
    RR_CHECK_NEAR(NightShare(20.5), 0.5, 1e-9);
    RR_CHECK_NEAR(NightShare(5.5), 0.5, 1e-9);
    // Smooth and monotonic through dusk; any hour value wraps; a broken one counts as day.
    double before = NightShare(19.0);
    for (double h = 19.0; h <= 22.0; h += 0.05) {
        const double n = NightShare(h);
        RR_CHECK(n >= before - 1e-12);
        RR_CHECK(n >= 0.0 && n <= 1.0);
        before = n;
    }
    RR_CHECK_NEAR(NightShare(24.0 + 13.0), 0.0, 1e-9);
    RR_CHECK_NEAR(NightShare(-2.0), 1.0, 1e-9);
    RR_CHECK_NEAR(NightShare(std::nan("")), 0.0, 1e-9);
}
