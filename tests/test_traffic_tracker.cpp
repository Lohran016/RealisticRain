#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "common/scene_depth.hlsli"
#include "simulation/traffic_tracker.h"

using namespace rr;
using namespace rr::sim;

namespace {

// A world of boxes (world space, axis aligned) moving at their own velocities; my truck drives north (-z) on the right of
// a two-lane road, its camera looking ahead.
struct Box {
    Vec3 min, max, vel;
};

struct World {
    std::vector<Box> boxes;
    double mySpeed = 20.0;
    Vec3 truck{0.0, 0.0, 0.0};

    TrafficPose Pose(double t) const {
        TrafficPose p;
        p.cam = MakeCamera(Vec3{-0.7, 1.45, 0.43}, Euler{}, std::tan(32.0 * kPi / 180.0), std::tan(20.0 * kPi / 180.0));
        p.truckWorld = truck + Vec3{0.0, 0.0, -mySpeed * t};
        p.cabinJoint = Vec3{0.0, 1.25, -2.3};
        p.time = t;
        return p;
    }

    // What the GPU pass would give: the nearest box surface above 0.4 m per cell (one ray per cell centre).
    TrafficGrid Grid(double t, const TrafficPose& pose) const {
        TrafficGrid g;
        g.width = 160;
        g.height = 90;
        g.depth.assign(static_cast<size_t>(g.width) * g.height, 0.0f);
        for (int y = 0; y < g.height; ++y)
            for (int x = 0; x < g.width; ++x) {
                const double nx = (x + 0.5) / g.width * 2.0 - 1.0, ny = 1.0 - (y + 0.5) / g.height * 2.0;
                const Vec3 dirC = pose.cam.right * (nx * pose.cam.tanHalfFovX) + pose.cam.up * (ny * pose.cam.tanHalfFovY) + pose.cam.forward;
                const Vec3 eyeV = pose.cabinJoint + pose.cam.eye;
                const Vec3 o = pose.truckWorld + Rotate(pose.truckOri, eyeV);
                const Vec3 d = Rotate(pose.truckOri, dirC); // per unit of view depth
                double best = 0.0;
                for (const Box& b : boxes) {
                    const Vec3 lo = b.min + b.vel * t, hi = b.max + b.vel * t;
                    double t0 = 0.0, t1 = 1e9;
                    bool hit = true;
                    const double os[3] = {o.x, o.y, o.z}, ds[3] = {d.x, d.y, d.z}, ls[3] = {lo.x, lo.y, lo.z}, hs[3] = {hi.x, hi.y, hi.z};
                    for (int k = 0; k < 3 && hit; ++k) {
                        if (std::fabs(ds[k]) < 1e-12) {
                            if (os[k] < ls[k] || os[k] > hs[k]) hit = false;
                            continue;
                        }
                        double a = (ls[k] - os[k]) / ds[k], c = (hs[k] - os[k]) / ds[k];
                        if (a > c) std::swap(a, c);
                        t0 = std::max(t0, a);
                        t1 = std::min(t1, c);
                        if (t0 > t1) hit = false;
                    }
                    if (!hit || t0 <= 0.0) continue;
                    const Vec3 p = o + d * t0;
                    if (p.y < 0.4) continue;
                    if (best == 0.0 || t0 < best) best = t0;
                }
                g.depth[static_cast<size_t>(y) * g.width + x] = static_cast<float>(best);
            }
        return g;
    }
};

// A box `length` long whose front face lies `ahead` m before my windshield at t = 0, its middle `lateral` m to my side.
Box Vehicle(double ahead, double lateral, double width, double height, double length, double speedTowardMe) {
    const double front = -2.9 - ahead; // world z of its front face (my truck starts at z = 0, heading north = -z)
    return {Vec3{lateral - 0.5 * width, 0.3, front - length}, Vec3{lateral + 0.5 * width, height, front}, Vec3{0.0, 0.0, speedTowardMe}};
}

struct Run {
    TrafficTracker tracker;
    std::vector<OncomingPass> passes;
    double firstPassStart = -1.0;
};

void Drive(const World& w, Run& run, double seconds) {
    for (double t = 0.0; t <= seconds; t += 1.0 / 30.0) {
        const TrafficPose pose = w.Pose(t);
        run.tracker.Update(w.Grid(t, pose), pose);
        run.passes = run.tracker.Passes(t, pose.truckWorld, pose.truckOri, w.mySpeed, pose.windshieldZ);
        if (run.firstPassStart < 0.0 && !run.passes.empty()) run.firstPassStart = run.passes.front().start;
    }
}

} // namespace

RR_TEST(Traffic_OncomingTruckIsFoundWithItsSpeedAndPass) {
    World w;
    w.boxes.push_back(Vehicle(110.0, -3.7, 2.55, 4.0, 16.5, 22.0)); // a truck the other way at 80 km/h, lane on my left
    w.boxes.push_back({Vec3{4.0, 0.5, -60.0}, Vec3{4.3, 2.5, -59.8}, Vec3{}}); // a sign by the road
    Run run;
    Drive(w, run, 1.5);
    const auto& tracks = run.tracker.Tracks();
    int oncoming = 0;
    for (const TrafficTrack& tr : tracks)
        if (tr.oncoming) {
            ++oncoming;
            RR_CHECK_RANGE(Length(Vec3{tr.vel.x, 0.0, tr.vel.z}), 19.0, 25.0);
            RR_CHECK(tr.height > 3.5);
        }
    RR_CHECK_EQ(oncoming, 1);
    RR_CHECK(!run.passes.empty());
    if (!run.passes.empty()) {
        const OncomingPass& p = run.passes.front();
        RR_CHECK(p.kind == VehicleKind::Truck);
        RR_CHECK_EQ(p.side, -1);
        RR_CHECK_RANGE(p.gap, 0.3, 2.5);
        // Its front meets my windshield when 110 m are closed at 42 m/s.
        RR_CHECK_NEAR(p.start, 110.0 / 42.0, 0.2);
        RR_CHECK_RANGE(p.theirSpeed, 19.0, 25.0);
    }
}

RR_TEST(Traffic_StaticThingsAndTrafficAheadAreNotOncoming) {
    World w;
    w.boxes.push_back({Vec3{4.0, 0.5, -60.0}, Vec3{4.3, 2.5, -59.8}, Vec3{}});     // a sign
    w.boxes.push_back({Vec3{-6.0, 0.5, -90.0}, Vec3{-5.0, 3.0, -80.0}, Vec3{}});   // a parked lorry on the left verge
    w.boxes.push_back(Vehicle(40.0, 0.0, 1.8, 1.5, 4.5, -15.0));                 // a car ahead in my lane, going my way
    Run run;
    Drive(w, run, 2.0);
    for (const TrafficTrack& tr : run.tracker.Tracks()) RR_CHECK(!tr.oncoming);
    RR_CHECK(run.passes.empty());
}

RR_TEST(Traffic_KindsFromTheirHeight) {
    for (const auto& [height, kind] : std::vector<std::pair<double, VehicleKind>>{{1.5, VehicleKind::Car}, {2.4, VehicleKind::Van}, {3.9, VehicleKind::Truck}}) {
        World w;
        w.boxes.push_back(Vehicle(70.0, -3.6, 2.0, height, 5.0, 20.0));
        Run run;
        Drive(w, run, 1.0);
        RR_CHECK(!run.passes.empty());
        if (!run.passes.empty()) RR_CHECK(run.passes.front().kind == kind);
    }
}

RR_TEST(Traffic_APassStaysOnceOutOfViewAndEnds) {
    World w;
    w.boxes.push_back(Vehicle(60.0, -3.7, 2.55, 4.0, 16.5, 22.0));
    Run run;
    Drive(w, run, 1.6); // closing at 42 m/s: by 1.43 s its front is level with my windshield, out of view
    RR_CHECK(!run.passes.empty());
    if (!run.passes.empty()) RR_CHECK_NEAR(run.passes.front().start, 60.0 / 42.0, 0.2);
    // Long after: its pass is over and forgotten.
    const TrafficPose late = w.Pose(12.0);
    RR_CHECK(run.tracker.Passes(12.0, late.truckWorld, late.truckOri, w.mySpeed, late.windshieldZ).empty());
}

RR_TEST(Traffic_SyntheticPassFromATest) {
    TrafficTracker tr;
    tr.AddSynthetic(VehicleKind::Truck, 22.0, 80.0, -3.7, 5.0, 20.0);
    const auto& p = tr.Passes(5.0, Vec3{}, Euler{}, 20.0, -2.9);
    RR_CHECK_EQ(static_cast<int>(p.size()), 1);
    if (!p.empty()) {
        RR_CHECK(p.front().synthetic);
        RR_CHECK_NEAR(p.front().start, 5.0 + 80.0 / 42.0, 1e-9);
        RR_CHECK_NEAR(p.front().gap, 3.7 - 1.275 - 1.27, 1e-9);
    }
}

// ---- the probe's depth decode (shaders/common/scene_depth.hlsli, shared with the composite and the traffic shader)

RR_TEST(Traffic_SceneDepthDecodesLikeTheGameEncodesIt) {
    // The world is drawn with a reversed, infinite projection (projection depth = near / view depth) into the viewport range
    // [0.01, 0.9]; the cabin into [0.9, 1.0] with its own near plane.
    const float nearWorld = 0.1f, cabinNear = 0.0935f, cabinMin = 0.9f, worldMin = 0.01f, worldMax = 0.9f;
    const hlsl::float4 depth2(cabinNear, cabinMin, worldMin, worldMax);
    for (float z : {4.0f, 10.0f, 50.0f, 150.0f}) {
        const float projected = nearWorld / z; // 0..1, reversed
        const float stored = worldMin + (worldMax - worldMin) * projected;
        RR_CHECK(hlsl::SceneIsWorld(stored, depth2));
        const float decoded = hlsl::SceneViewDepth(stored, nearWorld, depth2);
        RR_CHECK(std::fabs(decoded - z) <= 0.01f * z);
    }
    // The cabin is not the world, whatever its metric depth would be, and the sky is neither.
    for (float z : {0.3f, 0.8f, 2.0f}) {
        const float stored = cabinMin + (1.0f - cabinMin) * (cabinNear / z);
        RR_CHECK(!hlsl::SceneIsWorld(stored, depth2));
        RR_CHECK(std::fabs(hlsl::SceneViewDepth(stored, nearWorld, depth2) - z) <= 0.01f * z);
    }
    RR_CHECK(!hlsl::SceneIsWorld(0.005f, depth2));
    RR_CHECK(hlsl::SceneViewDepth(0.005f, nearWorld, depth2) > 1e8f);
    // What one projection over [0,1] gave (the old probe): 150 m read as hundreds of metres out.
    const float stored150 = worldMin + (worldMax - worldMin) * (nearWorld / 150.0f);
    RR_CHECK(nearWorld / stored150 > 3.0f * 150.0f || nearWorld / stored150 < 0.5f * 150.0f);
}

// ---- time order and the least step

RR_TEST(Traffic_OutOfOrderAndRepeatedReadbacksMakeNoFastTrack) {
    World w;
    w.boxes.push_back(Vehicle(110.0, -3.7, 2.55, 4.0, 16.5, 22.0));  // a truck the other way
    w.boxes.push_back(Vehicle(40.0, 0.0, 1.8, 1.5, 4.5, -15.0));     // a car ahead, my way
    Run run;
    const double dt = 1.0 / 30.0;
    double worst = 0.0;
    auto feed = [&](double gridTime, double poseTime) {
        TrafficPose pose = w.Pose(gridTime);
        pose.time = poseTime;
        run.tracker.Update(w.Grid(gridTime, pose), pose);
        for (const TrafficTrack& tr : run.tracker.Tracks())
            if (tr.velocityKnown) worst = std::max(worst, Length(Vec3{tr.vel.x, 0.0, tr.vel.z}));
    };
    for (int k = 0; k < 20; ++k) feed(k * dt, k * dt);
    // Two read-backs the wrong way round, then the same time twice with the vehicles a step apart.
    feed(21 * dt, 21 * dt);
    feed(20 * dt, 20 * dt);
    for (int k = 22; k < 26; ++k) feed(k * dt, k * dt);
    feed(26 * dt, 26 * dt);
    feed(27 * dt, 26 * dt);
    for (int k = 28; k < 40; ++k) feed(k * dt, k * dt);
    RR_CHECK(worst < 30.0);
    int oncoming = 0;
    for (const TrafficTrack& tr : run.tracker.Tracks()) {
        if (tr.oncoming) {
            ++oncoming;
            RR_CHECK_RANGE(Length(Vec3{tr.vel.x, 0.0, tr.vel.z}), 19.0, 25.0);
            RR_CHECK(tr.height > 3.5); // only the truck, not the car going my way
        }
    }
    RR_CHECK_EQ(oncoming, 1);
}

RR_TEST(Traffic_ZeroStepGivesNoVelocity) {
    World w;
    w.boxes.push_back(Vehicle(60.0, -3.7, 2.0, 1.5, 4.5, 22.0));
    TrafficTracker tracker;
    TrafficPose a = w.Pose(0.0), b = w.Pose(0.03);
    b.time = a.time; // the same instant twice
    tracker.Update(w.Grid(0.0, a), a);
    tracker.Update(w.Grid(0.03, b), b);
    for (const TrafficTrack& tr : tracker.Tracks()) RR_CHECK(!tr.velocityKnown);
    RR_CHECK_EQ(tracker.Stats().oncoming, 0);
}

// ---- the gap from the face's edge

RR_TEST(Traffic_GapIsMeasuredFromTheFacesEdge) {
    // A vehicle seen side-on: 6 m long across the road, its middle 4 m to my left, coming at me. The middle of its face is
    // 4 m off my axis, its near edge 1 m: the gap is the edge's.
    World w;
    w.boxes.push_back({Vec3{-7.0, 0.3, -2.9 - 80.0}, Vec3{-1.0, 3.8, -2.9 - 79.0}, Vec3{0.0, 0.0, 22.0}});
    Run run;
    Drive(w, run, 1.0);
    RR_CHECK(!run.passes.empty());
    if (!run.passes.empty()) {
        // Middle-based: 4 - 1.275 - 1.27 = 1.5 m. Edge-based: the near edge is 1 m off the axis, inside my width: the least gap.
        RR_CHECK_RANGE(run.passes.front().gap, 0.3, 0.8);
    }
}
