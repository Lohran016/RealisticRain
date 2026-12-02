#pragma once
// The last seconds of a session, frame by frame, kept in memory (a few dozen bytes a frame) and written out when something goes
// wrong - so that a player's report comes with the moment itself, not only the minute's counts around it (2026-11-12: a player's
// F3 report and a 5-second switch of the scene depth in session s175i could not be caught again afterwards).
// No D3D and no game here: the plugin fills each record (src/core/plugin.cpp, RunFrame) and asks for the anomalies.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rr {

struct FlightRecord {
    float t = 0.0f;                    // s since the session's start
    float frameMs = 0.0f;              // the frame's length (present to present)
    float pluginMs = 0.0f, gpuMs = 0.0f; // the plugin's CPU and GPU time in it
    float presentWaitMs = 0.0f;        // the game's thread inside the real Present after it
    float fovDeg = 0.0f;               // the game camera's vertical field of view as read
    std::uint32_t frame = 0;
    std::uint16_t depthW = 0, depthH = 0; // the scene depth (0: none)
    std::uint16_t gameDraws = 0;
    std::uint8_t water = 0;      // RainSystem::LastWaterOutcome: 1 before the HUD, 2 at Present, 3.. why none
    std::uint8_t waterPoint = 0; // FrameTracker::FrameSummary::waterPoint
    std::uint8_t readyBy = 0, drops = 4, uiDraws = 0, bbFullscreen = 0;
    std::uint8_t flags = 0;
    enum : std::uint8_t {
        kDepthSwitched = 1, kDepthLost = 2, kDepthStable = 4, kCopied = 8, kCleared = 16, kPaused = 32, kInterior = 64, kWaterFault = 128
    };
    bool Drawn() const { return water == 1 || water == 2; }
};

class FlightRecorder {
public:
    enum class Anomaly { None, DepthSwitch, DepthLost, WaterLost, Hitch, DropsFlicker };

    explicit FlightRecorder(std::size_t capacity = 8192);
    // Adds the frame and returns what it shows wrong, if anything (the caller rate-limits what it does about it):
    //  DepthSwitch / DepthLost: the scene depth changed or went while the water was being drawn (within the last 2 s);
    //  WaterLost: after at least 5 s of water, a second of frames without it for a reason of no choice of the player's (no scene
    //             depth, the projection unknown, no picture, nothing to draw - FlightRecord::kWaterFault);
    //  Hitch: a frame of 250 ms or more while playing (water drawn within the last 2 s, the session older than 30 s);
    //  DropsFlicker: the game's raindrops hidden and shown 8 times or more within 600 frames while the water is drawn.
    Anomaly Push(const FlightRecord& r);
    FlightRecord* Last() { return count_ ? &ring_[(head_ + ring_.size() - 1) % ring_.size()] : nullptr; }
    std::size_t Size() const { return count_; }
    // The records of the last `seconds` before the newest, oldest first.
    std::vector<FlightRecord> Recent(double seconds) const;

    static const char* AnomalyName(Anomaly a);
    // The records as text: a header line, then one line per frame. waterName gives the words of a water outcome.
    static std::string Format(const std::vector<FlightRecord>& records, const char* (*waterName)(int));

private:
    std::vector<FlightRecord> ring_;
    std::size_t head_ = 0, count_ = 0;
    std::uint32_t drawnRun_ = 0, faultRun_ = 0, drawnBeforeFault_ = 0, framesSinceDrawn_ = 1u << 30;
    std::uint64_t pushed_ = 0;
    bool lastHidden_ = false;
    std::vector<std::uint64_t> dropFlips_; // the frames (pushed_) of the latest hidden/shown changes of the game's raindrops
};

} // namespace rr
