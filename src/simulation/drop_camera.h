#pragma once
// Robustness item 3, stage 3B (2026-11-16): the cabin's projection the game's own raindrop draw carries, for the frames in which the
// structural scan of the game's constants found no projection (sim::FindProjection) - no D3D, unit tested.
//
// Measured (sessions er01, ar01, er02; ETS2 1.62.3.3 and ATS 1.62.2.2, rain and dry weather): vertex-shader registers 13 to 16 of
// every main-view raindrop draw are the cabin's view-to-clip projection, stored column major, decoded by sim::DecodeProjection as the
// scan decodes the game's matrices - reversed Z, near 0.100 m, far 15 m (finite), the picture's aspect, and a vertical field of view
// equal to the scan's main projection in every vehicle (55.41, 64.37 and 51.08 deg in ETS2, 53.67 deg in ATS). The registers reach
// the CPU through the read-back of the drop draws' constants (RainSystem::Impl::ReadGameConstants), three or four frames late.
//
// What is kept: the last decode that is a projection of the picture's aspect (5 %), and the frame its constants were copied in.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "simulation/projection_finder.h"

namespace rr::sim {

class DropCamera {
public:
    static constexpr double kAspectTolerance = 0.05;

    // `c13to16`: the 16 floats of registers 13..16 as stored; `pictureAspect`: the picture's (or the main view's) width / height, as
    // the scan checks its matrices against (0: not checked). Returns whether this sample was kept.
    bool Feed(std::uint64_t copiedFrame, const float* c13to16, double pictureAspect) {
        if (copiedFrame < floor_) return false; // (copied before the last reset: read back after it, still the old camera's)
        ProjectionInfo p;
        if (!c13to16 || !DecodeProjection(c13to16, 0.0, p) || !(p.tanHalfFovY > 0.0)) return false;
        if (pictureAspect > 0.0 && std::fabs(p.tanHalfFovX / p.tanHalfFovY - pictureAspect) > kAspectTolerance * pictureAspect) return false;
        if (valid_ && copiedFrame > frame_ && copiedFrame <= frame_ + 8) {
            prevFrame_ = frame_; // (the rate of the field of view between two samples close enough: PredictTanY)
            prevTanY_ = info_.tanHalfFovY;
            hasPrev_ = true;
        } else if (copiedFrame != frame_) {
            hasPrev_ = false;
        }
        info_ = p;
        frame_ = copiedFrame;
        valid_ = true;
        return true;
    }

    // The game's tan(FOV/2) predicted for `nowFrame` from the last two samples (their rate a frame, carried at most kPredictFrames
    // past the last sample; the last one's with one sample), never under a tenth of the last sample's.
    static constexpr std::uint64_t kPredictFrames = 4;
    double PredictTanY(std::uint64_t nowFrame) const {
        const std::uint64_t age = nowFrame >= frame_ ? std::min(nowFrame - frame_, kPredictFrames) : 0;
        return std::max(0.1 * info_.tanHalfFovY, info_.tanHalfFovY + RatePerFrame() * static_cast<double>(age));
    }
    double RatePerFrame() const {
        return hasPrev_ && frame_ > prevFrame_ ? (info_.tanHalfFovY - prevTanY_) / static_cast<double>(frame_ - prevFrame_) : 0.0;
    }

    // A sample at most `maxAge` frames older than `nowFrame` (a camera cut, another vehicle or the camera outside reset it before).
    bool Fresh(std::uint64_t nowFrame, std::uint64_t maxAge = 8) const { return valid_ && nowFrame >= frame_ && nowFrame - frame_ <= maxAge; }
    const ProjectionInfo& Info() const { return info_; }
    std::uint64_t Frame() const { return frame_; }
    // Forgets the sample, and refuses the copies of frames up to `nowFrame` that the read-back ring still holds (three or four frames
    // of the camera before a cut, read back after it).
    void Reset(std::uint64_t nowFrame) {
        valid_ = false;
        hasPrev_ = false;
        floor_ = nowFrame + 1;
    }

    // The projection the water's world branch needs, built from the cabin's: its field of view (the main camera's, measured), the
    // world's near given (the last scan's, or the default), an infinite far, the cabin's depth convention.
    static ProjectionInfo World(const ProjectionInfo& cabin, double worldNear) {
        ProjectionInfo p = cabin;
        p.nearPlane = worldNear;
        p.farPlane = 0.0;
        return p;
    }

private:
    ProjectionInfo info_;
    std::uint64_t frame_ = 0;
    std::uint64_t floor_ = 0; // the first frame whose copies may be kept
    bool valid_ = false;
    std::uint64_t prevFrame_ = 0;
    double prevTanY_ = 0.0;
    bool hasPrev_ = false;
};

// The scan's field of view of a frame judged by the game's (2026-11-16, the user's flicks while driving: with g_cam_fov_speed the
// game widens its field of view with the speed, 55.41 -> 62 deg, and the scan took for some frames another view still at the base
// field of view or the game's first view with one of its own - er06: 10 leaps the game did not make in a drive, at worst 55.57
// against the game's 57.43 deg). A reading off the game's predicted value by more than the room is not the main camera's, and the
// predicted value is drawn instead. A zoom is told by its readings going on to the same side frame after frame (kOnward, then a
// zoom start's step, kZoomStart): followed from its second frame at 30-60 fps, from the frame its step reaches 1 % at 144 fps (as
// ProjectionSteadier follows it), until the game's samples catch up (kZoomHold frames at most after its last step). No D3D; unit
// tested.
class FovJudge {
public:
    // of tan(FOV/2). 1 % until er09 (2026-11-16): braking, the scan's reading stood still at 59.30 deg while the game's went down from
    // 58.86 to 58.74 - taken for 10 frames within 1 %, the water 0.5 to 1.1 % wide, then a leap of 1 % when refused (48 frames over
    // 0.5 % in a 45 s drive); at 0.3 % none in the next drive, and no reading refused there either (the prediction stays within it).
    static constexpr double kTolerance = 0.003;
    static constexpr double kFastRate = 0.002;  // of tan(FOV/2) a frame: the game's field of view moving that fast is a zoom's
    static constexpr double kOnward = 0.004;    // of tan(FOV/2): a zoom's step a frame (its eased ends at 144 fps step under 1 %)
    static constexpr double kRateRoom = 2.5;    // the room while the game's field of view moves: rate x (age + 1) x this ...
    static constexpr double kRoomMax = 0.25;    // ... at most this share of the predicted value
    static constexpr std::uint64_t kMaxAge = 8; // frames: an older sample judges nothing
    static constexpr int kZoomHold = 12;        // frames a zoom's reading may stand still off the predicted value before it is refused
    static constexpr std::uint64_t kAliveFrames = 6; // frames a reading counts as alive after its last zoom-sized step
    static constexpr double kStrayLeap = 2.0;   // a zoom's reading past where its readings go by more than this many of their step: a
                                                // stray (an eased zoom's step grows 2.5 times from its first frame to its second at
                                                // 30 fps: 1.5 steps past; with 3, a stray at the end of a zoom out was taken)
    static constexpr double kZoomStepMax = 0.35; // of tan(FOV/2): the most a zoom moves in a frame (the game's zoom key at 30 fps: 23 %)
    // of tan(FOV/2): the step that tells a zoom's start, on a reading that itself went on by kOnward from the frame before it (2026-11-17,
    // the user's Scania Touring, "o vidro mudar de posição rapidamente e corrigir": another view's readings 0.3 deg wide of the game's
    // for six frames, then one 0.74 deg further - taken for a zoom and drawn 1.8 % wide; and two readings stepping 0.51 % and 0.72 %
    // off the game's, taken for one and drawn 1 % wide for three frames, the right ones refused after it as against the "zoom's" way).
    // The zoom key steps 3 % and more a frame at 60 fps from its second frame; eased at 144 fps its steps reach 1 % on its fourth.
    static constexpr double kZoomStart = 0.01;
    struct Verdict {
        bool judged = false;  // a fresh sample of the game's existed
        bool accepted = true; // the reading stands
        bool zoom = false;    // accepted as a zoom under way
        bool stray = false;   // refused as another view's while the game's field of view moves fast (Step)
        double tanY = 0.0;    // what to draw: the reading, or the predicted value
        double predicted = 0.0;
    };

    static double Room(const DropCamera& c, std::uint64_t nowFrame, double tolerance = kTolerance) {
        const double tp = c.PredictTanY(nowFrame);
        const double age = static_cast<double>(nowFrame >= c.Frame() ? std::min(nowFrame - c.Frame(), DropCamera::kPredictFrames) : 0) + 1.0;
        return std::max(tolerance * tp, std::min(kRoomMax * tp, kRateRoom * std::fabs(c.RatePerFrame()) * age));
    }
    // Stateless: whether `tanY` lies within the room of the game's predicted value (true when nothing judges it).
    static bool Within(const DropCamera& c, std::uint64_t nowFrame, double tanY, double tolerance = kTolerance) {
        if (!c.Fresh(nowFrame, kMaxAge)) return true;
        return std::fabs(tanY - c.PredictTanY(nowFrame)) <= Room(c, nowFrame, tolerance);
    }
    // The tolerance used by Step (kTolerance unless set: tests in game, harness `fov_judge_tol`).
    void SetTolerance(double t) { tolerance_ = t > 0.0005 && t < 0.2 ? t : kTolerance; }
    double Tolerance() const { return tolerance_; }

    // Once a frame: the scan's reading for it.
    Verdict Step(const DropCamera& c, std::uint64_t nowFrame, double scanTanY) {
        Verdict v;
        v.tanY = scanTanY;
        if (!c.Fresh(nowFrame, kMaxAge) || !(scanTanY > 0.0)) {
            Reset();
            return v;
        }
        v.judged = true;
        const double tp = c.PredictTanY(nowFrame);
        v.predicted = tp;
        const double dev = scanTanY - tp;
        // Whether this reading went on from the frame before's, away from the game's predicted value by kOnward (a zoom's reading does,
        // frame after frame; another view's standing off the game's does not) - and the frame before's own (a zoom's start: kZoomStart).
        const bool prevOnward = onward_ && onwardFrame_ + 1 == nowFrame;
        onward_ = readingSet_ && readingFrame_ + 1 == nowFrame && (scanTanY - lastReading_) * (dev > 0.0 ? 1.0 : -1.0) > kOnward * tp;
        onwardFrame_ = nowFrame;
        readingFrame_ = nowFrame;
        // The reading alive: moved by a zoom's step within the last kAliveFrames frames. One standing still while the game's field of
        // view moves is stuck (the user's ATS Crown Victoria, 2026-11-16: the scan stayed at 57.17 deg while the game zoomed to 27.39
        // and back, and the water stood unzoomed or zoomed for seconds): it gets neither the room of a moving field of view nor the
        // zoom's-end rule below - the game's predicted value is drawn.
        if (!readingSet_ || std::fabs(scanTanY - lastReading_) > kOnward * tp) readingMovedFrame_ = nowFrame;
        lastReading_ = scanTanY;
        readingSet_ = true;
        const bool alive = readingMovedFrame_ + kAliveFrames >= nowFrame;
        const double room = alive ? Room(c, nowFrame, tolerance_) : tolerance_ * tp;
        // A stray in a zoom: the readings taken go on one way, a zoom's step a frame or more, and this one turns back by more than the
        // tolerance or leaps past where they go by more than kStrayLeap of their own step - another view's, still at the base field of
        // view. The user's ETS2 Scania Touring (2026-11-16, "flicks no vidro ... uma tremida rápida"): through a zoom from 56.31 to
        // 26.61 deg the scan read every other frame 55.41 or 56.31; one of them lay within the zoom's room (25 %: 55.41 against the
        // game's 45.99) and was drawn, and on the refused ones the last reading taken was held - a frame behind every other frame.
        // Told by the readings' own way, not the game's samples: those come 3 frames late, and at a zoom's start a stray at the base
        // field of view lay nearer them than the zoom's own readings - at a zoom's start the game's predicted value still IS the base
        // field of view (it was taken, and the right ones refused after it). Refused, and the zoom's readings carried on drawn (the
        // Touring's frame: 45.94 against the game's 45.99). Only from two readings taken at most 2 frames apart, and up to 2 frames
        // after the last: a zoom the player turns round at once is judged by the game's samples again after 2 frames.
        const bool trendOk = goodSet_ && prevGoodSet_ && goodFrame_ > prevGoodFrame_ && goodFrame_ - prevGoodFrame_ <= 2 && nowFrame > goodFrame_ &&
                             nowFrame - goodFrame_ <= 2;
        if (trendOk) {
            const double trend = (good_ - prevGood_) / static_cast<double>(goodFrame_ - prevGoodFrame_); // the readings' step a frame
            const double n = static_cast<double>(nowFrame - goodFrame_);
            const double expect = good_ + trend * n;
            const double step = scanTanY - good_;
            const bool turnsBack = step * trend < 0.0 && std::fabs(step) > tolerance_ * tp;
            const bool leaps = std::fabs(scanTanY - expect) > kStrayLeap * std::fabs(trend) * n + kOnward * tp;
            if (std::fabs(trend) > kOnward * tp && (turnsBack || leaps)) {
                v.accepted = false;
                v.stray = true;
                // (the middle one of the readings carried on, the game's predicted value and the last reading taken: whichever of the
                // three is off - the readings' way bent by a stray taken near a zoom's end, the game's samples 3 frames behind - the
                // other two hold it)
                v.tanY = std::max(std::min(expect, tp), std::min(std::max(expect, tp), good_));
                if (!(v.tanY > 0.0)) v.tanY = tp;
                return v;
            }
        }
        if (std::fabs(dev) <= room) {
            Reset();
            Accepted(nowFrame, scanTanY);
            return v;
        }
        // (on the way from the last reading taken to the predicted value: a zoom's end, which the prediction, carried on at the zoom's
        // rate, overshoots - at 30 fps by more than a quarter; only for a live reading: a stuck one standing at the last one taken
        // while the game's goes on is no zoom's end, er09 and the Crown Victoria)
        const bool recent = goodSet_ && goodFrame_ + 2 >= nowFrame;
        if (recent && alive && (scanTanY - good_) * (tp - scanTanY) >= 0.0) {
            Reset();
            Accepted(nowFrame, scanTanY);
            return v;
        }
        const int side = dev > 0.0 ? 1 : -1;
        const bool next = lastSet_ && lastFrame_ + 1 == nowFrame && side == lastSide_;
        const double step = next ? (scanTanY - lastScan_) * side : 0.0; // > 0: onward, away from the predicted value
        if (zooming_ && next && step > -kOnward * tp) {
            hold_ = step > kOnward * tp ? 0 : hold_ + 1; // (standing still: the zoom's end, while the game's samples catch up)
            if (hold_ > kZoomHold) zooming_ = false;
        } else {
            // (a second frame going on: a zoom under way - by a zoom's step, never a leap no zoom makes in a frame: a stray at the base
            // field of view took a zoom out's second frame at 144 fps, from 27 to 55 deg - and only on from a refused reading that itself
            // went on from its frame before, by a zoom start's step: kZoomStart)
            zooming_ = next && lastRefused_ && prevOnward && step >= kZoomStart * tp && step < kZoomStepMax * tp;
            hold_ = 0;
        }
        lastSet_ = true;
        lastScan_ = scanTanY;
        lastFrame_ = nowFrame;
        lastSide_ = side;
        lastRefused_ = !zooming_;
        if (zooming_) {
            v.zoom = true;
            Accepted(nowFrame, scanTanY);
            return v;
        }
        v.accepted = false;
        v.tanY = tp;
        // (a stuck reading while the game's field of view moves at a zoom's rate: the game's last sample itself, not carried on - carried
        // on at the zoom's rate the prediction overshot the zoom's end by up to 40 % for 3 frames, the water "gigante até se adaptar";
        // the sample trails the zoom by its 3-4 frames instead, and never passes it)
        if (!alive && std::fabs(c.RatePerFrame()) > kFastRate * tp) v.tanY = c.Info().tanHalfFovY;
        // (the last reading taken lying between the predicted value and this one - a zoom's first small step taken, its next one
        // refused: held there rather than drawn back to the predicted value, which still trails the game's)
        // (and only one still within the room of the game's: never a stuck reading's value, er09)
        if (recent && std::fabs(good_ - tp) <= room && (scanTanY - tp) * (good_ - tp) > 0.0 && std::fabs(good_ - tp) < std::fabs(dev)) v.tanY = good_;
        return v;
    }
    void Reset() {
        lastSet_ = lastRefused_ = zooming_ = false;
        hold_ = 0;
    }
    void Forget() { // (another camera or vehicle: nothing of the frames before)
        Reset();
        goodSet_ = prevGoodSet_ = false;
        readingSet_ = onward_ = false;
    }

private:
    void Accepted(std::uint64_t nowFrame, double tanY) {
        prevGood_ = good_;
        prevGoodFrame_ = goodFrame_;
        prevGoodSet_ = goodSet_;
        good_ = tanY;
        goodFrame_ = nowFrame;
        goodSet_ = true;
    }
    double tolerance_ = kTolerance;
    double lastScan_ = 0.0, good_ = 0.0, prevGood_ = 0.0, lastReading_ = 0.0;
    std::uint64_t lastFrame_ = 0, goodFrame_ = 0, prevGoodFrame_ = 0, readingMovedFrame_ = 0, readingFrame_ = 0, onwardFrame_ = 0;
    int lastSide_ = 0, hold_ = 0;
    bool lastSet_ = false, lastRefused_ = false, zooming_ = false, goodSet_ = false, prevGoodSet_ = false, readingSet_ = false, onward_ = false;
};

} // namespace rr::sim
