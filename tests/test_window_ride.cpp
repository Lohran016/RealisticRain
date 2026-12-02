#include "test_framework.h"

#include <cmath>

#include "simulation/window_ride.h"

using namespace rr::sim;

// The reference water rides with a followed door window's glass in whole steps (2026-11-17): nothing of the glass's move is lost, every
// map moves only by whole texels of its own, and what waits is under one step.
RR_TEST(FxWindowRide_WholeStepsAndNothingLost) {
    FxWindowRide r;
    const double step = 0.002, thickStep = 0.008; // two water texels; one texel of the eight-times coarser thick-water map
    double rest = 0.0, thick = 0.0;
    // The glass goes 0.30 m down at 0.13 m/s, 60 frames a second.
    for (int f = 0; f < 139; ++f) {
        const auto m = r.Take(0.30 / 139.0, step, thickStep);
        // Whole steps only.
        RR_CHECK_NEAR(m.rest / step, std::round(m.rest / step), 1e-9);
        RR_CHECK_NEAR(m.thick / thickStep, std::round(m.thick / thickStep), 1e-9);
        rest += m.rest;
        thick += m.thick;
        RR_CHECK(std::fabs(r.carry) < step);
        RR_CHECK(std::fabs(r.thick) < thickStep);
    }
    // All of the move is either made or waiting.
    RR_CHECK_NEAR(rest + r.carry, 0.30, 1e-9);
    RR_CHECK_NEAR(thick + r.thick, rest, 1e-9);
    RR_CHECK_NEAR(r.moved, rest, 1e-9);
    // And back up: the same, the other way; at the closed glass nothing is left over beyond a step.
    for (int f = 0; f < 139; ++f) {
        const auto m = r.Take(-0.30 / 139.0, step, thickStep);
        rest += m.rest;
        thick += m.thick;
    }
    RR_CHECK_NEAR(rest + r.carry, 0.0, 1e-9);
    RR_CHECK_NEAR(thick + r.thick, rest, 1e-9);
    RR_CHECK(std::fabs(r.moved) < step);
}

RR_TEST(FxWindowRide_WrapsFarAndIgnoresBrokenInput) {
    FxWindowRide r;
    for (int i = 0; i < 1500; ++i) r.Take(0.02, 0.02, 0.08);
    // 30 m made: wrapped at 26 m.
    RR_CHECK_NEAR(r.moved, 30.0 - FxWindowRide::kWrap, 1e-6);
    const FxWindowRide before = r;
    const auto m = r.Take(std::nan(""), 0.002, 0.008);
    RR_CHECK_NEAR(m.rest, 0.0, 1e-12);
    RR_CHECK_NEAR(r.carry, before.carry, 1e-12);
    // No map (step 0): the move waits.
    FxWindowRide z;
    const auto none = z.Take(0.01, 0.0, 0.0);
    RR_CHECK_NEAR(none.rest, 0.0, 1e-12);
    RR_CHECK_NEAR(z.carry, 0.01, 1e-12);
    z.Reset();
    RR_CHECK_NEAR(z.carry + z.moved + z.thick, 0.0, 1e-12);
}
