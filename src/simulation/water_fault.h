#pragma once
// "No silent failure" (2026-11-15, the design notes): whether the water that should be on the glass is
// missing, since when, why, and when the player is told. No Direct3D: unit tested. Plugin::UpdateWaterFault feeds it a frame
// at a time and acts on what it says (the log, the game's own raindrops shown again, the panel's line, the notice).
//
// The rule, in the user's words: wherever the game draws its own raindrops, the plugin draws its water; where it cannot, it
// says why on the screen and in the log within seconds. So a frame counts as a fault when
//   - the water is owed (the simulation is on, the game runs, a vehicle is known),
//   - the frame went without water for a reason that is no choice or state of the player's: no scene depth, no camera
//     projection, no picture to draw on, "before the HUD only" with no HUD. NOT "nothing to draw": dry glass in dry weather
//     and a view with no pane in it end there too (session a394, ATS: 14 s of it after a load in dry weather - the first build
//     said "water missing" 3.5 s after the game started running and showed the notice; a false alarm),
//   - and the game drew its own raindrops in that frame (its raindrop shader, known by its content, bound on the followed
//     context), or draws on another device's context. A frame without them is no cabin scene the player is looking at glass
//     in (a full-screen map in multiplayer, where the game is never paused): neither counted nor cleared. Where that shader
//     was never seen bound in this vehicle (its digest unknown, the game's own raindrops switched off, a vehicle the game
//     draws no raindrops in) every such frame counts.
// A frame that owes nothing (a pause, a menu) starts the count over. A frame that tells nothing (the camera outside, the glass
// settling after a cut, a dry glass at rest) neither counts nor clears at once: before a fault is taken the count fades, a
// tenth of a second a second, so that fault frames far apart - one without its depth at a cut, now and then, through an hour of
// dry weather with nothing drawn to clear them - never add up to a fault; once taken, the fault stands until the water is
// drawn again for a second.

#include <algorithm>

namespace rr::sim {

enum class WaterFaultReason : int {
    None = 0,
    OtherDevice,  // the game draws through another device than the one its frames are presented through
    NoDepth,      // the scene depth is not found
    NoProjection, // the camera's projection is not found
    NoPicture,    // the picture cannot be drawn on
    NoGlass,      // nothing to draw ("before the HUD only" and no HUD)
};

struct WaterFrame {
    double dt = 0.0;
    bool owed = false;              // the simulation exists and is on, the game runs (not paused), a vehicle is known
    int faultKind = 0;              // RainSystem::WaterFaultKind: 1 no depth, 2 no projection, 3 no picture, 4 nothing, 5 before-UI-only
    bool drawn = false;             // the water was drawn in the frame (before the HUD or at Present)
    bool gameDrewRaindrops = false; // the game bound its own raindrop shader on the followed context in the frame
    bool elsewhere = false;         // the game draws on another device's context
};

class WaterFaultMonitor {
public:
    static constexpr double kLatch = 3.0;          // s of fault frames in a row: the fault is taken
    static constexpr double kEnds = 1.0;           // s of water drawn again: over
    static constexpr double kForget = 0.1;         // s of count lost a second of frames that tell nothing, before a fault is taken
    static constexpr double kNoticeAfter = 8.0;    // s of fault before the player is told on the screen
    static constexpr double kNoticeSeconds = 14.0; // how long the notice shows
    static constexpr double kNoticeFade = 0.5;     // s: it fades in and out
    static constexpr double kNoticeEvery = 600.0;  // s before it may show again while the fault lasts
    static constexpr int kNoticesMax = 3;          // a session

    struct Change {
        bool started = false;     // a fault was taken, or its reason changed: Reason() says which
        bool ended = false;       // the water is drawn again
        bool noticeShown = false; // the notice went on the screen in this frame
    };

    Change Step(const WaterFrame& f) {
        Change change;
        int kind = f.owed ? f.faultKind : 0;
        if (kind == 4) kind = 0;
        if (f.gameDrewRaindrops) raindropsSeen_ = true;
        if (kind != 0 && raindropsSeen_ && !f.gameDrewRaindrops && !f.elsewhere) kind = 0;
        if (kind != 0) {
            faultSeconds_ += f.dt;
            drawnSeconds_ = 0.0;
        } else if (f.owed && f.drawn) {
            drawnSeconds_ += f.dt;
            if (drawnSeconds_ >= kEnds) faultSeconds_ = 0.0;
        } else if (!f.owed) {
            faultSeconds_ = 0.0; // (a menu, a pause, no vehicle: nothing is owed)
        } else if (reason_ == WaterFaultReason::None) {
            faultSeconds_ = std::max(0.0, faultSeconds_ - kForget * f.dt); // (a frame that tells nothing: the count fades)
        }
        WaterFaultReason reason = WaterFaultReason::None;
        if (faultSeconds_ >= kLatch) {
            // The game's draws going through another device explain a missing depth and a missing projection alike.
            reason = (kind == 1 || kind == 2) && f.elsewhere ? WaterFaultReason::OtherDevice
                     : kind == 1 ? WaterFaultReason::NoDepth
                     : kind == 2 ? WaterFaultReason::NoProjection
                     : kind == 3 ? WaterFaultReason::NoPicture
                     : kind != 0 ? WaterFaultReason::NoGlass
                                 : reason_; // (a frame in between that tells nothing: as it stood)
        }
        if (reason != reason_) {
            change.started = reason != WaterFaultReason::None;
            change.ended = reason == WaterFaultReason::None;
            reason_ = reason;
        }
        noticeWait_ = std::max(0.0, noticeWait_ - f.dt);
        if (noticeLeft_ > 0.0) {
            if (reason_ == WaterFaultReason::None) noticeLeft_ = std::min(noticeLeft_, kNoticeFade); // over: it fades at once
            noticeLeft_ -= f.dt;
        } else if (reason_ != WaterFaultReason::None && faultSeconds_ >= kNoticeAfter && noticeWait_ <= 0.0 && notices_ < kNoticesMax) {
            ++notices_;
            noticeReason_ = reason_;
            noticeLeft_ = kNoticeSeconds;
            noticeWait_ = kNoticeEvery;
            change.noticeShown = true;
        }
        return change;
    }

    // Another vehicle: whether the game draws raindrops in this one is not known yet (a vehicle whose model declares no glass
    // panes gets none of the game's raindrops - there every fault frame counts, as before the shader was ever seen).
    void OnVehicleChanged() { raindropsSeen_ = false; }

    WaterFaultReason Reason() const { return reason_; }             // latched while the fault lasts
    double FaultSeconds() const { return faultSeconds_; }
    bool NoticeShowing() const { return noticeLeft_ > 0.0; }
    WaterFaultReason NoticeReason() const { return noticeReason_; } // of the notice on the screen (or the last one shown)
    int Notices() const { return notices_; }
    // 0: no notice now; else how visible it is (it fades in and out).
    float NoticeAlpha() const {
        if (noticeLeft_ <= 0.0) return 0.0f;
        return static_cast<float>(std::clamp(std::min(noticeLeft_, kNoticeSeconds - noticeLeft_) / kNoticeFade, 0.0, 1.0));
    }

private:
    double faultSeconds_ = 0.0, drawnSeconds_ = 0.0;
    bool raindropsSeen_ = false; // the game's raindrop shader was seen bound in the session
    WaterFaultReason reason_ = WaterFaultReason::None;
    WaterFaultReason noticeReason_ = WaterFaultReason::None;
    double noticeLeft_ = 0.0; // s the notice still shows
    double noticeWait_ = 0.0; // s until it may show again
    int notices_ = 0;         // shown this session
};

} // namespace rr::sim
