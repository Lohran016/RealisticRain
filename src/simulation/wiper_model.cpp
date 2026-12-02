#include "simulation/wiper_model.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

WiperTiming TimingFor(WiperMode mode) {
    // Scania S / Mercedes Actros / MAN TGX values from the game data: intermittent (2.0 s + 2.0 s), slow 2.0 s, fast 1.0 s.
    switch (mode) {
    case WiperMode::Intermittent: return {2.0, 2.0};
    case WiperMode::Slow: return {2.0, 0.0};
    case WiperMode::Fast: return {1.0, 0.0};
    case WiperMode::Fastest: return {0.8, 0.0};
    case WiperMode::Off: break;
    }
    return {2.0, 0.0};
}

std::vector<WiperArm> DefaultTandemLayout(double w, double h) {
    (void)h;
    const double length = std::min(0.72, 0.29 * w);
    std::vector<WiperArm> arms(2);
    arms[0].pivot = {-0.26 * w, -0.03};
    arms[1].pivot = {0.075 * w, -0.03};
    for (auto& a : arms) {
        a.length = length;
        a.inner = 0.17 * length;
        a.parkAngle = 0.03;
        a.sweepAngle = 100.0 * kPi / 180.0;
    }
    return arms;
}

void WiperModel::Update(double dt, WiperMode requested) {
    prevPhase_ = phase_;
    mode_ = requested;
    dt = std::clamp(dt, 0.0, 0.1);
    if (!sweeping_) {
        // A pause left over from an intermittent cycle belongs to that mode: switched off, or to a mode that sweeps without
        // pauses, the blades start at once (kept, the model's first sweep came up to 2 s after the real blades').
        if (requested == WiperMode::Off || TimingFor(requested).pauseSeconds <= 0.0) pauseLeft_ = 0.0;
        if (requested == WiperMode::Off) return;
        if (pauseLeft_ > 0.0) {
            pauseLeft_ -= dt;
            if (pauseLeft_ > 0.0) return;
        }
        sweeping_ = true;
        phase_ = prevPhase_ = 0.0;
    }
    const WiperTiming t = TimingFor(requested == WiperMode::Off ? WiperMode::Slow : requested);
    phase_ += dt / t.sweepSeconds;
    if (phase_ >= 1.0) {
        // Cycle complete: park, and go on at once unless switched off or intermittent - with the time past the end: dropped
        // every cycle, the model fell behind the real blades by half a frame per cycle.
        prevPhase_ = std::min(prevPhase_, 1.0);
        if (requested == WiperMode::Off || t.pauseSeconds > 0.0) {
            phase_ = 0.0;
            sweeping_ = false;
            pauseLeft_ = t.pauseSeconds;
        } else {
            phase_ = std::min(phase_ - 1.0, 0.999);
        }
    }
}

void WiperModel::Sync(double sweepFactor, int direction, double ahead) {
    const double s = std::clamp(sweepFactor, 0.0, 1.0);
    const WiperTiming t = TimingFor(mode_ == WiperMode::Off ? WiperMode::Slow : mode_);
    if (direction == 0) {
        // Standing in its park position: the model waits there too (an intermittent pause starts over). Standing anywhere
        // else is a reversal: the model's phase holds.
        if (s < 0.02) {
            if (sweeping_) pauseLeft_ = t.pauseSeconds;
            sweeping_ = false;
            phase_ = prevPhase_ = 0.0;
        }
        return;
    }
    // SweepFactor = (1 - cos 2 pi phase) / 2: the first half of the cycle goes out, the second comes back.
    const double out = std::acos(1.0 - 2.0 * s) / kTwoPi;
    double phase = (direction > 0 ? out : 1.0 - out) + std::max(ahead, 0.0) / t.sweepSeconds;
    phase -= std::floor(phase);
    sweeping_ = true;
    pauseLeft_ = 0.0;
    phase_ = prevPhase_ = phase;
}

double WiperModel::SweepFactor() const { return 0.5 * (1.0 - std::cos(kTwoPi * phase_)); }

double WiperModel::Angle(std::size_t arm) const {
    if (arm >= arms_.size()) return 0.0;
    return arms_[arm].parkAngle + arms_[arm].sweepAngle * SweepFactor();
}

double WiperModel::PrevAngle(std::size_t arm) const {
    if (arm >= arms_.size()) return 0.0;
    // When a cycle wrapped during the last update the blade passed through the far end back to park: report the
    // previous phase clamped to the cycle so the swept interval stays continuous.
    return arms_[arm].parkAngle + arms_[arm].sweepAngle * 0.5 * (1.0 - std::cos(kTwoPi * std::min(prevPhase_, 1.0)));
}

} // namespace rr::sim
