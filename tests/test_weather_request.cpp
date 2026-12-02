#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "simulation/weather_request.h"

using rr::sim::WeatherRequest;

namespace {

// The game, modelled on what sessions 148a-149c measured: two weathers (nice, bad); the rain of bad weather is the climate's -
// none in the region's climate of the user's save, 0.58 in the default one - and is there within a second.
struct Game {
    double regionRain = 0.6, defaultRain = 0.58;
    bool bad = false, defaultClimate = false;
    double rain = 0.0;
    void Frame(double dt) {
        const double target = bad ? (defaultClimate ? defaultRain : regionRain) : 0.0;
        rain += (target - rain) * (1.0 - std::exp(-dt / 0.3));
    }
    void Take(WeatherRequest::Command c) {
        if (c == WeatherRequest::Command::BadWeather) bad = true;
        if (c == WeatherRequest::Command::DefaultClimate) defaultClimate = true;
    }
};

// Runs the request for `seconds` of game time at 60 frames a second; returns the commands asked on the way (B bad weather, C
// the default climate).
std::string Run(WeatherRequest& w, Game& g, double seconds, bool readable = true, bool paused = false) {
    std::string asked;
    const double dt = 1.0 / 60.0;
    for (double t = 0.0; t < seconds; t += dt) {
        if (!paused) g.Frame(dt);
        const WeatherRequest::Ask a = w.Step(paused ? 0.0 : dt, readable ? g.rain : -1.0);
        if (a.command != WeatherRequest::Command::None) {
            g.Take(a.command);
            asked += a.command == WeatherRequest::Command::BadWeather ? 'B' : 'C';
        }
    }
    return asked;
}

} // namespace

RR_TEST(WeatherRequest_BadWeatherRainsAndNothingMoreIsAsked) {
    // A preset sent `g_set_weather 1` itself and the climate rains (the test save: 0.56 to 0.94 within a second).
    Game g;
    g.bad = true;
    WeatherRequest w;
    w.Start(true);
    RR_CHECK(Run(w, g, 60.0).empty());
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
    RR_CHECK(!w.ViaClimate());
}

RR_TEST(WeatherRequest_ManualRainAsksForBadWeatherItself) {
    // The manual rain source: no preset was clicked, the game's weather is nice. Bad weather is asked for once, and it rains.
    Game g;
    WeatherRequest w;
    w.Start(false);
    const std::string asked = Run(w, g, 60.0);
    RR_CHECK(asked == "B");
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
}

RR_TEST(WeatherRequest_ARegionWithNoRainTakesTheDefaultClimate) {
    // The user's save (sessions 149a-149c): bad weather set and the game's rain at 0.00, whatever the skybox; `g_set_climate
    // default` put it at 0.58 within a second. Six seconds of game time after the bad weather the default climate is asked for.
    Game g;
    g.regionRain = 0.0;
    g.bad = true;
    WeatherRequest w;
    w.Start(true);
    RR_CHECK(Run(w, g, 5.5).empty());
    const std::string asked = Run(w, g, 30.0);
    std::printf("    asked: %s; the game's rain %.2f\n", asked.c_str(), g.rain);
    RR_CHECK(asked == "C");
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
    RR_CHECK(w.ViaClimate());
    RR_CHECK(g.rain > 0.5);
}

RR_TEST(WeatherRequest_TheRegionsClimateComingBackIsUndoneAtOnce) {
    // The user, 2026-11-18, in Iceland with the manual rain: "ela vai diminuindo de valor" - every few minutes the game went back to
    // the region's climate (no rain in its bad weather), its rain faded to 0 and only then was the ladder begun again. With the climate
    // followed, the default climate is asked again on the frame the game leaves it, and the rain never falls under 0.4.
    Game g;
    g.regionRain = 0.0;
    g.bad = true;
    WeatherRequest w;
    w.Start(true);
    const double dt = 1.0 / 60.0;
    std::string asked;
    double least = 1.0;
    int backs = 0;
    for (double t = 0.0; t < 600.0; t += dt) {
        // (the game goes back to the region's climate at 3 and 7 minutes)
        if ((t >= 180.0 && t < 180.0 + dt) || (t >= 420.0 && t < 420.0 + dt)) g.defaultClimate = false;
        g.Frame(dt);
        const std::uintptr_t climate = g.defaultClimate ? 0x2000 : 0x1000;
        const WeatherRequest::Ask a = w.Step(dt, g.rain, climate);
        if (a.climateBack) ++backs;
        if (a.command != WeatherRequest::Command::None) {
            g.Take(a.command);
            asked += a.command == WeatherRequest::Command::BadWeather ? 'B' : 'C';
        }
        if (t > 20.0) least = std::min(least, g.rain);
    }
    std::printf("    asked: %s, back %d times; the game's rain at least %.2f after 20 s\n", asked.c_str(), backs, least);
    RR_CHECK(asked == "CCC");
    RR_CHECK(backs == 2);
    RR_CHECK(least > 0.4);
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
    // A climate that is not known (0) changes nothing: the old ladder.
    Game h;
    h.regionRain = 0.0;
    h.bad = true;
    WeatherRequest v;
    v.Start(true);
    RR_CHECK(Run(v, h, 30.0) == "C");
}

RR_TEST(WeatherRequest_ABlendBackToTheRegionIsCaughtWhileItFalls) {
    // The user's session of 2026-11-18 13:07: the game blends back into the region's climate over minutes and its climate's address
    // changes only at the end, the rain already at 0.00. The fall itself asks the default climate again: the rain stays above 0.4.
    Game g;
    g.regionRain = 0.0;
    g.bad = true;
    WeatherRequest w;
    w.Start(true);
    const double dt = 1.0 / 60.0;
    std::string asked;
    double least = 1.0, blend = 0.0; // 0: the default climate's rain, 1: the region's
    bool blending = false;
    for (double t = 0.0; t < 400.0; t += dt) {
        if (t >= 180.0 && t < 180.0 + dt) blending = true; // the game starts back toward the region's climate (60 s blend)
        if (blending) blend = std::min(blend + dt / 60.0, 1.0);
        g.Frame(dt);
        const double rain = g.rain * (1.0 - blend);
        const std::uintptr_t climate = blend >= 1.0 ? 0x1000 : 0x2000; // (its address changes only at the end)
        const WeatherRequest::Ask a = w.Step(dt, rain, climate);
        if (a.command != WeatherRequest::Command::None) {
            g.Take(a.command);
            asked += a.command == WeatherRequest::Command::BadWeather ? 'B' : 'C';
            if (a.command == WeatherRequest::Command::DefaultClimate) blending = false, blend = 0.0;
        }
        if (t > 20.0) least = std::min(least, rain);
    }
    std::printf("    asked: %s; the game's rain at least %.2f after 20 s\n", asked.c_str(), least);
    RR_CHECK(asked == "CC");
    RR_CHECK(least > 0.4);
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
}

RR_TEST(WeatherRequest_NoRainAnywhereEndsQuietly) {
    // A weather set whose default climate has no rain either: both rungs, 6 s each, then nothing more - however long it lasts.
    Game g;
    g.regionRain = g.defaultRain = 0.0;
    WeatherRequest w;
    w.Start(false);
    RR_CHECK(Run(w, g, 30.0) == "BC");
    RR_CHECK(w.GetState() == WeatherRequest::State::NoRain);
    RR_CHECK(Run(w, g, 300.0).empty());
}

RR_TEST(WeatherRequest_RainThatStopsStartsTheLadderAgain) {
    // It rained by the default climate; then the game goes back to the region's climate (dry) by itself. After 5 s without rain
    // the ladder runs again at once - bad weather, then the default climate. A second time it waits until half a minute has
    // passed since the last ladder began.
    Game g;
    g.regionRain = 0.0;
    WeatherRequest w;
    w.Start(false);
    RR_CHECK(Run(w, g, 20.0) == "BC");
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
    g.defaultClimate = false; // the game's own change
    const std::string asked = Run(w, g, 16.0);
    std::printf("    after the game left the default climate: asked %s, rain %.2f\n", asked.c_str(), g.rain);
    // (since 2026-11-18 the fall of its rain asks the default climate again at once - kFallShare, kFallS -, not the ladder after 5 s
    // without rain; a second leave 16 s later is caught as fast: the last ask over kClimateAgainS ago)
    RR_CHECK(asked == "C");
    RR_CHECK(g.rain > 0.5);
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
    g.defaultClimate = false; // and again, 16 s after that ask
    RR_CHECK(Run(w, g, 10.0) == "C");
    RR_CHECK(g.rain > 0.5);
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining);
    // Rain that stops where no climate is to blame (bad weather rained by itself, then nice weather): the ladder, as before.
    Game h;
    WeatherRequest v;
    v.Start(false);
    RR_CHECK(Run(v, h, 10.0) == "B");
    h.bad = false;
    RR_CHECK(Run(v, h, 8.0) == "B");
}

RR_TEST(WeatherRequest_AReadingWhileTheSaveLoadsIsNotRain) {
    // Session 149d, the user's save: the request wanted from the first frame; while the save loads (the game stands still) its
    // rain reads 0.43, the rain the save was written in; once the world runs it fades within a second or two and the region's
    // climate has none. Nothing may be taken from the loading; the fading rain may be believed for a moment, but then the
    // ladder runs at once, and the rain is there well within half a minute of the load.
    Game g;
    g.regionRain = 0.0;
    g.bad = true;
    g.rain = 0.43;
    WeatherRequest w;
    w.Start(false);
    RR_CHECK(Run(w, g, 6.0, true, true).empty()); // loading
    RR_CHECK(w.GetState() == WeatherRequest::State::BadWeather);
    std::string asked;
    double t = 0.0;
    for (; t < 60.0 && !(w.GetState() == WeatherRequest::State::Raining && w.ViaClimate()); t += 0.5) asked += Run(w, g, 0.5);
    std::printf("    rain by the default climate %.1f s after the world ran (asked %s)\n", t, asked.c_str());
    RR_CHECK(w.GetState() == WeatherRequest::State::Raining && w.ViaClimate());
    RR_CHECK(t <= 20.0);
    RR_CHECK(g.rain > 0.5);
    // The same with a rain that holds for a while after the load (it is believed, then seen gone): still well within the half minute.
    Game h;
    h.regionRain = 0.0;
    h.bad = true;
    WeatherRequest v;
    v.Start(false);
    double u = 0.0;
    for (; u < 60.0 && !(v.GetState() == WeatherRequest::State::Raining && v.ViaClimate()); u += 0.5) {
        if (u < 4.0) h.rain = 0.43; // the save's rain, held for 4 s by the game before its climate takes over
        Run(v, h, 0.5);
    }
    std::printf("    ... and with the save's rain held for 4 s: %.1f s\n", u);
    RR_CHECK(u <= 25.0);
}

RR_TEST(WeatherRequest_PausedOrUnreadableNothingIsAskedFor) {
    // The game paused (its weather stands still): no time counts, however long. Its rain not readable: nothing can be checked.
    Game g;
    g.regionRain = 0.0;
    g.bad = true;
    WeatherRequest w;
    w.Start(true);
    RR_CHECK(Run(w, g, 120.0, true, true).empty());
    RR_CHECK(w.GetState() == WeatherRequest::State::BadWeather);
    RR_CHECK(Run(w, g, 120.0, false, false).empty());
    RR_CHECK(Run(w, g, 20.0) == "C");
    // Rain no longer wanted: the request ends.
    w.Stop();
    g.defaultClimate = false;
    RR_CHECK(Run(w, g, 120.0).empty());
}

namespace {

// The game with its bad weather factor (`g_bad_weather_factor`): at 0 - the Clear and Cloudy presets - it rolls a bad weather it was
// asked for back to nice weather after a while (the user's report of 2026-11-17: the game's rain back to 0 by itself, the sky
// changing); at 1 it keeps it.
struct RollingGame : Game {
    double factor = 0.0, badFor = 0.0;
    int rollsBack = 0;
    void Frame(double dt) {
        if (bad) {
            badFor += dt;
            if (factor <= 0.0 && badFor > 10.0) {
                bad = false;
                badFor = 0.0;
                ++rollsBack;
            }
        } else {
            badFor = 0.0;
        }
        Game::Frame(dt);
    }
};

// The plugin's glue around the request with the Clear preset on and the manual rain wanted (Plugin::OnPresent): with `hold`, the
// manual rain holds the weather (sim::ManualWeatherHold); without it, as before. Returns the bad weathers asked.
int RunManualOverClear(RollingGame& g, double seconds, bool hold, rr::sim::ManualWeatherHold& h) {
    WeatherRequest w;
    w.Start(false);
    int asked = 0;
    const double dt = 1.0 / 60.0;
    for (double t = 0.0; t < seconds; t += dt) {
        if (hold && h.Step(rr::sim::ManualWeatherHold::Holds(true, true, false, false, false)) == rr::sim::ManualWeatherHold::Change::Take) g.factor = 1.0;
        g.Frame(dt);
        const WeatherRequest::Ask a = w.Step(dt, g.rain);
        if (a.command == WeatherRequest::Command::BadWeather) ++asked;
        g.Take(a.command);
    }
    return asked;
}

} // namespace

RR_TEST(ManualWeatherHold_ManualRainOverClearNoLongerLoops) {
    // Before: the Clear preset's factor 0 rolled the asked bad weather away, the request asked again - the loop.
    {
        RollingGame g;
        rr::sim::ManualWeatherHold h;
        const int asked = RunManualOverClear(g, 180.0, false, h);
        RR_CHECK(g.rollsBack >= 3);
        RR_CHECK(asked >= 3);
    }
    // Now: the manual rain holds the weather (factor 1): bad weather asked once, kept, raining at the end.
    {
        RollingGame g;
        rr::sim::ManualWeatherHold h;
        const int asked = RunManualOverClear(g, 180.0, true, h);
        RR_CHECK(g.rollsBack == 0);
        RR_CHECK(asked == 1);
        RR_CHECK(g.rain > 0.5);
        RR_CHECK(h.Holding());
    }
}

RR_TEST(ManualWeatherHold_PresetsWaitAndComeBack) {
    using H = rr::sim::ManualWeatherHold;
    H h;
    // Nobody holds: any preset sends its weather.
    RR_CHECK(h.PresetSendsWeather(false));
    RR_CHECK(h.PresetSendsWeather(true));
    // Held by the manual rain: a fair preset waits (its nice weather was the loop), a rainy one goes out (it keeps bad weather itself).
    RR_CHECK(h.Step(H::Holds(true, true, false, false, false)) == H::Change::Take);
    RR_CHECK(h.Step(H::Holds(true, true, false, false, false)) == H::Change::None);
    RR_CHECK(!h.PresetSendsWeather(false));
    RR_CHECK(h.PresetSendsWeather(true));
    // The manual rain switched off: the weather handed back once (the preset's own again).
    RR_CHECK(h.Step(H::Holds(true, false, false, false, false)) == H::Change::HandBack);
    RR_CHECK(h.Step(H::Holds(true, false, false, false, false)) == H::Change::None);
    // Never held: the plugin off, a rainy preset (with the weather control on), the schedule's weather, multiplayer. The weather control
    // itself is not asked: off, the manual rain drives the game's rain all the same (2026-11-17).
    RR_CHECK(!H::Holds(false, true, false, false, false));
    RR_CHECK(!H::Holds(true, true, true, false, false));
    RR_CHECK(!H::Holds(true, true, false, true, false));
    RR_CHECK(!H::Holds(true, true, false, false, true));
}

RR_TEST(ManualRainWanted_HasAMargin) {
    using rr::sim::ManualRainWanted;
    // Off: on only from 0.05.
    RR_CHECK(!ManualRainWanted(false, 0.04));
    RR_CHECK(ManualRainWanted(false, 0.05));
    // On: stays on down to 0.03 - a slider dragged across 0.05 no longer turns the game's weather on and off.
    RR_CHECK(ManualRainWanted(true, 0.04));
    RR_CHECK(ManualRainWanted(true, 0.03));
    RR_CHECK(!ManualRainWanted(true, 0.029));
    // Dragged back and forth across 0.05: one change each way at most.
    bool on = false;
    int changes = 0;
    for (double v : {0.02, 0.049, 0.051, 0.048, 0.052, 0.047, 0.051, 0.02}) {
        const bool now = ManualRainWanted(on, v);
        changes += now != on ? 1 : 0;
        on = now;
    }
    RR_CHECK(changes == 2);
}
