#pragma once
// Rain asked of the game, and checked.
//
// The Rain and Storm presets, and the manual rain source, want the game itself to rain: its drops in the air and its sound,
// not only the plugin's water on the glass. The game is asked with console commands, and what they give depends on the weather
// set in use and on the place. Measured on 2026-11-10, Euro Truck Simulator 2 1.62 with the PNG weather mods (sessions 148a-148d
// in the test save, 149a-149c in the user's own):
//  - `g_set_weather <n>` knows two weathers, nice (even n) and bad (odd n): every odd index reads back as weather 1. Where the
//    climate has rain, the game's rain intensity is there within a second (0.56 to 0.94; ten bad weathers in a row all rained).
//  - `g_set_skybox <n>` changes how hard it rains (0.72 -> 0.56) and never whether.
//  - In the user's save - parked in a region whose climate, in that weather set, has no rain - bad weather left the game's rain
//    at 0.00 with every one of twenty skyboxes and after going to nice weather and back; the rain probability at 100 % made no
//    difference. The glass got the plugin's water (manual intensity) while nothing fell and nothing sounded: "mesmo no modo
//    storm não faz o som da chuva e nem da pra ver as gotas". `g_set_climate default` put the game's rain at 0.58 within a second.
//
// So a request is a short ladder, each rung given a few seconds of game time: bad weather; then the default climate; then
// nothing more (the game has no rain to give, and the log says so). Rain that came and stops later (the game went back to the
// region's climate, or its weather turned by itself) starts the ladder again: the first time at once, after that not more
// often than every half minute.
//
// A reading is not yet rain. Session 149d (the user's save, loaded with the request already wanted): while the save loaded the
// game's rain read 0.43 - the rain the save was written in - and was 0.00 once the world ran. The request took the 0.43 for its
// answer and looked again only half a minute later: the rain came 36 s after the load. So rain counts once it has lasted
// kHoldS of running game time, and nothing at all happens while the game stands still (loading, paused: dt 0).
// No game state here: tests/test_weather_request.cpp drives it with a modelled game.

#include <algorithm>
#include <cstdint>

namespace rr::sim {

class WeatherRequest {
public:
    enum class State { Idle, BadWeather, DefaultClimate, Raining, NoRain };
    enum class Command { None, BadWeather, DefaultClimate }; // `g_set_weather 1`, `g_set_climate default`
    struct Ask {
        Command command = Command::None;
        bool changed = false;     // the state changed in this step (for the log)
        bool climateBack = false; // the default climate asked again: the game went back to another climate (for the log)
    };

    static constexpr double kWaitS = 6.0;    // game seconds a rung is given to show rain (it shows within one)
    static constexpr double kHoldS = 1.5;    // game seconds the rain must last before it counts
    static constexpr double kRaining = 0.05; // the game's rain intensity (0..1) from which it rains
    static constexpr double kGoneS = 5.0;    // game seconds under it before rain that had come counts as gone
    static constexpr double kAgainS = 30.0;  // game seconds between two ladders, from the second restart on
    // The rain via the default climate and the game back in another one (the region's, whose bad weather has no rain): the default
    // climate asked again at once, not after the rain has faded out (the user, 2026-11-18, in Iceland with the manual rain: "ela vai
    // diminuindo de valor" - the game went back to the region's climate every few minutes, its rain fell to 0 and only then was the
    // ladder begun again: 5 s under 0.05, 6 s of bad weather, 1.5 s of rain to count). Not more often than every kClimateAgainS; the
    // climate seen kClimateSettleS after an ask is the one the rain comes from.
    static constexpr double kClimateAgainS = 10.0;
    static constexpr double kClimateSettleS = 2.0;
    // The game blends into the other climate over minutes and its climate's address changes only at the end (the user's session of
    // 2026-11-18 13:07: the address changed with its rain already at 0.00): the rain falling under kFallShare of the most it reached since
    // the last ask, for kFallS of game time, asks the default climate again too.
    static constexpr double kFallShare = 0.8;
    static constexpr double kFallS = 1.0;

    // Rain is wanted from now on. `sentBadWeather`: the caller has just sent `g_set_weather 1` itself (a preset's commands).
    void Start(bool sentBadWeather) {
        Ladder(sentBadWeather);
        restarts_ = 0;
    }
    void Stop() { state_ = State::Idle; }

    // One frame: game time passed (0 while the game is paused or loading: its weather stands still, and nothing is done) and
    // the game's own rain intensity (negative: it cannot be read - nothing can be checked, and nothing is asked).
    // `climate`: the game's climate of the moment as an opaque id (0: not known - nothing follows it).
    Ask Step(double dt, double gameRain, std::uintptr_t climate = 0) {
        Ask ask;
        if (state_ == State::Idle || gameRain < 0.0 || dt <= 0.0) return ask;
        dt = std::min(dt, 0.5);
        sinceLadder_ += dt;
        sinceClimateAsk_ += dt;
        const bool rains = gameRain >= kRaining;
        held_ = rains ? held_ + dt : 0.0;
        switch (state_) {
        case State::BadWeather:
            if (held_ >= kHoldS) return Enter(State::Raining, ask);
            if (rains) return ask; // it may be raining already: seen first, nothing asked meanwhile
            if (send_) {
                send_ = false;
                ask.command = Command::BadWeather;
                return ask;
            }
            waited_ += dt;
            if (waited_ < kWaitS) return ask;
            waited_ = 0.0;
            viaClimate_ = true;
            rainClimate_ = 0;
            sinceClimateAsk_ = 0.0;
            peak_ = 0.0;
            falling_ = 0.0;
            ask.command = Command::DefaultClimate;
            return Enter(State::DefaultClimate, ask);
        case State::DefaultClimate:
            if (held_ >= kHoldS) return Enter(State::Raining, ask);
            if (rains) return ask;
            waited_ += dt;
            if (waited_ < kWaitS) return ask;
            return Enter(State::NoRain, ask);
        case State::Raining: {
            // (via the default climate: the climate it rains in, and the game going back to another)
            if (viaClimate_) {
                peak_ = std::max(peak_, gameRain);
                falling_ = peak_ >= kRaining && gameRain < kFallShare * peak_ ? falling_ + dt : 0.0;
                if (climate != 0 && rainClimate_ == 0 && sinceClimateAsk_ >= kClimateSettleS) rainClimate_ = climate;
                const bool left = climate != 0 && rainClimate_ != 0 && climate != rainClimate_;
                if ((left || falling_ >= kFallS) && sinceClimateAsk_ >= kClimateAgainS) {
                    rainClimate_ = 0;
                    sinceClimateAsk_ = 0.0;
                    gone_ = 0.0;
                    peak_ = gameRain;
                    falling_ = 0.0;
                    ask.command = Command::DefaultClimate;
                    ask.climateBack = true;
                    return ask;
                }
            }
            gone_ = rains ? 0.0 : gone_ + dt;
            if (gone_ < kGoneS) return ask;
            if (restarts_ > 0 && sinceLadder_ < kAgainS) return ask;
            // It rained and stopped: the ladder again.
            const int n = restarts_ + 1;
            Ladder(false);
            restarts_ = n;
            ask.changed = true;
            return ask;
        }
        case State::NoRain:
            // Bad weather still stands: where the truck comes to a place whose climate rains, the rain comes by itself.
            if (held_ >= kHoldS) return Enter(State::Raining, ask);
            return ask;
        default: return ask;
        }
    }

    State GetState() const { return state_; }
    bool ViaClimate() const { return viaClimate_; } // the default climate was asked for in this ladder

private:
    void Ladder(bool sentBadWeather) {
        state_ = State::BadWeather;
        waited_ = gone_ = held_ = 0.0;
        send_ = !sentBadWeather;
        viaClimate_ = false;
        sinceLadder_ = 0.0;
    }
    Ask Enter(State s, Ask ask) {
        if (s == State::Raining) gone_ = 0.0;
        state_ = s;
        ask.changed = true;
        return ask;
    }

    State state_ = State::Idle;
    double waited_ = 0.0, gone_ = 0.0, held_ = 0.0, sinceLadder_ = 0.0, sinceClimateAsk_ = 1e9;
    std::uintptr_t rainClimate_ = 0; // the climate the rain came in (via the default climate)
    double peak_ = 0.0, falling_ = 0.0; // the most rain since the last ask, and how long it has been under kFallShare of it
    int restarts_ = 0; // ladders begun again since the rain was first wanted
    bool send_ = false, viaClimate_ = false;
};

// The manual rain source and a weather preset that is not rain, both speaking to the game's weather.
//
// The user, 2026-11-17: with the game's weather control on and any preset but Rain or Storm on the right of the rain page, and the
// manual intensity on the left, "a intensidade de chuva do jogo fica voltando sozinha para 0 e o skybox fica mudando até que o
// plugin vê que chegou a 0 ... e sobe o valor dnv, e fica nesse ciclo de vai e vem". Clear and Cloudy had set
// `g_bad_weather_factor 0` (the game never rolls bad weather), Auto 0.07 and Custom left it as it was; the manual rain asked for
// bad weather (WeatherRequest above), the game rolled back to nice weather - its rain to 0, another sky -, the request saw the rain
// gone and asked again, and so on.
//
// The rule now: while the manual rain wants the game's rain (the plugin on, the manual source raining, no rainy preset - Rain and
// Storm keep bad weather themselves, and count only with the weather control on -, not the rain schedule's weather, not in
// multiplayer), it holds the game's weather - with the weather control on or off (the user, 2026-11-17: with it off the game's rain
// did not follow the manual intensity at all; the control is the presets', the manual source drives the game's rain by itself):
// bad weather that the game does not roll away (`g_bad_weather_factor 1`, Take), and a preset chosen meanwhile is kept for later
// without sending its fair weather (PresetSendsWeather). When it stops wanting it, the weather is handed back (HandBack): the
// factor to the game's default chance and the preset's own weather again. No game state here: tests/test_weather_request.cpp.
// The manual source's rain for the game's weather: on from kManualRainOn, off only under kManualRainOff - dragging the slider across
// one value turned the game's bad weather on and off at every crossing, its sky with it (review of 2026-11-17).
inline constexpr double kManualRainOn = 0.05, kManualRainOff = 0.03;
inline bool ManualRainWanted(bool wasOn, double intensity) { return intensity >= (wasOn ? kManualRainOff : kManualRainOn); }

class ManualWeatherHold {
public:
    enum class Change { None, Take, HandBack };
    // `enabled`: the plugin on; `rainyPreset`: Rain or Storm with the weather control on.
    static bool Holds(bool enabled, bool manualRain, bool rainyPreset, bool schedule, bool multiplayer) {
        return enabled && manualRain && !rainyPreset && !schedule && !multiplayer;
    }
    // A preset chosen by the player: its weather commands go out unless the manual rain holds the weather and the preset is not rain.
    bool PresetSendsWeather(bool rainyPreset) const { return !holding_ || rainyPreset; }
    Change Step(bool holds) {
        if (holds == holding_) return Change::None;
        holding_ = holds;
        return holds ? Change::Take : Change::HandBack;
    }
    bool Holding() const { return holding_; }

private:
    bool holding_ = false;
};

} // namespace rr::sim
