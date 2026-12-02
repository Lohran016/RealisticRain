#include "test_framework.h"

#include <cmath>
#include <cstdint>

#include "simulation/game_clock.h"

using namespace rr::sim;

namespace {

// The game's clock as the SDK gives it: whole minutes of a true time that runs at local.scale.
struct GameTime {
    double trueMinutes = 600.0; // 10:00 of day 0
    std::uint32_t Minutes() const { return static_cast<std::uint32_t>(std::floor(trueMinutes)); }
    void Run(double dt, double scale) { trueMinutes += dt * scale / 60.0; }
};

} // namespace

RR_TEST(GameClock_FirstReadingIsAJump) {
    GameClock c;
    const ClockReading r = c.Step(600, 19.0, 1.0 / 60.0, true);
    RR_CHECK(r.valid);
    RR_CHECK(r.jumped);
    RR_CHECK_NEAR(r.jumpMinutes, 0.0, 1e-12);
    RR_CHECK_NEAR(r.minutes, 600.0, 1e-12);
    RR_CHECK(!c.Step(600, 19.0, 1.0 / 60.0, true).jumped);
}

RR_TEST(GameClock_FineMinutesOnTheRoadAndInTown) {
    // 10 real minutes alternating road (19) and town (3) every 30 s: the fine clock stays within a minute of the true time, never
    // goes back, never reports a jump.
    GameClock c;
    GameTime g;
    c.Step(g.Minutes(), 19.0, 0.0, true);
    double prev = 0.0;
    int jumps = 0;
    double worst = 0.0;
    const double dt = 1.0 / 60.0;
    for (int f = 0; f < 600 * 60; ++f) {
        const double scale = (f / (30 * 60)) % 2 == 0 ? 19.0 : 3.0;
        g.Run(dt, scale);
        const ClockReading r = c.Step(g.Minutes(), scale, dt, true);
        jumps += r.jumped ? 1 : 0;
        if (f > 0) RR_CHECK(r.minutes >= prev - 1e-9);
        worst = std::max(worst, std::fabs(r.minutes - g.trueMinutes));
        prev = r.minutes;
    }
    RR_CHECK_EQ(jumps, 0);
    RR_CHECK(worst < 1.0);
    // And it is smooth: within a whole minute the clock moves in small steps (here 19 x 1/60 s = 0.0053 min a frame).
    GameClock c2;
    c2.Step(600, 19.0, 0.0, true);
    double a = c2.Step(600, 19.0, dt, true).minutes;
    double b = c2.Step(600, 19.0, dt, true).minutes;
    RR_CHECK_NEAR(b - a, 19.0 * dt / 60.0, 1e-9);
}

RR_TEST(GameClock_PauseStandsStill) {
    GameClock c;
    c.Step(600, 19.0, 0.0, true);
    const double before = c.Step(600, 19.0, 0.5, true).minutes;
    for (int i = 0; i < 100; ++i) {
        const ClockReading r = c.Step(600, 19.0, 0.5, false);
        RR_CHECK(r.valid);
        RR_CHECK(!r.jumped);
        RR_CHECK_NEAR(r.minutes, before, 1e-12);
    }
    RR_CHECK(!c.Step(600, 19.0, 1.0 / 60.0, true).jumped);
    // Not started yet: no time known.
    GameClock fresh;
    RR_CHECK(!fresh.Step(600, 19.0, 0.1, false).valid);
}

RR_TEST(GameClock_SleepFerryAndLoadsAreJumps) {
    GameClock c;
    c.Step(600, 3.0, 0.0, true);
    c.Step(600, 3.0, 1.0 / 60.0, true);
    const ClockReading sleep = c.Step(600 + 540, 3.0, 1.0 / 60.0, true); // nine hours asleep
    RR_CHECK(sleep.jumped);
    RR_CHECK_NEAR(sleep.jumpMinutes, 540.0, 0.1);
    RR_CHECK_NEAR(sleep.minutes, 1140.0, 1e-9);
    // A save loaded while the world stood (paused, loading): told at the first frame it runs again, backwards too.
    c.Step(1140, 3.0, 0.5, false);
    const ClockReading load = c.Step(300, 3.0, 1.0 / 60.0, true);
    RR_CHECK(load.jumped);
    RR_CHECK(load.jumpMinutes < -800.0);
    // g_set_time a few hours on.
    RR_CHECK(c.Step(300 + 200, 3.0, 1.0 / 60.0, true).jumped);
}

RR_TEST(GameClock_AHitchIsNotAJump) {
    GameClock c;
    GameTime g;
    c.Step(g.Minutes(), 19.0, 0.0, true);
    for (int f = 0; f < 120; ++f) {
        g.Run(1.0 / 60.0, 19.0);
        c.Step(g.Minutes(), 19.0, 1.0 / 60.0, true);
    }
    g.Run(3.0, 19.0); // a 3 s stall: almost a game minute
    RR_CHECK(!c.Step(g.Minutes(), 19.0, 3.0, true).jumped);
    g.Run(1.0 / 60.0, 19.0);
    RR_CHECK(!c.Step(g.Minutes(), 19.0, 1.0 / 60.0, true).jumped);
}

RR_TEST(GameClock_MissingScaleCountsAsOne) {
    GameClock c;
    c.Step(600, 0.0, 0.0, true);
    const double a = c.Step(600, 0.0, 1.0, true).minutes;
    RR_CHECK_NEAR(a, 600.0 + 1.0 / 60.0, 1e-9);
    const double b = c.Step(600, std::nan(""), 1.0, true).minutes;
    RR_CHECK_NEAR(b, 600.0 + 2.0 / 60.0, 1e-9);
}

RR_TEST(PcClock_RunsWithoutJumps) {
    PcClock c;
    double now = 1000.0;
    RR_CHECK(c.Step(now, 0.0, true).jumped); // the first reading
    for (int f = 0; f < 6000; ++f) {
        now += (1.0 / 60.0) / 60.0;
        RR_CHECK(!c.Step(now, 1.0 / 60.0, true).jumped);
    }
}

RR_TEST(PcClock_SuspendedOrSetIsAJump) {
    PcClock c;
    double now = 1000.0;
    c.Step(now, 0.0, true);
    now += 120.0; // the PC slept two hours
    const ClockReading r = c.Step(now, 1.0 / 60.0, true);
    RR_CHECK(r.jumped);
    RR_CHECK_NEAR(r.jumpMinutes, 120.0, 1e-6);
    now -= 60.0; // the clock set back an hour (daylight saving ends)
    RR_CHECK(c.Step(now, 1.0 / 60.0, true).jumped);
    // Seen during a pause: told when the game runs again.
    now += 300.0;
    RR_CHECK(!c.Step(now, 1.0 / 60.0, false).jumped);
    RR_CHECK(c.Step(now, 1.0 / 60.0, true).jumped);
}

RR_TEST(PcClock_LongPauseCountsOnReturn) {
    PcClock c;
    double now = 1000.0;
    c.Step(now, 0.0, true);
    // Paused for 10 minutes, the PC's clock running smoothly.
    for (int f = 0; f < 600; ++f) {
        now += 1.0 / 60.0;
        RR_CHECK(!c.Step(now, 1.0, false).jumped);
    }
    RR_CHECK(c.Step(now, 1.0, true).jumped);
    // A short pause (one minute): nothing to put right.
    for (int f = 0; f < 60; ++f) {
        now += 1.0 / 60.0;
        c.Step(now, 1.0, false);
    }
    RR_CHECK(!c.Step(now, 1.0, true).jumped);
}
