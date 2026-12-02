#pragma once
// The projection the water is drawn with, held against a one-frame leap of the field of view.
//
// The game's zoom moves tan(FOV/2) by about 2 % a frame at 120 fps. A change past the step (at least 4 %, 5 dt at a low
// frame rate) stands only when the next frame confirms it within 1 %, or when it lasts three frames (a fast change at a
// low frame rate). A stale matrix of an earlier zoom frame still in the game's 2 MB constant upload, or another camera of
// the same kind, put single frames at another FOV (the user's log, 2026-11-04, 22:32: 39.99, 32.14, 43.30 deg in a zoom),
// and the water was drawn 25 % off for that frame. Another kind of camera (near plane, depth convention) is followed at
// once: its own selection (three scans in a row) already guards it.

#include "simulation/projection_finder.h"

namespace rr::sim {

class ProjectionSteadier {
public:
    enum class Event { None, Followed, HeldBack, Jumped, SpikeDropped };
    struct Result {
        ProjectionInfo drawn;
        Event event = Event::None;
        ProjectionInfo dropped; // Event::SpikeDropped: the single frame's projection that was never drawn
    };
    // One frame: `q` the projection found for it, `dt` the frame time (s).
    Result Step(const ProjectionInfo& q, double dt);
    const ProjectionInfo& Drawn() const { return drawn_; }
    void Reset() { *this = ProjectionSteadier{}; }

    static bool SameKind(const ProjectionInfo& a, const ProjectionInfo& b);
    static double StepLimit(double dt);

private:
    ProjectionInfo drawn_, pending_;
    bool pendingSet_ = false;
    int leapFrames_ = 0;
};

} // namespace rr::sim
