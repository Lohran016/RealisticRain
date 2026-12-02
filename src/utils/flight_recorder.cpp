#include "utils/flight_recorder.h"

#include <algorithm>
#include <format>

namespace rr {

FlightRecorder::FlightRecorder(std::size_t capacity) : ring_(std::max<std::size_t>(capacity, 16)) {}

FlightRecorder::Anomaly FlightRecorder::Push(const FlightRecord& r) {
    ring_[head_] = r;
    head_ = (head_ + 1) % ring_.size();
    count_ = std::min(count_ + 1, ring_.size());
    ++pushed_;

    const bool playing = framesSinceDrawn_ < 120; // the water was drawn within about the last 2 s (before this frame)
    Anomaly found = Anomaly::None;
    // The water: a run of drawn frames, then frames without it for a fault's reason.
    if (r.Drawn()) {
        ++drawnRun_;
        faultRun_ = 0;
        framesSinceDrawn_ = 0;
    } else {
        framesSinceDrawn_ = std::min<std::uint32_t>(framesSinceDrawn_ + 1, 1u << 30);
        if (r.flags & FlightRecord::kWaterFault) {
            if (faultRun_ == 0) drawnBeforeFault_ = drawnRun_;
            ++faultRun_;
            if (faultRun_ == 60 && drawnBeforeFault_ >= 300) found = Anomaly::WaterLost;
        } else {
            faultRun_ = 0; // (outside the cabin, paused, settling: the player's own doing)
        }
        drawnRun_ = 0;
    }
    if (found == Anomaly::None && playing && !(r.flags & FlightRecord::kPaused)) {
        if (r.flags & FlightRecord::kDepthLost) found = Anomaly::DepthLost;
        else if (r.flags & FlightRecord::kDepthSwitched) found = Anomaly::DepthSwitch;
        else if (r.frameMs >= 250.0f && r.t > 30.0f) found = Anomaly::Hitch;
    }
    // The game's raindrops hidden and shown again and again while the water is drawn.
    const bool hidden = r.drops == 0;
    if (hidden != lastHidden_ && r.Drawn()) {
        dropFlips_.push_back(pushed_);
        if (dropFlips_.size() > 16) dropFlips_.erase(dropFlips_.begin());
        const std::size_t n = dropFlips_.size();
        if (found == Anomaly::None && n >= 8 && pushed_ - dropFlips_[n - 8] <= 600) {
            found = Anomaly::DropsFlicker;
            dropFlips_.clear();
        }
    }
    lastHidden_ = hidden;
    return found;
}

std::vector<FlightRecord> FlightRecorder::Recent(double seconds) const {
    std::vector<FlightRecord> out;
    if (!count_) return out;
    const std::size_t newest = (head_ + ring_.size() - 1) % ring_.size();
    const float until = ring_[newest].t - static_cast<float>(seconds);
    std::size_t n = 0;
    while (n < count_ && ring_[(newest + ring_.size() - n) % ring_.size()].t >= until) ++n;
    out.reserve(n);
    for (std::size_t k = n; k-- > 0;) out.push_back(ring_[(newest + ring_.size() - k) % ring_.size()]);
    return out;
}

const char* FlightRecorder::AnomalyName(Anomaly a) {
    switch (a) {
    case Anomaly::DepthSwitch: return "depth_switch";
    case Anomaly::DepthLost: return "depth_lost";
    case Anomaly::WaterLost: return "water_lost";
    case Anomaly::Hitch: return "hitch";
    case Anomaly::DropsFlicker: return "drops_flicker";
    default: return "none";
    }
}

std::string FlightRecorder::Format(const std::vector<FlightRecord>& records, const char* (*waterName)(int)) {
    static const char* const kPoints[] = {"present", "final_pass", "hud_draw"};
    static const char* const kReady[] = {"-", "pass_end", "copy", "discard"};
    static const char* const kDrops[] = {"hidden", "kept", "other_view", "off_depth", "none"};
    std::string s = "# flags: s scene depth switched, l lost, D stable, c copied after ready, x cleared after ready, p paused, i interior camera, "
                    "f no water for a fault\n"
                    "t_s\tframe\tframe_ms\tplugin_ms\tgpu_ms\tpresent_wait_ms\tfov_deg\tdepth\twater\tpoint\tready\tdrops\tui_draws\tbb_fullscreen\tgame_draws\tflags\n";
    s.reserve(s.size() + records.size() * 110);
    for (const FlightRecord& r : records) {
        std::string flags;
        if (r.flags & FlightRecord::kDepthSwitched) flags += 's';
        if (r.flags & FlightRecord::kDepthLost) flags += 'l';
        if (r.flags & FlightRecord::kDepthStable) flags += 'D';
        if (r.flags & FlightRecord::kCopied) flags += 'c';
        if (r.flags & FlightRecord::kCleared) flags += 'x';
        if (r.flags & FlightRecord::kPaused) flags += 'p';
        if (r.flags & FlightRecord::kInterior) flags += 'i';
        if (r.flags & FlightRecord::kWaterFault) flags += 'f';
        std::string water = waterName ? waterName(r.water) : std::to_string(r.water);
        std::replace(water.begin(), water.end(), ' ', '_');
        s += std::format("{:.3f}\t{}\t{:.2f}\t{:.2f}\t{:.2f}\t{:.2f}\t{:.2f}\t{}x{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", r.t, r.frame, r.frameMs, r.pluginMs, r.gpuMs,
                         r.presentWaitMs, r.fovDeg, r.depthW, r.depthH, water, kPoints[std::min<int>(r.waterPoint, 2)], kReady[std::min<int>(r.readyBy, 3)],
                         kDrops[std::min<int>(r.drops, 4)], r.uiDraws, r.bbFullscreen, r.gameDraws, flags.empty() ? "-" : flags);
    }
    return s;
}

} // namespace rr
