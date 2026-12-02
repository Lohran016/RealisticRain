#include "simulation/weather_director.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

DirectorOutput WeatherDirector::Step(const DirectorInput& in) {
    DirectorOutput out;
    out.holdRate = kHoldRate;
    const double dt = std::clamp(std::isfinite(in.dt) ? in.dt : 0.0, 0.0, 1.0);
    sinceCommand_ += in.running ? dt : 0.0;

    // Not the schedule's (switched off, a player's override, multiplayer, no console): it lets go - the caller puts the game's own
    // rain values back. The rain it brought ends the gentle way, with fair weather, as soon as a command can go out (never in
    // multiplayer).
    if (!in.scheduleOn || in.multiplayer || !in.console) {
        if (active_) {
            owedNice_ = asserted_ == WeatherCommand::Bad && !in.multiplayer && !in.playerOverride;
            active_ = false;
            asserted_ = WeatherCommand::None;
            climateAsked_ = false;
            reasserts_ = 0;
            agreed_ = false;
            releasePending_ = false;
            noRainFor_ = 0.0;
            lastHold_ = -1.0;
        }
        if (in.multiplayer || in.playerOverride) owedNice_ = false;
        if (owedNice_ && in.running && in.console && !in.scheduleOn) {
            out.command = WeatherCommand::Nice;
            out.interpolated = interpolated_;
            out.reason = "the schedule let go of the weather";
            owedNice_ = false;
            sinceCommand_ = 0.0;
        }
        out.owns = false;
        out.hold = -1.0;
        return out;
    }

    out.owns = true;
    active_ = true;
    owedNice_ = false;
    if (!in.running) {
        // Paused, loading, in a menu: the game's weather stands still and nothing is sent; what is held stays.
        out.hold = lastHold_;
        return out;
    }

    const SchedulePhase phase = in.want.phase;
    const bool wet = phase == SchedulePhase::Rising || phase == SchedulePhase::Raining || phase == SchedulePhase::Falling;
    bool wantBad;
    double hold;
    if (in.holdAvailable) {
        wantBad = in.want.badWeather;
        hold = wantBad ? std::clamp(in.want.intensity, 0.0, 1.0) : (in.outside == OutsideSlots::Dry ? 0.0 : -1.0);
    } else {
        // Bad weather rains at the game's own strength here: asked for only while the schedule rains.
        wantBad = wet;
        hold = -1.0;
    }
    WeatherCommand desired = WeatherCommand::None;
    if (wantBad) desired = WeatherCommand::Bad;
    else if (in.outside == OutsideSlots::Dry || asserted_ == WeatherCommand::Bad) desired = WeatherCommand::Nice;

    auto send = [&](WeatherCommand c, bool interpolated, const char* why) {
        out.command = c;
        out.interpolated = interpolated;
        out.reason = why;
        asserted_ = c;
        sinceCommand_ = 0.0;
        lastWasInterpolated_ = interpolated;
        agreed_ = false;
    };

    if (in.jumped) {
        // Asleep, off the ferry, a save loaded: the weather of this moment at once, not a rise from nothing.
        if (desired != WeatherCommand::None) send(desired, false, "the clock jumped");
        out.snapHold = true;
        if (wet && in.want.intensity > 0.05) out.wetGlass = true;
        else if (!wet && std::fabs(in.jumpMinutes) >= 60.0) out.dryGlass = true;
    } else if (desired != WeatherCommand::None && desired != asserted_) {
        // A change of phase: clouds coming, the sky clearing. Interpolated - unless it should already rain (the schedule switched on
        // or edited in the middle of a rain): then at once.
        const char* why = desired == WeatherCommand::Bad ? (wet ? "rain now" : "clouds coming") : "the sky clears";
        send(desired, interpolated_ && !wet, why);
    } else if (desired != WeatherCommand::None && in.gameWeather >= 0) {
        // The game turned its weather by itself (its own timer): asked again from its weather field, before its rain is gone.
        const bool gameBad = (in.gameWeather % 2) != 0;
        const bool disagrees = (desired == WeatherCommand::Bad) != gameBad;
        // - After a forced command the game's field reads it within half a second (sessions e440-e442): if it disagrees later, the
        //   game (or someone) turned it - answered after kSettleS (e440: the game's rain at 0.00 for the 9.7 s a 20 s gap held the
        //   answer back). Only such turns - the game had taken the command, then turned it - count towards the backoff: a game
        //   that keeps turning it is answered at most every kReassertGapS from the third time on (e442: an interpolated command
        //   the game never took counted as a turn, and the answer to the real one waited 11 s).
        // - An interpolated change is given kSettleInterpolatedS while no rain is due, then sent forced (e440-e442: the game took
        //   no `g_set_weather 1 i` within 25 to 122 s, and the night sky did not change in 2 minutes); once a rain is due, forced at
        //   once (e441: 14 s of the schedule's rain without the game's).
        const bool turned = agreed_; // the game had taken the last command and now reads otherwise
        double settle;
        if (!lastWasInterpolated_ || (wet && desired == WeatherCommand::Bad)) settle = turned && reasserts_ >= 2 ? kReassertGapS : kSettleS;
        else settle = kSettleInterpolatedS;
        if (!disagrees) {
            if (!agreed_) agreedFor_ = 0.0;
            agreed_ = true;
            agreedFor_ += dt;
            if (agreedFor_ > 60.0) reasserts_ = 0;
        } else if (sinceCommand_ >= settle) {
            if (turned) reasserts_ = agreedFor_ < 60.0 ? reasserts_ + 1 : 1;
            send(desired, false, turned ? "the game turned its weather" : "the game did not take the change");
        }
    }
    // With the game's own weather outside the slots: the rain values are given back only once the sky reads fair (or the blend has
    // had its time) - given back at once, the bad weather still fading out would rain at the climate's own strength.
    if (out.command == WeatherCommand::Nice && in.outside == OutsideSlots::Game) releasePending_ = true;
    if (out.command == WeatherCommand::Bad || in.outside == OutsideSlots::Dry) releasePending_ = false;
    if (in.holdAvailable && hold < 0.0 && releasePending_) {
        const bool fair = in.gameWeather >= 0 && (in.gameWeather % 2) == 0;
        if (out.command == WeatherCommand::None && fair) {
            releasePending_ = false;
        } else {
            hold = 0.0;
            // (an interpolated fair weather not taken: forced; a forced one not taken either: given back anyway, never held forever)
            if (out.command == WeatherCommand::None && !fair && sinceCommand_ >= kSettleInterpolatedS) {
                if (lastWasInterpolated_) {
                    send(WeatherCommand::Nice, false, "the sky clears (the change not taken)");
                } else {
                    releasePending_ = false;
                    hold = -1.0;
                }
            }
        }
    }

    // Without the hold, bad weather that brings no rain (a region whose climate has none): the default climate, once a rain.
    if (!in.holdAvailable && wet && asserted_ == WeatherCommand::Bad && in.gameRain >= 0.0 && in.gameRain < 0.05) {
        noRainFor_ += dt;
        if (noRainFor_ >= kNoRainS && !climateAsked_) {
            out.defaultClimate = true;
            out.reason = "bad weather brings no rain here: the default climate";
            climateAsked_ = true;
        }
    } else {
        noRainFor_ = 0.0;
    }
    if (phase == SchedulePhase::Dry) climateAsked_ = false;

    out.hold = hold;
    lastHold_ = hold;
    return out;
}

} // namespace rr::sim
