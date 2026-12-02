#pragma once
// Which of the engine's wiper blade readings the game's picture shows (2026-11-15; RainSystem::Impl::UpdatePictureLag): the picture
// lag in frames - 0 when picture N shows the blade read at its own Present(N), 1 when it shows the reading of Present(N-1). The
// game's main thread makes the next frame's blades while its render thread draws this one, and which of them is in its memory at
// Present depends on which thread waits for the other: on the user's PC both ETS2 and ATS showed lag 1 on ten vehicles in the test
// sessions (a356 and e357, the harness loading the render thread), where session e201 and the user's own ETS2 drive had lag 0 and
// the user's own ATS drive lag 1. So the plugin finds it from the pictures: the wiper tracker follows
// the blade each picture shows in its depth, and CSGameBlades (shaders/wiper.hlsl) gives how far along the stroke that blade lay
// from the reading the sweep was fed with for that picture - about none when the lag in force is the game's, a frame's turn behind
// (or ahead) when not. Plain arithmetic, tested in tests/test_picture_lag.cpp.

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rr::sim {

class PictureLagEstimator {
public:
    static constexpr int kArms = 4;
    // An arm counts once it has been seen turning this far in each way (rad, about a stroke): a fixed offset in space - parallax,
    // the rubber standing beside the engine's line - lies ahead on one way and behind on the other and drops out of the mean of the
    // two ways (per arm: the arms' offsets differ), while a lag in time lies behind on both.
    static constexpr double kWayTurn = 1.0;
    static constexpr double kEstimateTurn = 3.0; // rad of that, over the arms, for one estimate (about a cycle of two blades)
    // An estimate farther than this from 0 (frames' turns) asks for another lag; kVotes such estimates in a row, asking for the same,
    // change it. (Over eleven seconds of fast wipers the depth-followed blade gave -1.01 to -1.27 with the wrong lag and -0.43 to
    // +0.14 with the right one, ten vehicles; single strokes scatter more.)
    static constexpr double kSwitchFrames = 0.6;
    static constexpr int kVotes = 2;

    // One frame of an arm: the frame's turn (rad, signed: growing angle or not) and how far ahead along the stroke the blade the
    // picture showed lay from the reading it was compared with (rad).
    void Add(int arm, double turnRad, double aheadRad) {
        if (arm < 0 || arm >= kArms || turnRad == 0.0) return;
        const int way = turnRad > 0.0 ? 0 : 1;
        ahead_[arm][way] += aheadRad;
        turn_[arm][way] += std::fabs(turnRad);
    }
    void Clear() {
        ClearSums();
        votes_ = 0;
    }

    struct Result {
        bool estimated = false; // enough was seen for an estimate (the sums are then cleared)
        double frames = 0.0;    // the estimate: frames' turns the picture's blade lay ahead of the reading fed
        int lag = 0;            // the lag to use from now on
        bool changed = false;   // ... and it differs from the one in force
    };
    // lag: the lag in force (0 or 1).
    Result Update(int lag) {
        Result r;
        r.lag = lag;
        double weight = 0.0, sum = 0.0;
        for (int a = 0; a < kArms; ++a) {
            if (turn_[a][0] < kWayTurn || turn_[a][1] < kWayTurn) continue;
            const double w = std::min(turn_[a][0], turn_[a][1]);
            weight += w;
            sum += w * 0.5 * (ahead_[a][0] / turn_[a][0] + ahead_[a][1] / turn_[a][1]);
        }
        if (weight < kEstimateTurn) return r;
        r.estimated = true;
        r.frames = sum / weight;
        ClearSums();
        // (behind by a frame - the picture shows an older reading than the lag says - wants one more)
        const int want = std::clamp(lag - static_cast<int>(std::lround(r.frames)), 0, 1);
        const int step = std::fabs(r.frames) > kSwitchFrames ? want - lag : 0;
        votes_ = step == 0 ? 0 : (votes_ * step > 0 ? votes_ + step : step);
        if (std::abs(votes_) >= kVotes) {
            votes_ = 0;
            r.lag = want;
            r.changed = true;
        }
        return r;
    }

private:
    void ClearSums() {
        for (int a = 0; a < kArms; ++a)
            for (int w = 0; w < 2; ++w) ahead_[a][w] = turn_[a][w] = 0.0;
    }
    double ahead_[kArms][2] = {}, turn_[kArms][2] = {};
    int votes_ = 0;
};

} // namespace rr::sim
