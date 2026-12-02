#pragma once
// The choice of the scene depth among a frame's depth buffers (FrameTracker::EndFrame), without D3D: unit tested.

#include <cstddef>
#include <span>

namespace rr::gfx {

struct DepthCandidate {
    unsigned width = 0, height = 0, samples = 1;
    unsigned draws = 0;
    bool withColor = false;   // bound together with a color target of its own size (not a shadow map or a depth-only pass)
    bool lastGbuffer = false; // the frame's last pass with several render targets had it bound (a deferred view's G-buffer)
    bool current = false;     // the choice so far
    bool mainView = false;    // the main view's depth of a picture drawn as several views (FrameTracker::ViewLayout)
};

// The scene depth: single-sample, bound with a color target of its size, drawn into this frame, from a quarter of the back
// buffer's width and height on (the game's render scale goes down to 25 %). None while the back buffer's size is unknown (the
// swap chain is being recreated).
//
// In a deferred frame it is the depth of the last deferred view. The game renders its auxiliary deferred views first - a
// 512x512 reflection probe (six cube faces and a G-buffer), a 512x1024 view - because the main view's lighting reads them;
// at a 1080p output they pass the size test, and the probe can take more draws than a main view that looks at an empty
// field. No aspect test: with snowymoon at 75 % the game renders 1440x1080 into a 1920x1080 back buffer (measured).
//
// A picture drawn as several views side by side (the game's multi-monitor modes): the main view's depth before all, when it
// passes the tests - each view may render at a size of its own (a player's log: 2558x1440 and 1928x1440), and the last one
// drawn need not be the main one.
//
// Otherwise (no G-buffer, or its depth fails the tests above) the one with the most draws; the current choice is kept until
// another has a clear majority (1.5 times its draws).
//
// Returns the index into `c`, or -1.
inline int ChooseSceneDepth(std::span<const DepthCandidate> c, unsigned bbWidth, unsigned bbHeight, unsigned minScale) {
    if (bbWidth == 0 || bbHeight == 0) return -1;
    auto eligible = [&](const DepthCandidate& d) {
        return d.samples == 1 && d.withColor && d.draws > 0 && d.width * minScale >= bbWidth && d.height * minScale >= bbHeight;
    };
    for (std::size_t i = 0; i < c.size(); ++i)
        if (c[i].mainView && eligible(c[i])) return static_cast<int>(i);
    int best = -1, current = -1;
    for (std::size_t i = 0; i < c.size(); ++i) {
        if (!eligible(c[i])) continue;
        const int k = static_cast<int>(i);
        if (c[i].lastGbuffer) return k;
        if (c[i].current) current = k;
        if (best < 0 || c[i].draws > c[best].draws) best = k;
    }
    if (current >= 0 && best != current && c[best].draws * 2 < c[current].draws * 3) return current;
    return best;
}

// Robustness item 3 (2026-11-16): the scene depth told by the game's own raindrop draw. The game draws its drops on the cab's
// glass (its raindrop pixel shader, known by its content) with the scene depth bound - measured in ETS2 1.62.3.3 and ATS 1.62.2.2,
// in rain and in dry weather (sessions er01, ar01, er02) - so the depth bound there is the scene's, whatever the structural rule
// above made of the frame. FrameTracker takes the frame's drop pass with the largest target (the main view's, not a mirror's) as
// the anchor; this decides what is done with it:
//   Agree  the anchor is the depth in use: it is confirmed (usable at once, and the structural rule cannot move away from it);
//   Adopt  the anchor is taken: at once while no usable depth is bound this frame, else once the same anchor held kAnchorStreak
//          frames in a row (a mirror or a view of a frame going to and fro must not move a working depth);
//   Wait   another usable depth is bound and the anchor has not held long enough yet: the structural rule decides this frame;
//   None   no anchor this frame.
struct DropAnchorInput {
    bool present = false;        // a raindrop pass's depth seen this frame (main view, single-view picture)
    int streak = 0;              // frames in a row with this same anchor (identity and description), this one included
    bool equalsCurrent = false;  // the anchor is the depth in use (identity and description)
    bool currentUsable = false;  // a scene depth is in use and published
    bool currentPresent = false; // the depth in use was bound this frame
};
enum class DropAnchorAction { None, Agree, Adopt, Wait };
inline DropAnchorAction ResolveDropAnchor(const DropAnchorInput& in, int streakNeeded) {
    if (!in.present) return DropAnchorAction::None;
    if (in.equalsCurrent) return DropAnchorAction::Agree;
    if (!in.currentUsable || !in.currentPresent) return DropAnchorAction::Adopt;
    return in.streak >= streakNeeded ? DropAnchorAction::Adopt : DropAnchorAction::Wait;
}

} // namespace rr::gfx
