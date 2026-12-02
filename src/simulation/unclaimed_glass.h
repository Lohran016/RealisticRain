#pragma once
// Glass no pane holds, given a pane of its own (2026-11-16). With the engine's memory read the cab's slots are laid from the engine's
// own panes - the windshield, the door windows, the pane behind a door - and no view measures them again (the water stays put while
// the head looks round: the remaps the user disliked are gone). Glass the engine gives no pane, or that no slot takes, stayed dry: a
// sleeper's upper window off its side window's plane (the Western Star 5700XE, the Volvo VNL 2014), a skylight, glass beside a pane.
// The user (2026-11-16): "não teria como aproveitar a detecção de vidro do que receber do jogo e informar a posição para o que pega
// da memória". Each calibration view marks the cells of the game's glass with the outside behind them that lie on no active pane (the
// GameGlass view's lime: shaders/composite.hlsl GameGlassView), the planes they make are matched view to view, and one seen alike in
// kUnclaimedViews views takes a free slot of its facing - measured that once, then held: no view measures it again, it only grows
// where more glass no pane holds shows beside it. No D3D; unit tested (tests/test_unclaimed_glass.cpp).

#include <vector>

#include "simulation/glass_calibration.h"
#include "simulation/glass_mapping.h"

namespace rr::sim {

// A pane that holds glass: its plane and rectangle (GlassPlane: origin at the bottom centre, u across, v up, n out) and how far off
// its plane and past its rectangle its glass may lie (the composite's NearestPaneOr allowances, or more where the composite's own
// rules - the windshield's bent ends, its depth texture - decide).
struct HoldingPane {
    GlassPlane plane;
    double reach = 0.08;  // m off the plane
    double margin = 0.04; // m past the rectangle's sides and bottom
    double top = 0.04;    // m past its top
};
bool PaneHolds(const HoldingPane& h, const Vec3& p);

// The cabin-space point of grid cell i of `in` (false: no usable glass there).
bool CellGlassPoint(const GlassFitInput& in, int i, Vec3& p);

// Glass of grid cell i is unclaimed when it is the game's glass (coverage 0.5 and more, within in.maxDistance), the outside lies
// behind it (sceneDepth more than kUnclaimedBehind beyond the glass: a screen or a gauge cover has its dial right behind, the cabin's
// own glass the cabin) and no pane holds its point. `coverageOut` takes in.coverage for those cells and 0 for every other.
inline constexpr double kUnclaimedBehind = 0.5; // m (the GameGlass view's lime)
int UnclaimedCoverage(const GlassFitInput& in, const float* sceneDepth, const std::vector<HoldingPane>& panes, std::vector<float>& coverageOut);

// A plane of unclaimed glass in one view, measured as a window is (SideWindowBasis of its normal; extents from the point
// normal * offset, the 2nd to 98th percentile of its points).
struct UnclaimedCandidate {
    GlassPane::Kind kind = GlassPane::Kind::Other;
    Vec3 normal;
    double offset = 0.0;
    double uMin = 0.0, uMax = 0.0, vMin = 0.0, vMax = 0.0;
    int cells = 0;
    double spread = 0.0;
};
inline constexpr int kUnclaimedMinCells = 40;      // a plane's cells in one view (of 160 x 90)
inline constexpr double kUnclaimedMinSize = 0.10;  // m: its shorter side at least
inline constexpr double kUnclaimedMaxSize = 2.6;   // m: its longer side at most
// The planes FindGlassPanes found in the unclaimed cells: not the windshield's facing (its glass and ends are the windshield's rules'),
// not the cabin's own glass, of kUnclaimedMinCells cells and a window's size.
std::vector<UnclaimedCandidate> UnclaimedCandidates(const std::vector<GlassPane>& panes);

// The same plane view after view: kUnclaimedViews views over kUnclaimedSpan seconds at least, within kUnclaimedDeg and kUnclaimedOff,
// their rectangles overlapping. Its rectangle is the union of the views' (a view sees a part of a glass).
inline constexpr int kUnclaimedViews = 3;
inline constexpr double kUnclaimedSpan = 1.0;  // s
inline constexpr double kUnclaimedDeg = 5.0;   // deg between normals
inline constexpr double kUnclaimedOff = 0.03;  // m between offsets
class UnclaimedTracker {
public:
    struct Track {
        UnclaimedCandidate c; // normal and offset of the first view, the rectangle the union of all
        int views = 0;
        double firstAt = 0.0, lastAt = 0.0;
        int lastView = -1;
        bool taken = false;
    };
    // One view's candidates (view: the calibration's number - two candidates of one view count once).
    void Add(const std::vector<UnclaimedCandidate>& cs, double time, int view);
    // Tracks seen enough and not yet taken.
    std::vector<Track*> Ready(double time);
    // Tracks not seen for this long are forgotten.
    void Forget(double time, double after = 30.0);
    void Clear() { tracks_.clear(); }
    const std::vector<Track>& Tracks() const { return tracks_; }

private:
    std::vector<Track> tracks_;
};
bool SamePlane(const UnclaimedCandidate& a, const UnclaimedCandidate& b);
bool RectsOverlap(const UnclaimedCandidate& a, const UnclaimedCandidate& b);

// The slot a plane of unclaimed glass may take: glass facing a side, its cab window slot when it lies behind the driver (its middle
// more than kBehindDriver behind `eye`), else its lower window slot, and the other of the two when that one is taken; facing up, the
// roof window's; facing back, the rear window's; -1 when that slot is taken (`known`, by slot: true when the slot holds a window) or
// the facing fits none. A forward-facing plane takes none.
int FreeSlotFor(const UnclaimedCandidate& c, const Vec3& eye, const bool known[kPaneSlots]);
// The middle of a candidate's rectangle (cabin space).
Vec3 CandidateMiddle(const UnclaimedCandidate& c);

} // namespace rr::sim
