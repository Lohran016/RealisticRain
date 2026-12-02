#include "test_framework.h"

#include <cmath>

#include "simulation/water_resolution.h"

using namespace rr::sim;

RR_TEST(WaterScale_UltraAndExperimentalAreAlwaysFull) {
    for (int q = 3; q <= 4; ++q) {
        RR_CHECK(WaterScale(q, 3840, 2160) == 1.0);
        RR_CHECK(WaterScale(q, 1920, 1080) == 1.0);
        RR_CHECK(WaterScale(q, 7680, 1440) == 1.0);
    }
}

RR_TEST(WaterScale_SharpAsAKnownOutput) {
    // 4K (the user's output): Low as sharp as 1080p (half on a side), Medium as 1440p, High three quarters.
    RR_CHECK(std::abs(WaterScale(0, 3840, 2160) - 0.5) < 1e-9);
    RR_CHECK(std::abs(WaterScale(1, 3840, 2160) - 2.0 / 3.0) < 1e-9);
    RR_CHECK(std::abs(WaterScale(2, 3840, 2160) - 0.75) < 1e-9);
    // 1440p: Low three quarters, Medium and High full.
    RR_CHECK(std::abs(WaterScale(0, 2560, 1440) - 0.75) < 1e-9);
    RR_CHECK(WaterScale(1, 2560, 1440) == 1.0);
    RR_CHECK(WaterScale(2, 2560, 1440) == 1.0);
    // 1080p and below: full on every preset - no player sees the water less sharp than a 1080p one at full size.
    for (int q = 0; q <= 4; ++q) {
        RR_CHECK(WaterScale(q, 1920, 1080) == 1.0);
        RR_CHECK(WaterScale(q, 1280, 720) == 1.0);
    }
    // The presets in order at any output.
    for (int w : {1920, 2560, 3440, 3840, 5120}) {
        const int h = w * 9 / 16;
        RR_CHECK(WaterScale(0, w, h) <= WaterScale(1, w, h));
        RR_CHECK(WaterScale(1, w, h) <= WaterScale(2, w, h));
        RR_CHECK(WaterScale(2, w, h) <= WaterScale(3, w, h));
        RR_CHECK(WaterScale(0, w, h) >= kWaterScaleMin);
    }
}

RR_TEST(WaterScale_ForcedAndSides) {
    RR_CHECK(WaterScale(4, 3840, 2160, 0.6) == 0.6);  // a test's own, Experimental too
    RR_CHECK(WaterScale(0, 3840, 2160, 0.1) == 0.5);  // clamped to the floor
    RR_CHECK(WaterScale(0, 3840, 2160, 0.97) == 1.0); // nearly full is full
    RR_CHECK(WaterScale(0, 3840, 2160, 1.0) == 1.0);  // `override waterscale 1`: the output's size, as before
    RR_CHECK(WaterScale(0, 0, 0) == 1.0);
    RR_CHECK(WaterSide(3840, 0.5) == 1920);
    RR_CHECK(WaterSide(2160, 0.75) == 1620);
    RR_CHECK(WaterSide(20, 0.5) == 16);
}
