#pragma once
// The rain schedule's clock (the design notes, sections 6.1 and 6.7), and the jumps in it.
//
// - GameClock: the game's clock. The SDK gives game.time in whole minutes - about 3 real seconds on the road (local.scale ~19 in
//   Euro Truck Simulator 2, ~20 in American Truck Simulator) and 20 s in a city or standing still (3) - so the minutes in between
//   are counted from local.scale and the real time, and set right at every new minute: the schedule's rises and falls stay smooth.
//   A jump is a new minute far from where the count says it should be (more than kJumpMinutes, either way): sleeping, a ferry or a
//   train, a save loaded (also an older one: backwards), the console's g_set_time. The first reading counts as one (a load).
// - PcClock: the PC's local time (the user asked for that option too, 2026-11-16). It runs while the game is paused or closed; a
//   jump is the PC suspended or its clock set, and a return from a pause longer than kJumpMinutes - after either the schedule puts
//   the weather of that moment at once, as after a load.
// No game state here: tests/test_game_clock.cpp drives both.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rr::sim {

struct ClockReading {
    bool valid = false;        // a time is known
    double minutes = 0.0;      // schedule minutes (rain_schedule.h)
    bool jumped = false;       // a discontinuity at this step (the first reading too)
    double jumpMinutes = 0.0;  // its size, signed (0 for the first reading)
};

inline constexpr double kJumpMinutes = 5.0;

class GameClock {
public:
    // gameMinutes: game.time; localScale: local.scale (game seconds per real second; 0 or not a number counts as 1); dt: real
    // seconds since the last step; running: the world runs (telemetry on, not paused, a vehicle loaded) - the game's clock stands
    // otherwise, and so does this one.
    ClockReading Step(std::uint32_t gameMinutes, double localScale, double dt, bool running) {
        ClockReading r;
        if (!running) {
            r.valid = have_;
            r.minutes = fine_;
            return r;
        }
        const double scale = std::isfinite(localScale) && localScale > 0.0 ? std::min(localScale, 200.0) : 1.0;
        const double step = std::clamp(std::isfinite(dt) ? dt : 0.0, 0.0, 1.0) * scale / 60.0;
        const double m = static_cast<double>(gameMinutes);
        r.valid = true;
        if (!have_) {
            have_ = true;
            fine_ = m;
            last_ = gameMinutes;
            r.minutes = fine_;
            r.jumped = true;
            return r;
        }
        const double predicted = fine_ + step;
        if (gameMinutes != last_ && std::fabs(m - predicted) > std::max(kJumpMinutes, 3.0 * step)) {
            r.jumped = true;
            r.jumpMinutes = m - fine_;
            fine_ = m;
        } else {
            fine_ = std::clamp(predicted, m, m + 0.999);
        }
        last_ = gameMinutes;
        r.minutes = fine_;
        return r;
    }
    void Reset() {
        have_ = false;
        fine_ = 0.0;
        last_ = 0;
    }

private:
    bool have_ = false;
    double fine_ = 0.0;
    std::uint32_t last_ = 0;
};

class PcClock {
public:
    // now: the PC's local time as schedule minutes (PcClockMinutes); dt: real seconds since the last step; running: the world runs
    // (a jump seen while it does not is told at the first step it does).
    ClockReading Step(double now, double dt, bool running) {
        ClockReading r;
        r.valid = std::isfinite(now);
        r.minutes = now;
        if (!r.valid) return r;
        if (!have_) {
            have_ = true;
            pending_ = true;
            first_ = true;
            lastRun_ = now;
        } else if (std::fabs(now - (last_ + std::clamp(std::isfinite(dt) ? dt : 0.0, 0.0, 1.0) / 60.0)) > kJumpMinutes) {
            pending_ = true;
        }
        if (running) {
            if (!wasRunning_ && now - lastRun_ > kJumpMinutes) pending_ = true;
            if (pending_) {
                r.jumped = true;
                r.jumpMinutes = first_ ? 0.0 : now - lastRun_;
                pending_ = false;
                first_ = false;
            }
            lastRun_ = now;
        }
        wasRunning_ = running;
        last_ = now;
        return r;
    }
    void Reset() { *this = PcClock{}; }

private:
    bool have_ = false, pending_ = false, first_ = false, wasRunning_ = false;
    double last_ = 0.0, lastRun_ = 0.0;
};

} // namespace rr::sim
