#pragma once
// The game's own wiper arms, measured on the windshield. The composite records what lies just outside the glass (a few
// centimetres beyond it along the view ray); the parts of it that move are the blades. Each blade shows as a straight
// band. An arm and its blade turn rigidly about the arm's pivot, but the blade is mounted beside the arm's line: its
// line misses the pivot by a fixed offset. So the blade's direction turns by exactly the arm's rotation: every band's
// line passes the pivot at the same signed distance, and the blade's tip stays on one circle about the pivot.
// With the arms known, the GPU tracker follows the blade angle (the blade's direction) every frame (shaders/wiper.hlsl).
//
// The lines alone leave one direction weak: sliding the pivot along the blade's mean normal while the offset takes the
// slide back moves every line only by slide * (1 - cos(angle from the mean)), so model error (parallax, the glass's
// curvature, cut ends) decides it. The tips (first order there), a reference (the stored or locked arm, a tandem
// partner) and hysteresis decide it instead, and a locked arm keeps its identity and its last good fit.

#include <cstddef>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "simulation/wiper_model.h"
#include "utils/vec.h"

namespace rr::sim {

// A blade (or arm) seen in one frame: points p = point + dir * t, t in [tMin, tMax] (glass space, metres).
struct BladeLine {
    Vec2 point;
    Vec2 dir; // unit
    double tMin = 0.0, tMax = 0.0;
    int inliers = 0;
};

// Up to `maxLines` straight bands in the moving contact points of one frame, longest support first (RANSAC + least
// squares); a band needs `minInliers` points within `tolerance` of its line spread over at least `minLength`.
std::vector<BladeLine> FindBladeLines(const std::vector<Vec2>& points, int maxLines = 2, double tolerance = 0.012, int minInliers = 20,
                                      double minLength = 0.15);

// The wipers' bands in one frame: dense ones only (no line through scattered texels), one per wiper (of an arm and its
// blade side by side, the blade), at most WiperCalibrator::kMaxArms.
std::vector<BladeLine> BladeBands(const std::vector<Vec2>& points);

class WiperCalibrator {
public:
    // How many arms the truck really has is counted from the bands seen together (up to kMaxArms).
    static constexpr int kMaxArms = 4;
    // Beyond these a fit is no wiper of a truck (m, glass space; y from the glass's lower edge). The blades measured so
    // far lie 0.15 m (DAF XF) and 0.19..0.28 m (DAF 2021) beside their arms' pivots.
    static constexpr double kMaxOffset = 0.30;
    static constexpr double kPivotYMin = -0.40, kPivotYMax = 0.05;
    static constexpr double kMinBladeSpan = 0.30;

    // How well an arm is measured (stored with it, reported in the status).
    struct Quality {
        int bands = 0;          // bands in the fit
        int whole = 0;          // of those, seen to the tip (the tip circle's rows)
        double spreadDeg = 0.0; // range of blade angles they cover
        double rmsMm = 0.0;     // line residual
        double sigmaSMm = 0.0;  // uncertainty of the pivot along the weak direction
    };
    struct Result {
        int id = -1;          // stable from lock to Reset
        WiperArm arm;         // the last good fit, with the reach seen so far
        Quality quality;      // of that fit
        bool fresh = false;   // refitted from this frame's bands (else held)
        bool converged = false;
        bool stored = false;  // installed by SetStored
        int changes = 0;      // accepted (not blended) changes since lock
    };
    enum class StoreState { None, Confirming, Confirmed, Rejected };

    // Starting guess (the typical layout for the glass): orders and orients the first bands. Clears everything.
    void SetPrior(const std::vector<WiperArm>& arms);
    // A new starting guess (the glass resized while unmeasured) for the arms not locked yet; keeps every band.
    void UpdatePrior(const std::vector<WiperArm>& arms);
    // The windshield's size: band tips within 3 cm of its edges are cut, not the blade's own tip. 0: unknown.
    void SetGlass(double width, double height);
    // Arms stored for this truck: locked at once (and taken as applied), then confirmed by the first 20 full-view frames
    // (median line residual under 1.5 cm); otherwise dropped and measured from scratch.
    void SetStored(const std::vector<WiperArm>& arms, const std::vector<Quality>& quality = {});
    // The glass coordinates moved: p' = A p + b with A = {a[0] a[1]; a[2] a[3]} (rigid). Bands, fits and references
    // move along; nothing is cleared.
    void Transform(const double a[4], Vec2 b);

    // The moving contact points of one frame. fullView: every arm's reach mostly on screen - only such frames count
    // the arms, confirm stored ones and count towards convergence.
    void AddFrame(const std::vector<Vec2>& movingPoints, bool fullView = true);

    // Ready: at least one arm locked. Arms(): every locked arm, in a fixed order (pivot x at lock), the last good fit
    // when this frame's refit fails. The count only grows until Reset.
    bool Ready() const;
    std::vector<WiperArm> Arms() const;
    std::vector<Result> Results() const;
    // The best guess before (or beside) the locked arms, left to right: locked arms, partial fits of the others, or the
    // prior when nothing was seen. For the model's wiping while the measurement is not done.
    std::vector<WiperArm> Provisional() const;
    // Per arm in Arms() order: enough full-view frames since lock and steady - it proposes no more changes.
    bool Converged(std::size_t arm) const;
    bool AllConverged() const;
    // Whether Arms() differs from what was last marked applied (an arm added, a pivot or offset moved by over 1 cm, the
    // reach by over 1 cm, the stroke by over 2 deg), and the first such difference.
    bool ChangedSinceApply() const;
    std::string ChangeReason() const;
    void MarkApplied();
    StoreState Store() const { return store_; }

    int Frames() const { return frames_; }
    int Lines(std::size_t arm) const; // bands collected, Arms() order
    void Reset();                     // measure from scratch with the current prior
    // Per arm: bands, fit, lock state.
    std::string Diagnostics() const;

private:
    struct Band {
        Vec2 nearEnd, farEnd, dir; // dir from the end nearer the pivot outward
        double length = 0.0;
        bool nearInGlass = true, farInGlass = true; // 3 cm inside the glass's edges (true when its size is unknown)
        bool merged = false; // far longer than the bands of all arms: two blades lined up (near park)
    };
    struct Fit {
        Vec2 pivot;
        double offset = 0.0, tip = 0.0; // tip: the radius of the blade's tip circle
    };
    struct ArmFit {
        int key = 0; // unique per ArmFit (tandem partners)
        int id = -1; // given at lock
        WiperArm prior;
        std::vector<Band> bands;
        Vec2 lastCentre;
        int lastSeen = 0;
        bool seen = false, gotBand = false;
        // This frame's refit (the candidate).
        bool fitted = false, fresh = false, everFitted = false;
        bool tipFit = false;                     // placed with its tip circle (else from its lines alone)
        bool weakFixed = false, weakByPartner = false; // the slide taken from the reference (a tandem partner)
        WiperArm fit;
        Fit cand;
        Quality q;
        Vec2 n0;                           // the bands' mean normal: the weak direction
        double candLo = 0.0, candHi = 0.0; // stroke seen (unwrapped blade angles)
        // Locked: the last good fit and its reach.
        bool locked = false, stored = false, converged = false, goodTipFit = false;
        WiperArm lastGood;
        Fit good;
        Quality lastGoodQ;
        double lockX = 0.0, centre = 0.0, lo = 0.0, hi = 0.0;
        bool parkLow = true;
        int stableRefits = 0, changes = 0, fullFrames = 0;
        std::deque<WiperArm> history; // last good fit after each full-view refit (convergence)
        std::vector<std::pair<int, int>> parallel; // partner key -> frames with both bands parallel within 3 deg
    };
    struct PoolBand {
        int frame = 0;
        Vec2 centre;
        BladeLine line;
        bool merged = false;
    };

    void Restart();
    ArmFit NewArm(const WiperArm& prior);
    void AddBand(ArmFit& a, const BladeLine& l, Vec2 centre, bool outward, bool merged);
    void Refit(ArmFit& a, const ArmFit* partner);
    void Update(ArmFit& a, bool fullView);
    void Lock(ArmFit& a);
    std::pair<double, double> ReachAbout(const ArmFit& a, const Fit& f, bool tipFit) const; // inner, tip radius
    std::pair<double, double> Score(const ArmFit& a, const Fit& f, Vec2 n0) const;          // robust cost, line RMS
    const ArmFit* Partner(const ArmFit& a) const;
    std::vector<const ArmFit*> LockedInOrder() const;
    WiperArm Output(const ArmFit& a, double harmonisedLength) const;
    double HarmonisedLength() const;
    bool InGlass(Vec2 p) const;

    std::vector<ArmFit> arms_;
    std::vector<WiperArm> prior_;
    WiperArm template_;                 // prior of an arm found later (park angle, typical reach)
    int bandCounts_[kMaxArms + 1] = {}; // full-view frames by the number of bands seen together (before any lock)
    int framesWithBands_ = 0;
    int frames_ = 0;
    int nextKey_ = 0, nextId_ = 0;
    double glassW_ = 0.0, glassH_ = 0.0;
    std::vector<PoolBand> pool_; // bands no arm explains (a new arm?)
    std::vector<std::pair<int, WiperArm>> applied_;
    StoreState store_ = StoreState::None;
    int confirmFrames_ = 0;
    std::vector<double> confirmResiduals_;
    std::deque<double> recentLengths_; // of the bands of all arms (what a blade's band is long)
};

} // namespace rr::sim
