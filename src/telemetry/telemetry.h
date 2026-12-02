#pragma once
// SCS Telemetry SDK integration: registers events/channels and publishes TelemetrySnapshot.

#include <cstdint>
#include <functional>
#include <mutex>

#include "game/game_state.h"

struct scs_telemetry_init_params_v100_t;

namespace rr {

class Telemetry {
public:
    // Called from scs_telemetry_init on the game's main thread.
    bool Init(std::uint32_t apiVersion, const scs_telemetry_init_params_v100_t* params);
    void Shutdown();

    // Thread-safe copy of the latest published snapshot.
    game::TelemetrySnapshot Latest() const;

    // Invoked on the game's main thread at the end of every telemetry frame (after channels were updated).
    // The plugin uses it to run work that must happen on the main thread (console commands).
    void SetFrameEndCallback(std::function<void(const game::TelemetrySnapshot&)> cb) { frameEnd_ = std::move(cb); }

    const char* GameName() const { return gameName_; }
    std::uint32_t GameVersion() const { return gameVersion_; }

    // Internal (SDK callbacks).
    void OnFrameStart(std::uint64_t simulationUs, std::uint64_t renderUs);
    void OnFrameEnd();
    void OnPause(bool paused);
    void OnConfiguration(const void* info);
    game::TelemetrySnapshot& Working() { return working_; }

private:
    game::TelemetrySnapshot working_;
    mutable std::mutex mutex_;
    game::TelemetrySnapshot published_;
    std::function<void(const game::TelemetrySnapshot&)> frameEnd_;
    char gameName_[64] = {};
    std::uint32_t gameVersion_ = 0;
    // The game's clocks against the wall clock, logged every 10 s while it runs: a simulation that runs faster than real time (the
    // user, 2026-11-13: "o jogo está realmente acelerado" in VR) shows as a rate above 1.
    std::uint64_t clockSim0_ = 0, clockRender0_ = 0, clockFrames0_ = 0;
    long long clockWall0_ = 0;
    bool clockPaused_ = true;
};

} // namespace rr
