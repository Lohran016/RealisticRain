#include "simulation/environment.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

GlassBasis MakeWindshieldBasis(double rakeDeg) {
    const double t = rakeDeg * kPi / 180.0;
    GlassBasis b;
    b.u = {1.0, 0.0, 0.0};
    b.v = {0.0, std::cos(t), std::sin(t)};
    b.n = {0.0, std::sin(t), -std::cos(t)};
    return b;
}

Vec3 RelativeAirCabin(const MotionInputs& in) {
    // World wind -> vehicle space -> minus the truck's own velocity -> cabin space.
    const Vec3 windVehicle = RotateInverse(in.truckOrientation, in.windWorld) * in.windScale;
    const Vec3 rel = windVehicle - in.velocity * in.speedScale;
    return RotateInverse(in.cabinOrientation, rel);
}

GlassForces ComputeGlassForces(const MotionInputs& in, const GlassBasis& b) {
    GlassForces f;
    const Vec3 gWorld{0.0, -9.81, 0.0};
    f.gravityCabin = RotateInverse(in.cabinOrientation, RotateInverse(in.truckOrientation, gWorld)) * in.gravityScale;
    f.gravity = {Dot(f.gravityCabin, b.u), Dot(f.gravityCabin, b.v)};

    // Pseudo-force of the accelerating truck frame. Clamp: telemetry spikes (collisions, teleports) must not fling water.
    Vec3 a = RotateInverse(in.cabinOrientation, in.acceleration);
    const double am = Length(a);
    if (am > 8.0) a = a * (8.0 / am);
    const Vec3 pseudo = -a;
    f.inertial = {Dot(pseudo, b.u), Dot(pseudo, b.v)};

    f.relativeAirCabin = RelativeAirCabin(in);
    f.airSpeedNormal = std::max(0.0, -Dot(f.relativeAirCabin, b.n));
    f.airTangential = {Dot(f.relativeAirCabin, b.u), Dot(f.relativeAirCabin, b.v)};
    // Yaw angle of the relative flow; the stagnation point moves toward the windward side (physics report 3.4).
    const double forward = std::max(0.1, f.relativeAirCabin.z); // air streaming back past the cab (+Z)
    const double yaw = std::atan2(-f.relativeAirCabin.x, forward); // positive when air comes from the right
    f.stagnationShiftX = std::clamp(1.5 * std::sin(yaw), -0.8, 0.8);
    return f;
}

} // namespace rr::sim
