#include "simulation/projection_filter.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

bool ProjectionSteadier::SameKind(const ProjectionInfo& a, const ProjectionInfo& b) {
    return a.reversedZ == b.reversedZ && std::fabs(a.nearPlane - b.nearPlane) < 0.1 * b.nearPlane;
}

// The game's zoom moves tan(FOV/2) by about 4.6 of itself a second on average (55 to 27 deg in a fifth of a second) and faster
// in its middle: 7 a second leaves that room at any frame rate (12 % a frame at 60 fps), while the single frames seen (21 % in
// the user's log) stay above it down to 35 fps. At 5 a second the zoom's quickest frames at 60 fps were held back one after
// the other, and the water - and a veil of condensation, on which it showed at once - trailed the picture (2026-11-09).
double ProjectionSteadier::StepLimit(double dt) { return std::max(0.04, 7.0 * std::clamp(dt, 0.0, 0.1)); }

ProjectionSteadier::Result ProjectionSteadier::Step(const ProjectionInfo& q, double dt) {
    Result r;
    if (!q.valid) {
        drawn_ = q;
        pendingSet_ = false;
        leapFrames_ = 0;
        r.drawn = drawn_;
        return r;
    }
    const bool comparable = drawn_.valid && SameKind(q, drawn_);
    const double leap = comparable ? std::fabs(q.tanHalfFovY - drawn_.tanHalfFovY) / drawn_.tanHalfFovY : 0.0;
    if (!comparable || leap <= StepLimit(dt)) {
        r.event = drawn_.valid && pendingSet_ ? Event::SpikeDropped : Event::Followed;
        if (r.event == Event::SpikeDropped) r.dropped = pending_;
        pendingSet_ = false;
        leapFrames_ = 0;
        drawn_ = q;
        r.drawn = drawn_;
        return r;
    }
    ++leapFrames_;
    const bool confirmed = pendingSet_ && std::fabs(q.tanHalfFovY - pending_.tanHalfFovY) <= 0.01 * pending_.tanHalfFovY;
    // A zoom at a low frame rate leaps every frame: this one goes on the way the last one went - to the same side of what is
    // drawn and at least as far. A change under way, not a stray frame (that one comes back): followed now, one frame late,
    // not after three.
    const double was = pendingSet_ ? pending_.tanHalfFovY - drawn_.tanHalfFovY : 0.0, now = q.tanHalfFovY - drawn_.tanHalfFovY;
    const bool onward = pendingSet_ && was * now > 0.0 && std::fabs(now) >= std::fabs(was);
    if (confirmed || onward || leapFrames_ >= 3) {
        pendingSet_ = false;
        leapFrames_ = 0;
        drawn_ = q;
        r.event = Event::Jumped;
        r.drawn = drawn_;
        return r;
    }
    if (pendingSet_) {
        // The frame before leapt elsewhere and this one leaps again, not to it: that one was a single frame.
        r.dropped = pending_;
        r.event = Event::SpikeDropped;
    } else {
        r.event = Event::HeldBack;
    }
    pending_ = q;
    pendingSet_ = true;
    r.drawn = drawn_;
    return r;
}

} // namespace rr::sim
