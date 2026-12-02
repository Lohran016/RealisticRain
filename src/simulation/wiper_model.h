#pragma once
// Windshield wiper kinematics in glass space. Each arm rotates about its pivot between the park angle and
// park + sweep; one cycle (up and back) follows a raised-cosine profile so the blade decelerates at the reversals
// like the real linkage. Default timings come from the game's own truck data (interior *.sui wiper_duration_and_delay).

#include <cstddef>
#include <vector>

#include "utils/vec.h"

namespace rr::sim {

enum class WiperMode : int { Off = 0, Intermittent = 1, Slow = 2, Fast = 3, Fastest = 4 };

struct WiperTiming {
    double sweepSeconds; // duration of one full cycle (up and back)
    double pauseSeconds; // rest between cycles (intermittent)
};
WiperTiming TimingFor(WiperMode mode);

struct WiperArm {
    Vec2 pivot;          // glass space (m), may lie slightly below the glass
    double length = 0.7; // blade tip radius (m)
    double inner = 0.12; // blade starts this far from the pivot (m)
    double offset = 0.0; // signed distance of the blade's line from the pivot, left of its direction (m); 0: along the arm
    double parkAngle = 0.0;              // radians, counter-clockwise from +u (pointing right): the blade's direction
    double sweepAngle = 100.0 * kPi / 180.0;
    // A pantograph (2026-11-12, GameBladeFit): the blade keeps one direction, bladeDir (rad, counter-clockwise from +u), while its
    // middle runs on a circle of pantoRadius (m) about the pivot; the arm's angles (park, sweep) are its middle's. `inner` and
    // `length` are then the blade's ends in the arm's space (shaders/common/arm_space.hlsli): pantoShift plus their distance along
    // bladeDir from the middle, pantoShift above the blade's half length. offset is 0. pantoRadius 0: a plain arm.
    double pantoRadius = 0.0;
    double bladeDir = 0.0;
    double pantoShift = 0.0;
    bool Pantograph() const { return pantoRadius > 0.0; }
};

// Tandem layout typical of European cab-overs (both blades park along the bottom edge pointing right).
std::vector<WiperArm> DefaultTandemLayout(double glassWidth, double glassHeight);

class WiperModel {
public:
    void SetLayout(std::vector<WiperArm> arms) { arms_ = std::move(arms); }
    const std::vector<WiperArm>& Arms() const { return arms_; }
    void Update(double dt, WiperMode requested);
    // The real blades' phase (sweep factor 0 parked .. 1 out, direction +1 going out, -1 coming back, 0 standing), seen
    // `ahead` seconds ago: the model goes on from there when the real blades can no longer be followed.
    void Sync(double sweepFactor, int direction, double ahead);

    double Angle(std::size_t arm) const;      // current blade angle (radians)
    double PrevAngle(std::size_t arm) const;  // angle at the start of the last update
    bool Moving() const { return sweeping_; }
    double Phase() const { return phase_; }   // 0..1 within the current cycle
    WiperMode Mode() const { return mode_; }
    double SweepFactor() const;               // 0 parked .. 1 fully deployed

private:
    std::vector<WiperArm> arms_;
    WiperMode mode_ = WiperMode::Off;
    bool sweeping_ = false;
    double phase_ = 0.0, prevPhase_ = 0.0;
    double pauseLeft_ = 0.0;
};

} // namespace rr::sim
