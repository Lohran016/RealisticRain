#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "simulation/projection_filter.h"

using namespace rr::sim;

namespace {

ProjectionInfo Fov(double deg, double nearPlane = 0.2, bool reversed = true) {
    ProjectionInfo p;
    p.valid = true;
    p.tanHalfFovY = std::tan(deg * 3.14159265358979 / 360.0);
    p.tanHalfFovX = p.tanHalfFovY * 16.0 / 9.0;
    p.nearPlane = nearPlane;
    p.reversedZ = reversed;
    return p;
}

double Deg(const ProjectionInfo& p) { return 2.0 * std::atan(p.tanHalfFovY) * 360.0 / (2.0 * 3.14159265358979); }

} // namespace

RR_TEST(ProjectionSteadier_SingleFrameSpikeIsNeverDrawn) {
    // The user's log (2026-11-04, 22:32): 39.99 deg, then one frame at 32.14, then 40.8 (the zoom going on).
    ProjectionSteadier s;
    const double dt = 1.0 / 120.0;
    s.Step(Fov(39.99), dt);
    const auto spike = s.Step(Fov(32.14), dt);
    RR_CHECK(spike.event == ProjectionSteadier::Event::HeldBack);
    RR_CHECK_NEAR(Deg(spike.drawn), 39.99, 0.01);
    const auto next = s.Step(Fov(40.8), dt);
    RR_CHECK(next.event == ProjectionSteadier::Event::SpikeDropped);
    RR_CHECK_NEAR(Deg(next.dropped), 32.14, 0.01);
    RR_CHECK_NEAR(Deg(next.drawn), 40.8, 0.01);
}

RR_TEST(ProjectionSteadier_ZoomIsFollowedEveryFrame) {
    // A zoom from 51 to 25 deg at 2 % of tan a frame (120 fps): every frame drawn as found.
    ProjectionSteadier s;
    double t = std::tan(51.0 * 3.14159265358979 / 360.0);
    s.Step(Fov(51.0), 1.0 / 120.0);
    for (int i = 0; i < 40; ++i) {
        t *= 0.98;
        ProjectionInfo q = Fov(51.0);
        q.tanHalfFovY = t;
        const auto r = s.Step(q, 1.0 / 120.0);
        RR_CHECK(r.event == ProjectionSteadier::Event::Followed);
        RR_CHECK_NEAR(r.drawn.tanHalfFovY, t, 1e-9);
    }
}

RR_TEST(ProjectionSteadier_RealJumpFollowsOneFrameLate) {
    // A new FOV setting: 51 to 70 deg at once, then held.
    ProjectionSteadier s;
    s.Step(Fov(51.0), 1.0 / 60.0);
    const auto a = s.Step(Fov(70.0), 1.0 / 60.0);
    RR_CHECK(a.event == ProjectionSteadier::Event::HeldBack);
    RR_CHECK_NEAR(Deg(a.drawn), 51.0, 0.01);
    const auto b = s.Step(Fov(70.0), 1.0 / 60.0);
    RR_CHECK(b.event == ProjectionSteadier::Event::Jumped);
    RR_CHECK_NEAR(Deg(b.drawn), 70.0, 0.01);
}

RR_TEST(ProjectionSteadier_FastChangeAtLowFrameRateGetsThrough) {
    // 20 fps, a zoom of 30 % of tan a frame (past the 25 % step): never two frames alike, followed after three.
    ProjectionSteadier s;
    const double dt = 0.05;
    double t = std::tan(51.0 * 3.14159265358979 / 360.0);
    s.Step(Fov(51.0), dt);
    int drawnChanges = 0;
    double last = s.Drawn().tanHalfFovY;
    for (int i = 0; i < 6; ++i) {
        t *= 0.70;
        ProjectionInfo q = Fov(51.0);
        q.tanHalfFovY = t;
        const auto r = s.Step(q, dt);
        if (r.drawn.tanHalfFovY != last) ++drawnChanges;
        last = r.drawn.tanHalfFovY;
    }
    RR_CHECK(drawnChanges >= 2);
    RR_CHECK(s.Drawn().tanHalfFovY < std::tan(40.0 * 3.14159265358979 / 360.0));
}

RR_TEST(ProjectionSteadier_QuickZoomIsNotStepped) {
    // A zoom twice as quick as the game's (4 % of tan a frame at 120 fps): followed every frame, never held back.
    ProjectionSteadier s;
    double t = std::tan(51.0 * 3.14159265358979 / 360.0);
    s.Step(Fov(51.0), 1.0 / 120.0);
    for (int i = 0; i < 20; ++i) {
        t *= 0.96;
        ProjectionInfo q = Fov(51.0);
        q.tanHalfFovY = t;
        RR_CHECK(s.Step(q, 1.0 / 120.0).event == ProjectionSteadier::Event::Followed);
    }
}

// The game's zoom at 60 fps: 55.4 to 26.6 deg in twelve frames, eased (its middle frames move tan by 10 %): every frame drawn as
// found. At a step of 5 dt (8.3 %) the middle frames were held back one after the other and the water trailed the picture.
RR_TEST(ProjectionSteadier_ZoomAtSixtyFramesIsFollowedEveryFrame) {
    ProjectionSteadier s;
    const double dt = 1.0 / 60.0, from = std::tan(55.41 * 3.14159265358979 / 360.0), to = std::tan(26.61 * 3.14159265358979 / 360.0);
    s.Step(Fov(55.41), dt);
    double biggest = 0.0, last = from;
    for (int i = 1; i <= 12; ++i) {
        const double u = i / 12.0, ease = u * u * (3.0 - 2.0 * u);
        ProjectionInfo q = Fov(55.41);
        q.tanHalfFovY = from * std::pow(to / from, ease);
        biggest = std::max(biggest, std::fabs(q.tanHalfFovY - last) / last);
        last = q.tanHalfFovY;
        const auto r = s.Step(q, dt);
        RR_CHECK(r.event == ProjectionSteadier::Event::Followed);
        RR_CHECK_NEAR(r.drawn.tanHalfFovY, q.tanHalfFovY, 1e-12);
    }
    std::printf("    zoom 55.4 -> 26.6 deg in 12 frames at 60 fps: its quickest frame moves tan by %.1f %% (the step allowed: %.1f %%)\n", 100.0 * biggest,
                100.0 * ProjectionSteadier::StepLimit(dt));
    RR_CHECK(biggest > 0.085 && biggest < ProjectionSteadier::StepLimit(dt));
}

// The same zoom at 10 fps (a capture running, a heavy scene): three frames, each a leap. The first is held back, the second goes
// on the same way and is followed at once - one frame late, not three; a stray frame, which comes back, is still dropped.
RR_TEST(ProjectionSteadier_ZoomAtLowFrameRateIsOneFrameLate) {
    ProjectionSteadier s;
    const double dt = 0.1;
    s.Step(Fov(55.41), dt);
    const auto a = s.Step(Fov(38.0), dt); // 34 % of tan, within the 70 % a frame the step allows at 10 fps
    const auto b = s.Step(Fov(26.61), dt);
    RR_CHECK_NEAR(Deg(b.drawn), 26.61, 0.01);
    RR_CHECK(a.event == ProjectionSteadier::Event::Followed || a.event == ProjectionSteadier::Event::HeldBack);
    // At 25 fps the step is 28 %: a zoom in two leaps of 33 % and 20 %.
    ProjectionSteadier q;
    q.Step(Fov(55.41), 0.04);
    const auto first = q.Step(Fov(38.7), 0.04);
    RR_CHECK(first.event == ProjectionSteadier::Event::HeldBack);
    const auto second = q.Step(Fov(31.5), 0.04);
    RR_CHECK(second.event == ProjectionSteadier::Event::Jumped);
    RR_CHECK_NEAR(Deg(second.drawn), 31.5, 0.01);
    // A stray frame on the way out of a zoom: 40 deg, one frame at 32 deg, then 41 deg - the frame after does not go on that way.
    ProjectionSteadier z;
    z.Step(Fov(39.99), 0.04);
    RR_CHECK(z.Step(Fov(28.0), 0.04).event == ProjectionSteadier::Event::HeldBack);
    const auto back = z.Step(Fov(41.0), 0.04);
    RR_CHECK(back.event == ProjectionSteadier::Event::SpikeDropped);
    RR_CHECK_NEAR(Deg(back.drawn), 41.0, 0.01);
}

RR_TEST(ProjectionSteadier_AnotherKindOfCameraIsFollowedAtOnce) {
    ProjectionSteadier s;
    s.Step(Fov(51.0), 1.0 / 60.0);
    const auto r = s.Step(Fov(70.0, 0.4, false), 1.0 / 60.0); // another near plane and depth convention
    RR_CHECK(r.event == ProjectionSteadier::Event::Followed);
    RR_CHECK_NEAR(Deg(r.drawn), 70.0, 0.01);
}
