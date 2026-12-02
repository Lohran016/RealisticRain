// Which of the engine's blade readings the game's picture shows, found from the blade the tracker follows in the depth
// (simulation/picture_lag.h). The numbers are those of sessions a356 and e357 (2026-11-15): fast wipers at 80-130 fps, a frame's
// turn about 0.035 rad, the depth-followed blade's fixed offsets in space of 1-3 deg per arm.

#include "simulation/picture_lag.h"
#include "test_framework.h"

using namespace rr::sim;

namespace {

constexpr double kStep = 0.035; // rad a frame

// One stroke each way of two arms: the blade the picture shows `framesAhead` frames' turns ahead of the reading fed, plus a fixed
// offset in space per arm (ahead on the growing way, behind on the other).
// (50 frames a way: 1.75 rad, about a stroke - the two arms make one estimate)
void Strokes(PictureLagEstimator& e, double framesAhead, int frames = 50, double offset0 = 0.04, double offset1 = -0.02) {
    for (int way = 0; way < 2; ++way) {
        const double turn = way == 0 ? kStep : -kStep;
        for (int f = 0; f < frames; ++f) {
            e.Add(0, turn, framesAhead * kStep + (way == 0 ? offset0 : -offset0));
            e.Add(1, turn, framesAhead * kStep + (way == 0 ? offset1 : -offset1));
        }
    }
}

} // namespace

RR_TEST(PictureLag_NoEstimateBeforeAStrokeEachWay) {
    PictureLagEstimator e;
    for (int f = 0; f < 200; ++f) e.Add(0, kStep, -kStep); // one way only, however long
    const auto r = e.Update(0);
    RR_CHECK(!r.estimated);
    RR_CHECK_EQ(r.lag, 0);
}

RR_TEST(PictureLag_TheFixedOffsetsDropOut) {
    PictureLagEstimator e;
    Strokes(e, 0.0); // the right lag: nothing but parallax, different per arm
    const auto r = e.Update(1);
    RR_CHECK(r.estimated);
    RR_CHECK_NEAR(r.frames, 0.0, 1e-9);
    RR_CHECK_EQ(r.lag, 1);
    RR_CHECK(!r.changed);
}

RR_TEST(PictureLag_ABladeAFrameBehindTakesOneMoreAfterTwoEstimates) {
    PictureLagEstimator e;
    Strokes(e, -1.05); // ETS2 with lag 0 on the user's PC
    auto r = e.Update(0);
    RR_CHECK(r.estimated);
    RR_CHECK_NEAR(r.frames, -1.05, 1e-9);
    RR_CHECK(!r.changed); // one estimate is not enough
    Strokes(e, -1.0);
    r = e.Update(0);
    RR_CHECK(r.changed);
    RR_CHECK_EQ(r.lag, 1);
}

RR_TEST(PictureLag_ABladeAFrameAheadTakesOneLess) {
    PictureLagEstimator e;
    Strokes(e, 0.95);
    RR_CHECK(!e.Update(1).changed);
    Strokes(e, 1.1);
    const auto r = e.Update(1);
    RR_CHECK(r.changed);
    RR_CHECK_EQ(r.lag, 0);
}

RR_TEST(PictureLag_NoiseUnderTheThresholdChangesNothing) {
    PictureLagEstimator e;
    for (int k = 0; k < 6; ++k) {
        Strokes(e, k % 2 ? 0.45 : -0.5);
        RR_CHECK(!e.Update(1).changed);
    }
}

RR_TEST(PictureLag_EstimatesThatDisagreeCastNoVotes) {
    PictureLagEstimator e;
    Strokes(e, -1.0);
    RR_CHECK(!e.Update(0).changed);
    Strokes(e, 0.1); // the next one says the lag is right: the first vote is gone
    RR_CHECK(!e.Update(0).changed);
    Strokes(e, -1.0);
    RR_CHECK(!e.Update(0).changed);
}

RR_TEST(PictureLag_NoLagPastOne) {
    PictureLagEstimator e;
    for (int k = 0; k < 4; ++k) {
        Strokes(e, -1.2); // behind even with lag 1: there is no lag 2
        const auto r = e.Update(1);
        RR_CHECK(!r.changed);
        RR_CHECK_EQ(r.lag, 1);
    }
}

RR_TEST(PictureLag_ClearForgetsAHalfSeenStroke) {
    PictureLagEstimator e;
    Strokes(e, -1.0, 30); // 1.05 rad a way and arm: each arm counts, but the two make less than an estimate needs
    e.Clear();
    Strokes(e, -1.0, 30); // (without the Clear the two halves would make one)
    RR_CHECK(!e.Update(0).estimated);
    Strokes(e, -1.0, 30);
    RR_CHECK(e.Update(0).estimated);
}
