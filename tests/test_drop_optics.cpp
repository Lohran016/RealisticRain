#include "test_framework.h"

#include <cmath>

#include "common/drop_optics.hlsli"

using namespace rr;
using hlsl::float2;

namespace {

constexpr double kN = 1.333;

// The deviation the composite took before the view's own angle counted: a ray along the pane's normal, the surface tilted by `tilt`.
double NormalDeviation(double tilt) { return std::asin(kN * std::sin(tilt)) - tilt; }

} // namespace

// Seen straight through the pane, the ray leaves toward the drop's axis (uphill) by asin(n sin(tilt)) - tilt: the composite's
// formula of before, to float precision, for every tilt short of total reflection and whatever way the slope runs.
RR_TEST(DropOptics_StraightThroughIsTheOldDeviation) {
    for (int dir = 0; dir < 8; ++dir) {
        const double a = dir * 0.7853981633974483;
        for (double tilt = 0.0; tilt < 0.84; tilt += 0.02) { // (the critical angle is 48.6 deg = 0.848 rad)
            const double slope = std::tan(tilt);
            float2 out{};
            float cosI = 0.0f;
            const bool through = hlsl::RefractThroughWater(float2{static_cast<float>(slope * std::cos(a)), static_cast<float>(slope * std::sin(a))},
                                                           float2{0.0f, 0.0f}, out, cosI);
            RR_CHECK(through);
            const double want = std::tan(NormalDeviation(tilt));
            RR_CHECK_NEAR(out.x, want * std::cos(a), 2e-5);
            RR_CHECK_NEAR(out.y, want * std::sin(a), 2e-5);
            RR_CHECK_NEAR(cosI, std::cos(tilt), 1e-6);
        }
    }
}

// Flat water leaves the view where it was, at any angle: the glass and the water are a slab.
RR_TEST(DropOptics_FlatWaterDoesNotDeviate) {
    for (double deg = 0.0; deg <= 80.0; deg += 5.0) {
        const float t = static_cast<float>(std::tan(deg * 0.017453292519943295));
        float2 out{};
        float cosI = 0.0f;
        RR_CHECK(hlsl::RefractThroughWater(float2{0.0f, 0.0f}, float2{0.6f * t, -0.8f * t}, out, cosI));
        RR_CHECK_NEAR(out.x, 0.6f * t, 2e-4 * (1.0 + t));
        RR_CHECK_NEAR(out.y, -0.8f * t, 2e-4 * (1.0 + t));
        // (the ray inside the water: sin = sin(view) / n)
        RR_CHECK_NEAR(cosI, std::sqrt(1.0 - std::pow(std::sin(deg * 0.017453292519943295) / kN, 2.0)), 1e-5);
    }
}

// Total reflection: straight through it starts at the critical tilt, 48.6 deg. Seen 60 deg off the normal along +x, the ray inside
// the water leans 40.5 deg toward +x: a surface whose normal leans toward -x (rising toward +x) meets it more steeply and reflects
// from a tilt of about 8 deg on, and one leaning with it (rising toward -x) lets it out up to about 89 deg.
RR_TEST(DropOptics_TotalReflectionMovesWithTheView) {
    float2 out{};
    float cosI = 0.0f;
    const double critical = std::asin(1.0 / kN);
    RR_CHECK(hlsl::RefractThroughWater(float2{static_cast<float>(std::tan(critical - 0.02)), 0.0f}, float2{0.0f, 0.0f}, out, cosI));
    RR_CHECK(!hlsl::RefractThroughWater(float2{static_cast<float>(std::tan(critical + 0.02)), 0.0f}, float2{0.0f, 0.0f}, out, cosI));
    const float view = static_cast<float>(std::tan(60.0 * 0.017453292519943295));
    const double inWater = std::asin(std::sin(60.0 * 0.017453292519943295) / kN); // 40.5 deg
    // The surface's normal is (-grad, 1): a slope rising toward +x turns it toward -x, away from the ray: incidence = inWater + tilt.
    const double firstUp = critical - inWater;
    RR_CHECK(firstUp > 0.12 && firstUp < 0.16); // about 8 deg
    RR_CHECK(hlsl::RefractThroughWater(float2{static_cast<float>(std::tan(firstUp - 0.02)), 0.0f}, float2{view, 0.0f}, out, cosI));
    RR_CHECK(!hlsl::RefractThroughWater(float2{static_cast<float>(std::tan(firstUp + 0.02)), 0.0f}, float2{view, 0.0f}, out, cosI));
    RR_CHECK_NEAR(out.x, view, 1e-6); // (reflected: the direction is given back as it came)
    // Rising toward -x the normal turns with the ray: incidence = |inWater - tilt|, through at 60 deg of tilt and at 85.
    RR_CHECK(hlsl::RefractThroughWater(float2{-static_cast<float>(std::tan(1.047)), 0.0f}, float2{view, 0.0f}, out, cosI));
    RR_CHECK(hlsl::RefractThroughWater(float2{-static_cast<float>(std::tan(1.48)), 0.0f}, float2{view, 0.0f}, out, cosI));
}

// The ray obeys Snell's law in the plane of incidence at any view: the angle between the ray leaving and the surface's normal has
// n times the sine of the angle of incidence.
RR_TEST(DropOptics_SnellAtAnObliqueView) {
    const float2 views[] = {{0.3f, 0.2f}, {1.2f, -0.4f}, {-0.8f, 1.5f}, {2.0f, 0.0f}};
    const float2 grads[] = {{0.1f, 0.0f}, {-0.3f, 0.2f}, {0.05f, -0.5f}, {0.4f, 0.4f}};
    int through = 0;
    for (const float2 v : views)
        for (const float2 g : grads) {
            float2 out{};
            float cosI = 0.0f;
            if (!hlsl::RefractThroughWater(g, v, out, cosI)) continue;
            ++through;
            const double gl = std::sqrt(1.0 + g.x * g.x + g.y * g.y);
            const double nx = -g.x / gl, ny = -g.y / gl, nz = 1.0 / gl;
            const double ol = std::sqrt(1.0 + out.x * out.x + out.y * out.y);
            const double cosOut = (out.x * nx + out.y * ny + nz) / ol;
            const double sinIn = std::sqrt(std::max(0.0, 1.0 - static_cast<double>(cosI) * cosI));
            const double sinOut = std::sqrt(std::max(0.0, 1.0 - cosOut * cosOut));
            RR_CHECK_NEAR(sinOut, kN * sinIn, 2e-4);
        }
    RR_CHECK(through >= 10);
}
