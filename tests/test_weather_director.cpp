#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "simulation/weather_director.h"

using namespace rr::sim;

namespace {

// The game, as sessions 148a-149l measured it: two weathers (fair, bad); its weather field changes at the command; the sky blends
// over at once (forced) or slowly (interpolated, a guess until stage 0b of the plan measures it); the rain is the bad weather's -
// held by the plugin, or the climate's own (none in a region whose climate has none; 0.58 in the default climate).
struct Game {
    int weather = 0;
    double blend = 0.0;          // 0 fair sky .. 1 bad sky
    double held = -1.0;          // the bad weather's rain as held (negative: the climate's own)
    double ownBadRain = 0.55;
    double Rain() const { return blend * (held >= 0.0 ? held : ownBadRain); }
    void Frame(double dt) {
        const double target = weather % 2 ? 1.0 : 0.0;
        const double step = dt / 60.0; // an interpolated change over a minute
        blend += std::clamp(target - blend, -step, step);
    }
};

struct Recorder {
    std::string commands; // B/N forced, b/n interpolated, C the default climate
    int snaps = 0, wets = 0, drys = 0;
};

void Apply(Game& g, const DirectorOutput& o, Recorder& r) {
    if (o.command == WeatherCommand::Bad) {
        r.commands += o.interpolated ? 'b' : 'B';
        g.weather = 1;
        if (!o.interpolated) g.blend = 1.0;
    } else if (o.command == WeatherCommand::Nice) {
        r.commands += o.interpolated ? 'n' : 'N';
        g.weather = 0;
        if (!o.interpolated) g.blend = 0.0;
    }
    if (o.defaultClimate) {
        r.commands += 'C';
        g.ownBadRain = 0.58;
    }
    if (o.snapHold) ++r.snaps;
    if (o.wetGlass) ++r.wets;
    if (o.dryGlass) ++r.drys;
    g.held = o.owns ? o.hold : -1.0;
}

DirectorInput Input(const RainSchedule& s, double minutes, const Game& g, double dt) {
    DirectorInput in;
    in.scheduleOn = true;
    in.running = true;
    in.want = Evaluate(s, minutes);
    in.outside = s.outside;
    in.gameWeather = g.weather;
    in.gameRain = g.Rain();
    in.dt = dt;
    return in;
}

RainSchedule Shower(OutsideSlots outside = OutsideSlots::Dry, const char* days = "all") {
    RainSchedule s;
    s.enabled = true;
    s.outside = outside;
    s.seed = 17;
    s.slots.push_back(*ParseSlotSpec(std::string("id=aa days=").append(days).append(" start=17:00 end=18:00 type=shower int=0.7 jit=0").c_str()));
    return s;
}

double At(int day, int hour, int minute) { return day * 1440.0 + hour * 60 + minute; }

// Runs from `from` to `to` (schedule minutes) at `scale` game seconds per real second, `dt` real seconds a step; the first step is
// the clock's first reading (a jump). `each` may change the input or the game before every step.
template <class F>
Recorder Drive(WeatherDirector& d, Game& g, const RainSchedule& s, double from, double to, double scale, double dt, F&& each) {
    Recorder r;
    bool first = true;
    for (double t = from; t < to; t += dt * scale / 60.0) {
        DirectorInput in = Input(s, t, g, dt);
        in.jumped = first;
        first = false;
        each(t, in, g);
        const DirectorOutput o = d.Step(in);
        Apply(g, o, r);
        g.Frame(dt);
    }
    return r;
}
Recorder Drive(WeatherDirector& d, Game& g, const RainSchedule& s, double from, double to, double scale = 3.0, double dt = 0.5) {
    return Drive(d, g, s, from, to, scale, dt, [](double, DirectorInput&, Game&) {});
}

} // namespace

RR_TEST(Director_ShowerFromCloudsToClearSky) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    double worstHold = 0.0, maxRain = 0.0;
    bool rainInClouds = false, rainAfter = false;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 19, 0), 3.0, 0.5, [&](double t, DirectorInput& in, Game& game) {
        if (in.want.phase == SchedulePhase::Clouds && game.Rain() > 1e-9) rainInClouds = true;
        if (t > At(0, 18, 25) && game.Rain() > 1e-9) rainAfter = true;
        if (game.held >= 0.0 && (in.want.phase == SchedulePhase::Raining)) worstHold = std::max(worstHold, std::fabs(game.held - in.want.intensity));
        maxRain = std::max(maxRain, game.Rain());
    });
    // Fair weather put at the first reading; clouds come (interpolated); the sky clears at the end (interpolated). Nothing else.
    RR_CHECK_EQ(r.commands, std::string("Nbn"));
    RR_CHECK_EQ(r.snaps, 1);
    RR_CHECK(!rainInClouds);   // clouds first, rain after
    RR_CHECK(!rainAfter);      // and none once it cleared (the hold at 0)
    RR_CHECK(maxRain > 0.4);
    RR_CHECK(worstHold < 0.05); // one step behind the schedule at most
}

RR_TEST(Director_GameTurningItsWeatherIsAnsweredAtOnce) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    int flips = 0;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 17, 50), 3.0, 0.5, [&](double t, DirectorInput& in, Game& game) {
        // The game turns fair by itself at 17:20 and again 5 real seconds later.
        if ((flips == 0 && t >= At(0, 17, 20)) || (flips == 1 && t >= At(0, 17, 20) + 5.0 * 3.0 / 60.0)) {
            game.weather = 0;
            in.gameWeather = 0;
            ++flips;
        }
    });
    // N (first reading), b (clouds), B at once at the first turn (it rains: forced), and the second turn answered too.
    RR_CHECK_EQ(r.commands, std::string("NbBB"));

    // Session e440: the game takes no notice of the interpolated clouds command for a while, the rain's start forces bad weather,
    // and 10 real seconds later the game is turned fair (its rain at 0 at once). The answer must come within kSettleS, not after
    // a 20 s gap from the forced command (e440: 9.7 s without rain).
    // (the schedule's clock at 60 game seconds a real second, as e440's 20x at 1:3: the clouds last 25 real seconds)
    constexpr double kScale = 60.0;
    auto real = [&](double minutes) { return minutes * 60.0 / kScale; };
    WeatherDirector d3;
    Game g3;
    double forcedAt = -1.0, turnAt = -1.0, answerDelay = -1.0;
    bool first = true;
    Recorder r3;
    for (double t = At(0, 16, 0); t < At(0, 17, 30); t += 0.5 * kScale / 60.0) {
        DirectorInput in = Input(s, t, g3, 0.5);
        in.jumped = first;
        first = false;
        if (forcedAt >= 0.0 && turnAt < 0.0 && in.want.phase == SchedulePhase::Raining && real(t - forcedAt) >= 10.0 && real(t - forcedAt) < 30.0) {
            turnAt = t;
            g3.weather = 0;
            g3.blend = 0.0;
            in.gameWeather = 0;
        }
        const DirectorOutput o = d3.Step(in);
        if (o.command == WeatherCommand::Bad && o.interpolated) continue; // (not taken, as in e440)
        if (o.command == WeatherCommand::Bad && turnAt < 0.0) forcedAt = t; // (the last forced one before the turn)
        if (o.command == WeatherCommand::Bad && turnAt >= 0.0 && answerDelay < 0.0) answerDelay = real(t - turnAt);
        Apply(g3, o, r3);
        g3.Frame(0.5);
    }
    RR_CHECK(forcedAt >= 0.0 && turnAt >= 0.0);
    RR_CHECK(answerDelay >= 0.0);
    RR_CHECK(answerDelay <= WeatherDirector::kSettleS + 0.5 + 1e-9); // real seconds
}

RR_TEST(Director_AGameThatKeepsTurningItIsNotAnsweredEveryTwoSeconds) {
    // Something turns the weather fair every 4 real seconds during a long rain: the first answers come quickly, then at most one
    // every kReassertGapS - no fight of a command every frame or two.
    RainSchedule s;
    s.enabled = true;
    s.seed = 5;
    s.slots.push_back(*ParseSlotSpec("id=kk days=all start=12:00 end=16:00 type=steady int=0.6 jit=0"));
    WeatherDirector d;
    Game g;
    int commands = 0;
    double lastTurn = -1.0;
    bool first = true;
    Recorder r;
    const double from = At(0, 12, 30), to = from + 5.0 * 3.0; // five real minutes at 1:3
    for (double t = At(0, 11, 0); t < to; t += 0.5 * 3.0 / 60.0) {
        DirectorInput in = Input(s, t, g, 0.5);
        in.jumped = first;
        first = false;
        if (t >= from && (lastTurn < 0.0 || (t - lastTurn) * 60.0 / 3.0 >= 4.0)) {
            lastTurn = t;
            g.weather = 0;
            in.gameWeather = 0;
        }
        const DirectorOutput o = d.Step(in);
        if (t >= from && o.command != WeatherCommand::None) ++commands;
        Apply(g, o, r);
    }
    std::printf("    300 s of the weather turned every 4 s: %d answers\n", commands);
    RR_CHECK(commands <= 2 + 300 / 20 + 1);
    RR_CHECK(commands >= 10);
}

RR_TEST(Director_DryOutsideTheSlotsEvenIfTheGameTurns) {
    RainSchedule s = Shower(OutsideSlots::Dry, "tue");
    WeatherDirector d;
    Game g;
    double rain = 0.0;
    const Recorder r = Drive(d, g, s, At(0, 10, 0), At(0, 12, 0), 3.0, 0.5, [&](double t, DirectorInput& in, Game& game) {
        if (std::fabs(t - At(0, 11, 0)) < 0.01) {
            game.weather = 1; // the game's own bad weather on a Monday without rain
            in.gameWeather = 1;
        }
        rain = std::max(rain, game.Rain());
    });
    RR_CHECK_NEAR(rain, 0.0, 1e-12); // clouds at most, never rain: the rain is held at 0
    RR_CHECK_EQ(r.commands, std::string("NN")); // fair weather asked again, at once
}

RR_TEST(Director_OutsideGameLeavesTheGamesWeather) {
    const RainSchedule s = Shower(OutsideSlots::Game);
    WeatherDirector d;
    Game g;
    bool heldWhileDry = false;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 20, 0), 3.0, 0.5, [&](double t, DirectorInput& in, Game& game) {
        if (std::fabs(t - At(0, 19, 0)) < 0.01) {
            game.weather = 1; // the game's own rain later: left alone
            in.gameWeather = 1;
        }
        if ((t < At(0, 16, 30) || t > At(0, 18, 30)) && game.held >= 0.0) heldWhileDry = true;
    });
    RR_CHECK_EQ(r.commands, std::string("bn"));
    RR_CHECK(!heldWhileDry);
}

RR_TEST(Director_OutsideGameGivesTheRainBackOnlyOnceFair) {
    // The game's own weather outside the slots: after a rain, the climate's own rain values come back only once the sky reads fair.
    // Here the game reads bad for a minute whatever it is sent: the interpolated fair weather, then a forced one 20 s later, and 20 s
    // after that the values are given back anyway (never held forever).
    const RainSchedule s = Shower(OutsideSlots::Game);
    WeatherDirector d;
    Game g;
    Recorder r;
    double niceAt = -1.0, releasedAt = -1.0;
    bool first = true;
    for (double t = At(0, 16, 0); t < At(0, 19, 0); t += 0.5 * 3.0 / 60.0) {
        DirectorInput in = Input(s, t, g, 0.5);
        in.jumped = first;
        first = false;
        if (niceAt >= 0.0 && t - niceAt < 60.0 * 3.0 / 60.0) in.gameWeather = 1; // still bad for a minute
        const DirectorOutput o = d.Step(in);
        if (o.command == WeatherCommand::Nice && niceAt < 0.0) niceAt = t;
        if (niceAt >= 0.0 && releasedAt < 0.0 && o.hold < 0.0) releasedAt = t;
        Apply(g, o, r);
    }
    RR_CHECK_EQ(r.commands, std::string("bnN"));
    RR_CHECK(niceAt > 0.0);
    RR_CHECK(releasedAt >= niceAt + 40.0 * 3.0 / 60.0 - 1e-9); // held at 0 while the sky still read bad
    RR_CHECK(releasedAt <= niceAt + 41.0 * 3.0 / 60.0);
    // With a game that takes the forced fair weather: given back as soon as it reads fair.
    WeatherDirector d2;
    Game g2;
    Recorder r2;
    niceAt = releasedAt = -1.0;
    first = true;
    double forcedAt = -1.0;
    for (double t = At(0, 16, 0); t < At(0, 19, 0); t += 0.5 * 3.0 / 60.0) {
        DirectorInput in = Input(s, t, g2, 0.5);
        in.jumped = first;
        first = false;
        const DirectorOutput o = d2.Step(in);
        if (o.command == WeatherCommand::Nice && o.interpolated) {
            niceAt = t;
            continue; // the interpolated one not taken (e440-e442)
        }
        if (o.command == WeatherCommand::Nice) forcedAt = t;
        if (forcedAt >= 0.0 && releasedAt < 0.0 && o.hold < 0.0) releasedAt = t;
        Apply(g2, o, r2);
    }
    RR_CHECK(niceAt > 0.0 && forcedAt > niceAt);
    RR_CHECK_NEAR((forcedAt - niceAt) * 60.0 / 3.0, WeatherDirector::kSettleInterpolatedS, 0.6);
    RR_CHECK(releasedAt > forcedAt && (releasedAt - forcedAt) * 60.0 / 3.0 <= 1.0);
}

RR_TEST(Director_ACommandTheGameIgnoredIsSentAgainForced) {
    // Dry hours (no rain due): the game ignores the first command. It is sent again, forced, after kSettleS - never an endless row
    // of interpolated commands (e440 showed the game restarting its transition at each one).
    const RainSchedule s = Shower(OutsideSlots::Dry, "tue");
    WeatherDirector d;
    Game g;
    g.weather = 1;
    std::string sent;
    bool first = true;
    for (double t = At(0, 10, 0); t < At(0, 12, 0); t += 0.5 * 3.0 / 60.0) {
        DirectorInput in = Input(s, t, g, 0.5);
        in.jumped = first;
        first = false;
        const DirectorOutput o = d.Step(in);
        if (o.command == WeatherCommand::Nice) {
            sent += o.interpolated ? 'n' : 'N';
            if (!o.interpolated && !first && sent.size() > 1) g.weather = 0; // a forced one the game takes
        }
    }
    RR_CHECK_EQ(sent, std::string("NN")); // the jump's (forced; ignored here), then forced again, taken
}

RR_TEST(Director_NothingInMultiplayer) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 19, 0), 3.0, 0.5, [](double, DirectorInput& in, Game&) { in.multiplayer = true; });
    RR_CHECK(r.commands.empty());
    RR_CHECK(g.held < 0.0);
    // Multiplayer appearing in the middle of a rain the schedule brought: still nothing sent.
    WeatherDirector d2;
    Game g2;
    const Recorder r2 = Drive(d2, g2, s, At(0, 16, 0), At(0, 19, 0), 3.0, 0.5,
                              [](double t, DirectorInput& in, Game&) { in.multiplayer = t >= At(0, 17, 30); });
    RR_CHECK_EQ(r2.commands, std::string("Nb"));
    RR_CHECK(g2.held < 0.0);
}

RR_TEST(Director_NothingWhilePaused) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    double heldDuringPause = -2.0;
    bool changed = false;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 17, 30), 3.0, 0.5, [&](double t, DirectorInput& in, Game& game) {
        if (t >= At(0, 16, 20) && t < At(0, 16, 50)) { // the clouds' start falls inside the pause
            in.running = false;
            if (heldDuringPause == -2.0) heldDuringPause = game.held;
            else if (game.held != heldDuringPause) changed = true;
        }
    });
    RR_CHECK(!changed);
    RR_CHECK_EQ(r.commands, std::string("Nb")); // the clouds asked for only once the game runs again
}

RR_TEST(Director_JumpIntoTheRainAndOutOfIt) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    Recorder r;
    DirectorInput in = Input(s, At(0, 12, 0), g, 0.5);
    in.jumped = true;
    Apply(g, d.Step(in), r);
    in = Input(s, At(0, 17, 30), g, 0.5); // asleep until the middle of the shower
    in.jumped = true;
    in.jumpMinutes = 330;
    const DirectorOutput o = d.Step(in);
    Apply(g, o, r);
    RR_CHECK(o.snapHold);
    RR_CHECK(o.wetGlass);
    RR_CHECK_NEAR(o.hold, in.want.intensity, 1e-12);
    RR_CHECK(g.Rain() > 0.1); // raining at once
    in = Input(s, At(0, 23, 0), g, 0.5); // and on to the night
    in.jumped = true;
    in.jumpMinutes = 330;
    const DirectorOutput o2 = d.Step(in);
    Apply(g, o2, r);
    RR_CHECK(o2.dryGlass);
    RR_CHECK_EQ(r.commands, std::string("NBN"));
}

RR_TEST(Director_SwitchedOffDuringItsRainEndsItGently) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 17, 40), 3.0, 0.5,
                             [](double t, DirectorInput& in, Game&) { in.scheduleOn = t < At(0, 17, 30); });
    RR_CHECK_EQ(r.commands, std::string("Nbn"));
    RR_CHECK(g.held < 0.0); // the game's own rain values back
    RR_CHECK(!d.Active());
    // Switched off while paused: fair weather once the game runs again.
    WeatherDirector d2;
    Game g2;
    const Recorder r2 = Drive(d2, g2, s, At(0, 16, 0), At(0, 17, 40), 3.0, 0.5, [](double t, DirectorInput& in, Game&) {
        in.scheduleOn = t < At(0, 17, 30);
        in.running = !(t >= At(0, 17, 29) && t < At(0, 17, 35));
    });
    RR_CHECK_EQ(r2.commands, std::string("Nbn"));
}

RR_TEST(Director_APlayersOverrideIsLeftAlone) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 17, 40), 3.0, 0.5, [](double t, DirectorInput& in, Game&) {
        if (t >= At(0, 17, 30)) {
            in.scheduleOn = false;
            in.playerOverride = true;
        }
    });
    RR_CHECK_EQ(r.commands, std::string("Nb")); // no fair weather sent over the player's choice
}

RR_TEST(Director_WithoutTheHoldBadWeatherOnlyWhileItRains) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    g.ownBadRain = 0.0; // a region whose climate has no rain
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(1, 19, 0), 3.0, 0.5, [](double, DirectorInput& in, Game&) { in.holdAvailable = false; });
    // Each day: bad weather when the rain starts (at once: it should rain now), the default climate once after 8 s without rain,
    // fair weather when it ends. The second day's rain comes in the default climate the first one asked for.
    RR_CHECK_EQ(r.commands, std::string("NBCnBn"));
}

RR_TEST(Director_AnInterpolatedChangeTheGameIgnoredDoesNotHoldTheRainBack) {
    // On the road (19): the clouds last 25 game minutes, 79 real seconds. The game takes no notice of `g_set_weather 1 i` (sessions
    // e440-e442): bad weather is sent forced kSettleInterpolatedS later - the sky closed long before the rain. And with the clouds
    // squeezed (e441: 5.5 real seconds of them), forced as soon as the rain is due.
    const RainSchedule s = Shower();
    for (double scale : {19.0, 300.0}) {
        WeatherDirector d;
        Game g;
        double softAt = -1.0, forcedAt = -1.0;
        Recorder r;
        bool first = true;
        for (double t = At(0, 16, 0); t < At(0, 17, 30); t += 0.25 * scale / 60.0) {
            DirectorInput in = Input(s, t, g, 0.25);
            in.jumped = first;
            first = false;
            const DirectorOutput o = d.Step(in);
            if (o.command == WeatherCommand::Bad && o.interpolated) {
                softAt = t;
                continue; // ignored by this game
            }
            if (o.command == WeatherCommand::Bad && forcedAt < 0.0) forcedAt = t;
            Apply(g, o, r);
        }
        const double cloudsAt = At(0, 17, 0) - ShapeOf(RainKind::Shower).cloudsBefore, rainAt = At(0, 17, 0);
        RR_CHECK(softAt >= cloudsAt && forcedAt > softAt);
        const double expected = std::min(cloudsAt + WeatherDirector::kSettleInterpolatedS * scale / 60.0, rainAt);
        RR_CHECK_NEAR(forcedAt, expected, (WeatherDirector::kSettleS + 0.5) * scale / 60.0);
    }
}

RR_TEST(Director_ForcedOnlyAsThePluginRunsIt) {
    // The plugin's setting (SetInterpolated(false), after e440-e442): the sky closes at once when the clouds begin, the rain follows
    // the shape, the sky opens at once when the clearing ends.
    const RainSchedule s = Shower();
    WeatherDirector d;
    d.SetInterpolated(false);
    Game g;
    bool rainInClouds = false;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 19, 0), 3.0, 0.5, [&](double, DirectorInput& in, Game& game) {
        if (in.want.phase == SchedulePhase::Clouds && game.Rain() > 1e-9) rainInClouds = true;
    });
    RR_CHECK_EQ(r.commands, std::string("NBN"));
    RR_CHECK(!rainInClouds);
}

RR_TEST(Director_SwitchedOnInTheMiddleOfARainRainsAtOnce) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    DirectorInput in = Input(s, At(0, 17, 20), g, 0.5); // no jump: the schedule switched on with the game running
    const DirectorOutput o = d.Step(in);
    RR_CHECK(o.command == WeatherCommand::Bad);
    RR_CHECK(!o.interpolated);
    RR_CHECK(!o.snapHold);
}

RR_TEST(Director_NoConsoleNoControl) {
    const RainSchedule s = Shower();
    WeatherDirector d;
    Game g;
    const Recorder r = Drive(d, g, s, At(0, 16, 0), At(0, 19, 0), 3.0, 0.5, [](double, DirectorInput& in, Game&) { in.console = false; });
    RR_CHECK(r.commands.empty());
    RR_CHECK(g.held < 0.0);
}

RR_TEST(Director_AWeekOfRainSendsFewCommands) {
    RainSchedule s;
    s.enabled = true;
    s.seed = 99;
    s.slots.push_back(*ParseSlotSpec("id=w1 days=weekdays start=07:00 end=09:00 type=drizzle int=0.1 jit=45"));
    s.slots.push_back(*ParseSlotSpec("id=w2 days=all start=16:30 end=17:30 type=shower int=0.7 jit=60 djit=20 chance=60"));
    s.slots.push_back(*ParseSlotSpec("id=w3 days=sat start=13:00 end=15:00 type=storm int=0.95 jit=30"));
    int events = 0;
    for (int day = 0; day < 7; ++day)
        for (int i = 0; i < 3; ++i)
            if (SlotOnDay(s.slots[static_cast<size_t>(i)], day) && DrawEvent(s.slots[static_cast<size_t>(i)], i, s.seed, day).happens) ++events;
    WeatherDirector d;
    Game g;
    int flips = 0;
    // On the road (19), the game turning its weather by itself every 3 game hours.
    const Recorder r = Drive(d, g, s, 0.0, 7.0 * 1440.0, 19.0, 0.25, [&](double t, DirectorInput& in, Game& game) {
        const int slot = static_cast<int>(t / 180.0);
        if (slot > flips) {
            flips = slot;
            game.weather = game.weather ? 0 : 1;
            in.gameWeather = game.weather;
        }
    });
    const int sent = static_cast<int>(r.commands.size());
    std::printf("    %d rains, %d turns of the game, %d commands\n", events, flips, sent);
    RR_CHECK(sent <= 1 + 2 * events + flips);
}
