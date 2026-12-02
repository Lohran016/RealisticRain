#pragma once
// Converts the truck's motion (telemetry) and the ambient wind into the forces the water feels in the plane of the
// windshield ("glass space": u right, v up along the glass, n outward).

#include <cmath>

#include "utils/vec.h"

namespace rr::sim {

struct GlassBasis {
    Vec3 u; // right
    Vec3 v; // up along the glass (tilted back by the rake)
    Vec3 n; // outward normal (forward and slightly up)
};

// Cabin space: X right, Y up, Z backwards. The windshield top leans back (+Z) by rakeDeg from vertical.
GlassBasis MakeWindshieldBasis(double rakeDeg);

struct MotionInputs {
    Euler truckOrientation;   // world placement orientation
    Euler cabinOrientation;   // cabin offset orientation (cabin suspension)
    Vec3 velocity;            // vehicle space m/s
    Vec3 acceleration;        // vehicle space m/s^2 (already low-pass filtered)
    Vec3 windWorld;           // air velocity in world space (where the air moves to), m/s
    double gravityScale = 1.0;
    double windScale = 1.0;
    double speedScale = 1.0;
};

struct GlassForces {
    Vec2 gravity;             // m/s^2 in glass plane
    Vec2 inertial;            // m/s^2 in glass plane
    double airSpeedNormal = 0;// m/s of relative air flowing into the glass
    Vec2 airTangential;       // m/s of relative air along the glass
    double stagnationShiftX = 0; // normalised (half-widths) shift of the stagnation point toward the windward side
    Vec3 relativeAirCabin;    // m/s relative air in cabin space
    Vec3 gravityCabin;        // m/s^2 gravity in cabin space
};

GlassForces ComputeGlassForces(const MotionInputs& in, const GlassBasis& basis);

// Relative velocity of falling raindrops (diameter-independent part: horizontal wind minus the truck) in cabin space.
Vec3 RelativeAirCabin(const MotionInputs& in);

// First-order low-pass filter for noisy telemetry accelerations (frame-rate independent).
inline Vec3 LowPass(Vec3 current, Vec3 target, double dt, double tau) {
    const double k = tau > 0.0 ? 1.0 - std::exp(-dt / tau) : 1.0;
    return current + (target - current) * k;
}

} // namespace rr::sim
