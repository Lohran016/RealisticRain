#include "test_framework.h"

#include "simulation/drop_reference.h"

#include <cmath>

using namespace rr;
using namespace rr::sim;
using rr::hlsl::float2;

namespace {

constexpr float kRake = 10.0f * 3.14159265f / 180.0f;

hlsl::DropStepResult StepOnce(float volume, float2 pos, float2 vel, const hlsl::DropForceParams& fp, float dt = 1.0f / 60.0f,
                              bool sliding = false, float wetness = 0.0f) {
    hlsl::DropStepInput in{};
    in.position = pos;
    in.velocity = vel;
    in.volumeUl = volume;
    in.pinNoise = 1.0f;
    in.wetness = wetness;
    in.extraForce = float2(0.0f, 0.0f);
    in.sliding = sliding;
    return hlsl::StepDrop(in, fp, dt);
}

// Simulates one drop alone for `seconds`, returns displacement.
float2 Travel(float volume, float2 start, const hlsl::DropForceParams& fp, float seconds, float dt) {
    float2 p = start, v(0.0f, 0.0f);
    bool sliding = false;
    const int steps = static_cast<int>(std::round(seconds / dt));
    for (int i = 0; i < steps; ++i) {
        const auto r = StepOnce(volume, p, v, fp, dt, sliding);
        v = r.velocity;
        sliding = r.sliding;
        p += v * dt;
    }
    return p - start;
}

// Relative wind of a truck driving straight at `kmh` in still air, on a windshield raked kRake from vertical.
hlsl::DropForceParams Driving(float kmh) {
    auto fp = DefaultForceParams();
    const float v = kmh / 3.6f;
    fp.airSpeed = v * std::cos(kRake);
    fp.airTangential = float2(0.0f, v * std::sin(kRake));
    return fp;
}

// Outer band of the glass (near the right A-pillar and top corner), where the air accelerates around the cab.
const float2 kOuterBand(1.0f, 0.85f);

} // namespace

RR_TEST(Physics_CapGeometry) {
    const float theta = 45.0f * 3.14159265f / 180.0f;
    RR_CHECK_NEAR(hlsl::CapShapeFactor(3.14159265f / 2.0f), 2.0f * 3.14159265f / 3.0f, 1e-4); // hemisphere
    const float a = hlsl::ContactRadiusMm(10.0f, theta);
    RR_CHECK_NEAR(hlsl::CapShapeFactor(theta) * a * a * a, 10.0f, 1e-3);
    // Literature table (physics report): 10 uL at 45 deg -> a = 2.44 mm, h = 1.01 mm.
    RR_CHECK_NEAR(a, 2.44, 0.02);
    RR_CHECK_NEAR(hlsl::CapHeightMm(a, theta), 1.01, 0.02);
    // Merging keeps the cube law: a3 = cbrt(a1^3 + a2^3) for equal contact angles.
    const float a1 = hlsl::ContactRadiusMm(4.0f, theta);
    RR_CHECK_NEAR(hlsl::ContactRadiusMm(8.0f, theta), std::cbrt(2.0f * a1 * a1 * a1), 1e-4);
    // Large drops saturate at the puddle height 2 l_c sin(theta/2) (~2.1 mm at 45 deg).
    RR_CHECK_NEAR(hlsl::CapHeightMm(hlsl::ContactRadiusMm(500.0f, theta), theta), 2.0 * 2.73 * std::sin(theta / 2.0), 1e-3);
}

RR_TEST(Physics_AirflowStagnationPattern) {
    const auto fp = Driving(90.0f);
    const float2 atStagnation = hlsl::AirVelocityAt(float2(0.0f, 0.0f), fp);
    const float2 centre = hlsl::AirVelocityAt(float2(0.0f, 0.4f), fp);
    const float2 edge = hlsl::AirVelocityAt(kOuterBand, fp);
    // Calm near the stagnation point, ~1.2 x 0.8 x U at the edge.
    RR_CHECK(hlsl::length(atStagnation) < 0.25f * hlsl::length(edge));
    RR_CHECK(hlsl::length(centre) < hlsl::length(edge));
    RR_CHECK_NEAR(hlsl::length(edge), 1.2 * 0.8 * 25.0, 2.5);
    RR_CHECK(edge.x > 0.0f && edge.y > 0.0f); // outward and up toward the right A-pillar/top corner
    const float2 leftEdge = hlsl::AirVelocityAt(float2(-1.0f, 0.85f), fp);
    RR_CHECK(leftEdge.x < 0.0f); // symmetric: left side flows to the left
}

RR_TEST(Physics_SmallDropsStickBigDropsSlideAtRest) {
    const auto fp = DefaultForceParams();
    const float2 p(0.2f, 0.5f), still(0.0f, 0.0f);
    RR_CHECK(!StepOnce(0.5f, p, still, fp).sliding);
    RR_CHECK(!StepOnce(5.0f, p, still, fp).sliding);
    RR_CHECK(StepOnce(40.0f, p, still, fp).sliding);
    const float2 d = Travel(40.0f, p, fp, 1.0f, 1.0f / 120.0f);
    RR_CHECK(d.y < -0.02f);
    RR_CHECK_NEAR(d.x, 0.0, 1e-5);
}

RR_TEST(Physics_OnsetVolumeMatchesFurmidgeOnWeatheredGlass) {
    // Physics report: weathered glass (55/25 deg) starts sliding at ~8.5 uL (Furmidge) .. 11.9 uL (Dussan).
    const auto fp = DefaultForceParams();
    float onset = -1.0f;
    for (float v = 0.5f; v < 80.0f; v += 0.1f) {
        if (StepOnce(v, float2(0.0f, 0.5f), float2(0.0f, 0.0f), fp).sliding) {
            onset = v;
            break;
        }
    }
    RR_CHECK_RANGE(onset, 7.5, 13.0);
}

RR_TEST(Physics_SlidingSpeedsMatchKineticFrictionLaw) {
    // Physics report (weathered glass): 20 uL ~ 6 cm/s, 30 uL ~ 10 cm/s, 50 uL ~ 17 cm/s.
    const auto fp = DefaultForceParams();
    auto speed = [&](float vol) { return -Travel(vol, float2(0.0f, 0.95f), fp, 2.0f, 1.0f / 120.0f).y / 2.0f; };
    const float s20 = speed(20.0f), s30 = speed(30.0f), s50 = speed(50.0f);
    RR_CHECK_RANGE(s20, 0.03, 0.10);
    RR_CHECK_RANGE(s30, 0.06, 0.16);
    RR_CHECK_RANGE(s50, 0.12, 0.25);
    RR_CHECK(s20 < s30 && s30 < s50);
}

RR_TEST(Physics_SpeedSweepOuterBand) {
    // A 6 uL drop (below the gravity onset) near the A-pillar band: no wind effect at 20 km/h, none at 50 km/h for
    // this size, depinned outward at 90 km/h, faster and climbing at 120 km/h (physics report section 3.3).
    const float vol = 6.0f;
    const float2 d0 = Travel(vol, kOuterBand, Driving(0.0f), 1.0f, 1.0f / 120.0f);
    const float2 d20 = Travel(vol, kOuterBand, Driving(20.0f), 1.0f, 1.0f / 120.0f);
    const float2 d50 = Travel(vol, kOuterBand, Driving(50.0f), 1.0f, 1.0f / 120.0f);
    const float2 d90 = Travel(vol, kOuterBand, Driving(90.0f), 1.0f, 1.0f / 120.0f);
    const float2 d120 = Travel(vol, kOuterBand, Driving(120.0f), 1.0f, 1.0f / 120.0f);
    RR_CHECK_NEAR(hlsl::length(d0), 0.0, 1e-6);
    RR_CHECK_NEAR(hlsl::length(d20), 0.0, 1e-6);
    RR_CHECK_NEAR(hlsl::length(d50), 0.0, 1e-6);
    RR_CHECK(d90.x > 0.02f);                 // pushed outward toward the A-pillar
    RR_CHECK(d120.x > d90.x);                // more airflow, faster
    RR_CHECK(d120.y > 0.0f);                 // at 120 km/h it climbs
    // Larger drops already move at 50 km/h in the outer band (diagonally down and outward).
    const float2 big50 = Travel(20.0f, kOuterBand, Driving(50.0f), 1.0f, 1.0f / 120.0f);
    const float2 big0 = Travel(20.0f, kOuterBand, Driving(0.0f), 1.0f, 1.0f / 120.0f);
    RR_CHECK(big50.x > 0.005f);
    RR_CHECK(std::fabs(big0.x) < 1e-5f);
}

RR_TEST(Physics_CentreStaysGravityDominatedAtHighway) {
    // Near the stagnation zone the airflow is weak: a 6 uL drop stays put even at 120 km/h.
    RR_CHECK(!StepOnce(6.0f, float2(0.0f, 0.35f), float2(0.0f, 0.0f), Driving(120.0f)).sliding);
}

RR_TEST(Physics_TinyDropsResistHighwayAirflow) {
    RR_CHECK(!StepOnce(0.03f, kOuterBand, float2(0.0f, 0.0f), Driving(120.0f)).sliding);
}

RR_TEST(Physics_StoppingReleasesHeldDrops) {
    // A drop held still by the airflow (upward wind balancing gravity) starts to run down when the truck stops.
    // Top centre of the glass: the flow there is straight up, opposing gravity.
    const float2 pos(0.0f, 0.9f);
    float held = -1.0f;
    for (float v = 6.0f; v < 60.0f; v += 0.5f) {
        if (!StepOnce(v, pos, float2(0.0f, 0.0f), Driving(110.0f)).sliding && StepOnce(v, pos, float2(0.0f, 0.0f), Driving(0.0f)).sliding) {
            held = v;
            break;
        }
    }
    RR_CHECK(held > 0.0f);
}

RR_TEST(Physics_LateralInertiaInCurve) {
    auto fp = DefaultForceParams();
    fp.inertial = float2(-3.0f, 0.0f); // turning right: water pushed to the left
    const float2 d = Travel(40.0f, float2(0.0f, 0.8f), fp, 1.0f, 1.0f / 120.0f);
    RR_CHECK(d.x < -0.005f);
    RR_CHECK(d.y < 0.0f);
    // A near-threshold drop that hangs still on a straight road drifts sideways in the curve (31 % of g).
    RR_CHECK(!StepOnce(9.2f, float2(0.0f, 0.5f), float2(0.0f, 0.0f), DefaultForceParams()).sliding);
    RR_CHECK(StepOnce(9.2f, float2(0.0f, 0.5f), float2(0.0f, 0.0f), fp).sliding);
}

RR_TEST(Physics_BrakingInertiaIsSubtle) {
    auto fp = DefaultForceParams();
    const float2 base = Travel(40.0f, float2(0.0f, 0.8f), fp, 1.0f, 1.0f / 120.0f);
    fp.inertial = float2(0.0f, -6.0f * std::sin(kRake)); // -6 m/s^2 braking projected on a 10 deg rake
    const float2 braking = Travel(40.0f, float2(0.0f, 0.8f), fp, 1.0f, 1.0f / 120.0f);
    RR_CHECK(braking.y < base.y);        // a bit faster down...
    RR_CHECK(braking.y > base.y * 1.5f); // ...but not dramatically
}

RR_TEST(Physics_TimeStepIndependence) {
    // The same scenario at 30, 60, 144 and 240 Hz must agree within 5 %.
    const auto fp = Driving(120.0f);
    const float2 ref = Travel(6.0f, kOuterBand, fp, 1.0f, 1.0f / 240.0f);
    RR_CHECK(hlsl::length(ref) > 0.05f);
    for (float hz : {30.0f, 60.0f, 144.0f}) {
        const float2 d = Travel(6.0f, kOuterBand, fp, 1.0f, 1.0f / hz);
        RR_CHECK(hlsl::length(d - ref) < 0.05f * hlsl::length(ref));
    }
}

RR_TEST(Physics_HugeTimeStepIsStable) {
    const auto fp = Driving(120.0f);
    const auto r = StepOnce(20.0f, kOuterBand, float2(0.0f, 0.0f), fp, 0.5f);
    RR_CHECK(std::isfinite(r.velocity.x) && std::isfinite(r.velocity.y));
    RR_CHECK(hlsl::length(r.velocity) <= fp.maxSpeed + 1e-4f);
}

RR_TEST(Physics_WetTrackLowersRetention) {
    const auto fp = DefaultForceParams();
    RR_CHECK(!StepOnce(6.0f, float2(0.0f, 0.5f), float2(0.0f, 0.0f), fp, 1.0f / 60.0f, false, 0.0f).sliding);
    RR_CHECK(StepOnce(6.0f, float2(0.0f, 0.5f), float2(0.0f, 0.0f), fp, 1.0f / 60.0f, false, 1.0f).sliding);
}

RR_TEST(Physics_StickSlipHysteresis) {
    // Between r_dyn * F_ret and F_ret a pinned drop stays pinned but a moving drop keeps moving.
    auto fp = DefaultForceParams();
    const float theta = fp.contactAngle;
    // Find a volume whose driving force sits inside the hysteresis band.
    for (float v = 5.0f; v < 15.0f; v += 0.05f) {
        const auto rest = StepOnce(v, float2(0.0f, 0.5f), float2(0.0f, 0.0f), fp);
        if (rest.drivingForce < rest.retention && rest.drivingForce > fp.stopRatio * rest.retention) {
            RR_CHECK(!rest.sliding);
            const auto moving = StepOnce(v, float2(0.0f, 0.5f), float2(0.0f, -0.01f), fp, 1.0f / 60.0f, true);
            RR_CHECK(moving.sliding);
            (void)theta;
            return;
        }
    }
    RR_CHECK(false); // no hysteresis band found
}

RR_TEST(Physics_EvaporationLifetime) {
    // dV/dt = -E (0.27 th^2 + 1.3) a, a = (V/k)^(1/3)  ->  T = 1.5 k^(1/3) V0^(2/3) / (E (0.27 th^2 + 1.3))
    const float theta = 45.0f * 3.14159265f / 180.0f;
    const float e = 0.004f;
    float v = 1.0f, t = 0.0f;
    while (v > 1e-4f && t < 10000.0f) {
        v = hlsl::EvaporateVolume(v, theta, e, 0.05f);
        t += 0.05f;
    }
    const float expected = 1.5f * std::cbrt(hlsl::CapShapeFactor(theta)) / (e * (0.27f * theta * theta + 1.3f));
    RR_CHECK_NEAR(t, expected, expected * 0.03);
}

RR_TEST(Reference_CoalescenceConservesVolume) {
    RefSimSettings s;
    DropReferenceSim sim(s);
    // Contact radii at 45 deg: 3 uL 1.63 mm, 2 uL 1.43 mm, 1.5 uL 1.30 mm. The third drop first points at the 2 uL
    // drop, which is itself merging, so it joins one step later.
    sim.Add(float2(0.0f, 0.5f), 3.0f);
    sim.Add(float2(0.0020f, 0.5f), 2.0f);
    sim.Add(float2(0.0032f, 0.5f), 1.5f);
    sim.Add(float2(0.30f, 0.5f), 1.0f); // far away, untouched
    const double before = sim.TotalVolume();
    for (int i = 0; i < 4; ++i) sim.Step(1.0f / 60.0f);
    RR_CHECK_NEAR(sim.TotalVolume(), before, 1e-4);
    RR_CHECK_EQ(sim.AliveCount(), 2);
    RR_CHECK(sim.MergeCount() >= 2);
}

RR_TEST(Reference_MergedDropStartsSliding) {
    // Two drops below the onset volume merge into one above it, which then runs down.
    RefSimSettings s;
    DropReferenceSim sim(s);
    sim.Add(float2(0.0f, 0.6f), 7.0f);
    sim.Add(float2(0.003f, 0.6f), 7.0f);
    sim.Run(0.1f, 1.0f / 120.0f);
    RR_CHECK_EQ(sim.AliveCount(), 1);
    sim.Run(1.0f, 1.0f / 120.0f);
    float y = 1.0f;
    for (const auto& d : sim.Drops())
        if (d.alive) y = d.pos.y;
    RR_CHECK(y < 0.59f);
}

RR_TEST(Reference_SlidingDropSweepsDropsInItsPath) {
    RefSimSettings s;
    DropReferenceSim sim(s);
    sim.Add(float2(0.0f, 0.9f), 35.0f); // runner
    for (int i = 0; i < 6; ++i) sim.Add(float2(0.0f, 0.75f - 0.06f * i), 0.8f); // static droplets below
    const double before = sim.TotalVolume();
    sim.Run(8.0f, 1.0f / 120.0f);
    int smallLeft = 0;
    for (const auto& d : sim.Drops())
        if (d.alive && d.volume < 1.0f) ++smallLeft;
    RR_CHECK(smallLeft <= 1);
    RR_CHECK(sim.TotalVolume() <= before + 1e-4);
}

RR_TEST(Physics_ForcesFromConstantsMirrorTheShader) {
    // Every field of the pane constants lands where LoadForces (shaders/sim.hlsl) puts it.
    hlsl::SimConstants c{};
    c.force0 = hlsl::float4(1.0f, 2.0f, 3.0f, 4.0f);
    c.force1 = hlsl::float4(5.0f, 6.0f, 7.0f, 8.0f);
    c.force2 = hlsl::float4(9.0f, 10.0f, 11.0f, 12.0f);
    c.force3 = hlsl::float4(13.0f, 14.0f, 15.0f, 16.0f);
    c.force4 = hlsl::float4(17.0f, 18.0f, 19.0f, 20.0f);
    c.force5 = hlsl::float4(21.0f, 22.0f, 23.0f, 24.0f);
    c.force6 = hlsl::float4(25.0f, 26.0f, 27.0f, 28.0f);
    const hlsl::DropForceParams f = ForcesFromConstants(c);
    RR_CHECK(f.gravity.x == 1.0f && f.gravity.y == 2.0f && f.inertial.x == 3.0f && f.inertial.y == 4.0f);
    RR_CHECK(f.glassSize.x == 5.0f && f.glassSize.y == 6.0f && f.stagnation.x == 7.0f && f.stagnation.y == 8.0f);
    RR_CHECK(f.faceExtent.x == 9.0f && f.faceExtent.y == 10.0f && f.airTangential.x == 11.0f && f.airTangential.y == 12.0f);
    RR_CHECK(f.airSpeed == 13.0f && f.edgeSpeedMax == 14.0f && f.blFactor == 15.0f && f.attachedBlend == 16.0f);
    RR_CHECK(f.surfaceTension == 17.0f && f.retentionK == 18.0f && f.hysteresis == 19.0f && f.windDragK == 20.0f);
    RR_CHECK(f.frictionBeta == 21.0f && f.stopRatio == 22.0f && f.rewetGain == 23.0f && f.vibration == 24.0f);
    RR_CHECK(f.contactAngle == 25.0f && f.relaxTime == 26.0f && f.maxSpeed == 27.0f);
}

RR_TEST(Landing_RecoilKeepsTheWater) {
    const float theta = 0.6f, volume = 4.0f, duration = 0.07f;
    float last = 1e9f;
    RR_CHECK_NEAR(hlsl::LandingAngle(theta, 0.0f, duration), hlsl::kLamellaAngle, 1e-6);
    RR_CHECK_NEAR(hlsl::LandingAngle(theta, duration, duration), theta, 1e-6);
    RR_CHECK_NEAR(hlsl::LandingAngle(theta, 1.0f, 0.0f), theta, 1e-6); // no animation
    for (int i = 0; i <= 70; ++i) {
        const float t = hlsl::LandingAngle(theta, i * 1e-3f, duration);
        const float a = hlsl::ContactRadiusMm(volume, t);
        RR_CHECK(a <= last + 1e-5f); // only ever pulls in
        last = a;
        RR_CHECK_NEAR(hlsl::CapShapeFactor(t) * a * a * a, volume, 1e-3);
    }
    RR_CHECK(hlsl::ContactRadiusMm(volume, hlsl::kLamellaAngle) > 1.8f * hlsl::ContactRadiusMm(volume, theta));
}
