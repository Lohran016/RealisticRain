#include "test_framework.h"

#include <cmath>
#include <string>
#include <vector>

#include "common/arm_space.hlsli"
#include "simulation/game_blades.h"

using namespace rr;
using namespace rr::sim;
namespace H = rr::hlsl;

namespace {

constexpr double kDeg = kPi / 180.0;

// A pantograph's blade on a coach (2026-11-12, the user's report: the blade "stays upright while the arm moves"): its middle runs on
// a circle of 0.62 m round the pivot, the 0.80 m blade stays upright whatever the arm's angle.
constexpr double kPantoR = 0.62, kPantoLen = 0.80;
GameBlade UprightBlade(Vec2 pivot, double armDeg) {
    const double phi = armDeg * kDeg;
    const Vec2 mid = pivot + Vec2{std::cos(phi), std::sin(phi)} * kPantoR;
    const Vec2 dir{0.0, kPantoLen};
    return {mid - dir * 0.5, dir};
}

H::float4 PantoOf(const WiperArm& a) {
    return a.Pantograph() ? H::float4(static_cast<float>(a.pantoRadius), static_cast<float>(a.bladeDir), static_cast<float>(a.pantoShift), 0.0f)
                          : H::float4(0.0f, 0.0f, 0.0f, 0.0f);
}

} // namespace

RR_TEST(ArmSpace_PlainArmAsItWas) {
    // A plain arm with its blade 0.15 m beside its line: the arm angle and radius of a point, and the point back from them.
    const H::float2 pivot(-0.4f, -0.1f);
    const float offset = 0.15f;
    const H::float4 plain(0.0f, 0.0f, 0.0f, 0.0f);
    for (float ang : {0.3f, 1.2f, 2.0f}) {
        for (float rad : {0.3f, 0.55f, 0.8f}) {
            const H::float2 p = H::ArmPoint(pivot, offset, plain, ang, rad);
            float r = 0.0f, a = 0.0f;
            RR_CHECK(H::ArmPolar(p, pivot, offset, plain, r, a));
            RR_CHECK_NEAR(r, rad, 1e-5);
            RR_CHECK_NEAR(a, ang, 1e-5);
            RR_CHECK_NEAR(H::ArmPastBlade(p, pivot, offset, plain, ang), 0.0f, 1e-5);
            RR_CHECK_NEAR(H::ArmSpeedRadius(plain, rad), rad, 1e-7);
        }
    }
    // Inside the offset no position of the arm brings the blade's line there.
    float r = 0.0f, a = 0.0f;
    RR_CHECK(!H::ArmPolar(pivot + H::float2(0.05f, 0.05f), pivot, offset, plain, r, a));
}

RR_TEST(ArmSpace_PantographKeepsItsBladeUpright) {
    const H::float2 pivot(0.2f, -0.3f);
    const float R = 0.62f, dirUp = static_cast<float>(kPi / 2.0), shift = 0.62f;
    const H::float4 panto(R, dirUp, shift, 0.0f);
    for (float armDeg : {45.0f, 90.0f, 135.0f}) {
        const float ang = armDeg * static_cast<float>(kDeg);
        // Every point of the blade at this arm angle comes back with that angle, at its own radius of the arm's space.
        for (float s : {-0.4f, 0.0f, 0.35f}) {
            const H::float2 p = pivot + H::float2(std::cos(ang), std::sin(ang)) * R + H::float2(0.0f, s);
            float r = 0.0f, a = 0.0f;
            RR_CHECK(H::ArmPolar(p, pivot, 0.0f, panto, r, a));
            RR_CHECK_NEAR(a, ang, 1e-5);
            RR_CHECK_NEAR(r, shift + s, 1e-5);
            const H::float2 back = H::ArmPoint(pivot, 0.0f, panto, ang, r);
            RR_CHECK_NEAR(back.x, p.x, 1e-5);
            RR_CHECK_NEAR(back.y, p.y, 1e-5);
        }
        // The blade's direction stays upright; every point moves with the middle.
        const H::float2 d = H::ArmBladeDir(panto, ang);
        RR_CHECK_NEAR(d.x, 0.0f, 1e-6);
        RR_CHECK_NEAR(d.y, 1.0f, 1e-6);
        const H::float2 v = H::ArmBladeVelocity(pivot, 0.0f, panto, ang, shift + 0.3f, 2.0f);
        RR_CHECK_NEAR(v.x, -std::sin(ang) * 2.0f * R, 1e-5);
        RR_CHECK_NEAR(v.y, std::cos(ang) * 2.0f * R, 1e-5);
    }
    // A point beside the blade: past it by the angle the arm still has to turn to reach it.
    const H::float2 at90 = pivot + H::float2(0.0f, R);
    const H::float2 left = at90 + H::float2(-0.05f, 0.1f); // 5 cm to the left: the arm turned a little further (counter-clockwise)
    RR_CHECK(H::ArmPastBlade(left, pivot, 0.0f, panto, static_cast<float>(kPi / 2.0)) > 0.0f);
    // Farther across the blade's direction than R: never under the blade.
    float r = 0.0f, a = 0.0f;
    RR_CHECK(!H::ArmPolar(pivot + H::float2(0.7f, 0.2f), pivot, 0.0f, panto, r, a));
    RR_CHECK_NEAR(H::ArmPastBlade(pivot + H::float2(0.7f, 0.2f), pivot, 0.0f, panto, 1.0f), -static_cast<float>(kPi), 1e-5);
}

RR_TEST(GameBlades_PantographFittedAsOne) {
    // The game's blades of a pantograph over its stroke: one arm, the blade's direction held, its middle on the circle.
    const Vec2 pivot{-0.55, -0.35};
    GameBladeFit fit;
    for (double a = 40.0; a <= 140.0 + 1e-9; a += 1.0) fit.Add(0, UprightBlade(pivot, a));
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.size() == 1);
    if (arms.size() != 1) return;
    const WiperArm& arm = arms[0];
    RR_CHECK(arm.Pantograph());
    RR_CHECK(report.find("pantograph") != std::string::npos);
    RR_CHECK_NEAR(arm.pivot.x, pivot.x, 1e-6);
    RR_CHECK_NEAR(arm.pivot.y, pivot.y, 1e-6);
    RR_CHECK_NEAR(arm.pantoRadius, kPantoR, 1e-6);
    RR_CHECK_NEAR(arm.bladeDir, kPi / 2.0, 1e-6);
    RR_CHECK_NEAR(arm.offset, 0.0, 1e-12);
    RR_CHECK_NEAR(arm.length - arm.inner, kPantoLen, 1e-6);
    RR_CHECK(arm.inner >= GameBladeFit::kPantoShiftMargin - 1e-9);
    RR_CHECK_NEAR(std::fabs(arm.sweepAngle), 100.0 * kDeg, 1e-6);
    // Parked at the lower end of the stroke (both ends lie at the same height here: the first one).
    // Each game blade at an angle of the stroke lies, end to end, on the model's blade in the arm's space.
    const H::float4 panto = PantoOf(arm);
    for (double a : {40.0, 77.0, 120.0, 140.0}) {
        const GameBlade g = UprightBlade(pivot, a);
        for (double t : {0.0, 0.5, 1.0}) {
            const Vec2 p = g.start + g.dir * t;
            float r = 0.0f, ang = 0.0f;
            RR_CHECK(H::ArmPolar(H::float2(static_cast<float>(p.x), static_cast<float>(p.y)), H::float2(static_cast<float>(arm.pivot.x), static_cast<float>(arm.pivot.y)),
                                 0.0f, panto, r, ang));
            RR_CHECK_NEAR(ang, a * kDeg, 1e-4);
            RR_CHECK(r >= arm.inner - 1e-4 && r <= arm.length + 1e-4);
        }
    }
}

RR_TEST(GameBlades_PlainArmIsNoPantograph) {
    // A plain arm's blade turns with it: never taken for a pantograph, over the whole stroke nor over its first 14 degrees (the early
    // fit wants 12 at least).
    const Vec2 pivot{-0.5, -0.4};
    auto plain = [&](double armDeg) {
        const double phi = armDeg * kDeg;
        const Vec2 mid = pivot + Vec2{std::cos(phi), std::sin(phi)} * 0.46;
        const Vec2 dir = Vec2{std::cos(phi), std::sin(phi)} * 0.54;
        return GameBlade{mid - dir * 0.5, dir};
    };
    GameBladeFit early;
    for (double a = 20.0; a <= 34.0 + 1e-9; a += 1.0) early.Add(0, plain(a));
    std::vector<WiperArm> arms;
    RR_CHECK(early.FitEarly(PaneToGlass{}, arms));
    RR_CHECK(arms.size() == 1 && !arms[0].Pantograph());
    GameBladeFit whole;
    for (double a = 20.0; a <= 110.0 + 1e-9; a += 1.0) whole.Add(0, plain(a));
    RR_CHECK(whole.Fit(PaneToGlass{}, arms));
    RR_CHECK(arms.size() == 1 && !arms[0].Pantograph());
}

RR_TEST(GameBlades_PantographNearItsSlideIsRefused) {
    // A pantograph whose stroke reaches within 10 degrees of where its blade only slides along itself (the arm square to the blade):
    // the arm space's branch does not hold there - fitted as a plain arm, as before.
    const Vec2 pivot{-0.55, -0.35};
    GameBladeFit fit;
    for (double a = 5.0; a <= 120.0 + 1e-9; a += 1.0) fit.Add(0, UprightBlade(pivot, a));
    std::vector<WiperArm> arms;
    std::string report;
    fit.Fit(PaneToGlass{}, arms, &report);
    RR_CHECK(report.find("not taken") != std::string::npos);
    RR_CHECK(arms.empty() || !arms[0].Pantograph());
}
