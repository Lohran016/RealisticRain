#pragma once
// What the rain schedule asks of the game, frame by frame (the design notes, section 6.5).
//
// The game is driven by what was measured and validated on 2026-11-10: `g_set_weather 1` (bad weather) closes the sky, and the
// game's rain intensity is held where the game takes it from (GameMemory::HoldBadWeatherRain, every rain value of the climate's
// bad weather). So:
//  - clouds before a rain: bad weather, rain held at 0 - the sky closes first;
//  - the rain: bad weather, rain held at the schedule's shape of that moment;
//  - clearing after it: bad weather, rain 0; then fair weather;
//  - outside the slots (OutsideSlots::Dry, the user's choice): fair weather and the rain held at 0, so that the game turning its
//    weather by itself brings clouds and never rain; with OutsideSlots::Game the game's weather is left alone.
// Without the hold (another game version) bad weather rains at the game's own strength: bad weather is asked only while the
// schedule rains, and where none comes the default climate once, the last resort the old ladder (WeatherRequest) used.
// The game turning its weather against the schedule is answered from its weather field, not after the rain is gone; a jump of the
// clock (sleep, ferry, load) puts the weather of the new moment at once. Never anything in multiplayer.
// No game state here: tests/test_weather_director.cpp drives it with a modelled game.

#include "simulation/rain_schedule.h"

namespace rr::sim {

enum class WeatherCommand : int { None = 0, Nice, Bad }; // `g_set_weather 0`, `g_set_weather 1`

struct DirectorInput {
    bool scheduleOn = false;    // the schedule is switched on (and the plugin), and no override of the player's stands
    bool playerOverride = false; // ... off because the player chose a weather by hand for now: what the player chose is left alone
    bool multiplayer = false;   // TruckersMP or the game's own Convoy: nothing is sent, nothing held
    bool console = true;        // console commands can be sent
    bool running = false;       // the world runs and its weather can be read (not paused, loading or in a menu)
    bool holdAvailable = true;  // the game's rain intensity can be held
    bool jumped = false;        // the schedule's clock jumped at this step (sleep, ferry, train, a load, the first reading)
    double jumpMinutes = 0.0;
    ScheduleState want;         // the schedule now (Evaluate)
    OutsideSlots outside = OutsideSlots::Dry;
    int gameWeather = -1;       // the game's weather: 0 fair, odd bad, negative unknown
    double gameRain = -1.0;     // the game's rain intensity, negative unknown
    double dt = 0.0;            // real seconds since the last step
};

struct DirectorOutput {
    bool owns = false;                       // the schedule drives the game's weather now (the other weather code stands aside)
    WeatherCommand command = WeatherCommand::None;
    bool interpolated = false;               // with the game's " i": an interpolated change (measured in stage 0b of the plan)
    bool defaultClimate = false;             // `g_set_climate default` (no hold, no rain in bad weather)
    double hold = -1.0;                      // the game's rain to hold, 0..1; negative: let go
    bool snapHold = false;                   // straight to it (a jump), not at the usual rate
    double holdRate = 0.15;                  // per real second otherwise
    bool wetGlass = false, dryGlass = false; // the glass as it would be after the jump (the water side builds these: plan stage 5)
    const char* reason = nullptr;            // why a command goes out (the log)
};

class WeatherDirector {
public:
    static constexpr double kReassertGapS = 20.0;      // a command again for the same weather at most this often (from the third)
    static constexpr double kSettleS = 2.0;            // after a forced command, the game's field is trusted after this (e440)
    static constexpr double kSettleInterpolatedS = 20.0; // ... after an interpolated one, then sent forced (e440-e442: never taken)
    static constexpr double kNoRainS = 8.0;            // without the hold: bad weather and no rain this long -> default climate
    static constexpr double kHoldRate = 0.15;          // rain per real second the hold moves at (a storm rises in ~6 s on the road)

    DirectorOutput Step(const DirectorInput& in);
    void Reset() { *this = WeatherDirector{}; }
    // The game's " i" flag for phase changes. The plugin turns it off (sessions e440-e442: the game took no `g_set_weather 1 i`
    // within 25 to 122 s and the sky did not change); kept for a daytime measurement.
    void SetInterpolated(bool on) { interpolated_ = on; }

    WeatherCommand Asserted() const { return asserted_; }
    bool Active() const { return active_; }

private:
    bool active_ = false;           // owned the weather at the last step
    bool owedNice_ = false;         // let go during its rain while nothing could be sent: fair weather at the first chance
    bool interpolated_ = true;
    WeatherCommand asserted_ = WeatherCommand::None; // the weather last asked for
    bool lastWasInterpolated_ = false;
    double sinceCommand_ = 1e9;     // real seconds since the last command
    double noRainFor_ = 0.0;
    bool climateAsked_ = false;     // the default climate asked for in this rain
    int reasserts_ = 0;             // answers to the game turning its weather, in a row (less than a minute apart)
    bool agreed_ = false;           // the game's field has read the last command since it was sent
    double agreedFor_ = 0.0;        // ... for this long (real seconds)
    bool releasePending_ = false;   // OutsideSlots::Game: fair weather asked for, the rain values not given back until it reads fair
    double lastHold_ = -1.0;
};

} // namespace rr::sim
