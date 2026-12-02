#include "simulation/traffic_tracker.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {
namespace {

constexpr double kAlpha = 0.45, kBeta = 0.15; // the course filter's position and velocity gains
constexpr double kMyHalfWidth = 1.27;          // m
constexpr double kMinStep = 0.010;             // s: the least time between two updates of a track that gives a velocity

Vec3 Horizontal(Vec3 v) { return {v.x, 0.0, v.z}; }

} // namespace

void TrafficTracker::Clear() {
    objects_.clear();
    tracks_.clear();
    passes_.clear();
    passed_.clear();
}

void TrafficTracker::Update(const TrafficGrid& g, const TrafficPose& pose) {
    objects_.clear();
    const int W = g.width, H = g.height;
    if (W <= 0 || H <= 0 || g.depth.size() < static_cast<size_t>(W) * H) return;
    const size_t n = static_cast<size_t>(W) * H;
    std::vector<Vec3> world(n), veh(n);
    std::vector<std::uint8_t> ok(n, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            const double z = g.depth[i];
            if (!(z >= kMinDepth && z <= kMaxDepth)) continue;
            const double nx = (x + 0.5) / W * 2.0 - 1.0, ny = 1.0 - (y + 0.5) / H * 2.0;
            const Vec3 dir = pose.cam.right * (nx * pose.cam.tanHalfFovX) + pose.cam.up * (ny * pose.cam.tanHalfFovY) + pose.cam.forward;
            const Vec3 pc = pose.cam.eye + dir * z;
            const Vec3 pv = pose.cabinJoint + pose.cabinOffset + Rotate(pose.cabinOffsetOri, pc);
            if (pv.y < kMinHeight || pv.y > kMaxHeight) continue;
            veh[i] = pv;
            world[i] = pose.truckWorld + Rotate(pose.truckOri, pv);
            ok[i] = 1;
        }
    // Vertical faces only: a cell whose neighbour above or below lies at about its depth. The road (rising toward the
    // horizon on a slope) and roofs seen from above change depth from row to row.
    auto near = [&](size_t a, size_t b, double k, double c) {
        const double za = g.depth[a], zb = g.depth[b];
        return std::fabs(za - zb) <= k * std::min(za, zb) + c;
    };
    std::vector<std::uint8_t> face(n, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            if (!ok[i]) continue;
            const bool up = y > 0 && ok[i - W] && near(i, i - W, 0.04, 0.5);
            const bool down = y < H - 1 && ok[i + W] && near(i, i + W, 0.04, 0.5);
            face[i] = up || down;
        }
    // Objects: cells of faces joined across neighbours at about the same depth.
    std::vector<int> label(n, -1);
    std::vector<size_t> stack, cells;
    int labels = 0;
    for (size_t s = 0; s < n; ++s) {
        if (!face[s] || label[s] >= 0) continue;
        cells.clear();
        stack.assign(1, s);
        label[s] = labels;
        while (!stack.empty()) {
            const size_t i = stack.back();
            stack.pop_back();
            cells.push_back(i);
            const int x = static_cast<int>(i % W), y = static_cast<int>(i / W);
            const int nbr[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (const auto& q : nbr) {
                if (q[0] < 0 || q[0] >= W || q[1] < 0 || q[1] >= H) continue;
                const size_t j = static_cast<size_t>(q[1]) * W + q[0];
                if (!face[j] || label[j] >= 0 || !near(i, j, 0.06, 1.0)) continue;
                label[j] = labels;
                stack.push_back(j);
            }
        }
        ++labels;
        if (cells.size() < 2) continue;
        double zmin = 1e9;
        for (size_t i : cells) zmin = std::min(zmin, static_cast<double>(g.depth[i]));
        Vec3 sumW, sumV;
        int faceN = 0;
        double minX = 1e9, maxX = -1e9, maxY = -1e9, minZ = 1e9, maxZ = -1e9, faceMinX = 1e9, faceMaxX = -1e9;
        for (size_t i : cells) {
            const Vec3& v = veh[i];
            minX = std::min(minX, v.x);
            maxX = std::max(maxX, v.x);
            maxY = std::max(maxY, v.y);
            minZ = std::min(minZ, v.z);
            maxZ = std::max(maxZ, v.z);
            if (g.depth[i] <= zmin + 1.5) {
                sumW += world[i];
                sumV += v;
                ++faceN;
                faceMinX = std::min(faceMinX, v.x);
                faceMaxX = std::max(faceMaxX, v.x);
            }
        }
        // Not a vehicle: taller than any (a building, trees), wider than a lane or longer than a road train (a wall, a hill).
        if (maxY > 5.5 || maxX - minX > 7.0 || maxZ - minZ > 30.0 || faceN == 0) continue;
        Object o;
        o.world = sumW * (1.0 / faceN);
        o.vehicle = sumV * (1.0 / faceN);
        o.height = maxY;
        o.width = maxX - minX;
        o.range = zmin;
        // The cells are points: the face reaches half a cell of the grid beyond its outermost ones on each side.
        o.faceHalf = 0.5 * (faceMaxX - faceMinX) + 0.5 * (2.0 * pose.cam.tanHalfFovX * zmin / W);
        objects_.push_back(o);
    }
    stats_.objects = static_cast<int>(objects_.size());

    // Follow them: each track's course predicted to this read-back, the nearest object within its gate.
    const double t = pose.time;
    struct Pair {
        double cost;
        int track, object;
    };
    std::vector<Pair> pairs;
    for (int ti = 0; ti < static_cast<int>(tracks_.size()); ++ti) {
        const TrafficTrack& tr = tracks_[ti];
        const double dt = std::max(t - tr.lastUpdate, 0.0);
        const Vec3 predicted = tr.velocityKnown ? tr.pos + tr.vel * dt : tr.pos;
        for (int oi = 0; oi < static_cast<int>(objects_.size()); ++oi) {
            const Object& o = objects_[oi];
            const Vec3 d = o.world - predicted;
            const double cost = std::hypot(d.x, d.z) + 0.5 * std::fabs(d.y);
            const double gate = 2.0 + 0.06 * o.range + (tr.velocityKnown ? 0.0 : 30.0 * std::min(dt, 0.1));
            if (cost <= gate) pairs.push_back({cost, ti, oi});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.cost < b.cost; });
    std::vector<std::uint8_t> trackUsed(tracks_.size(), 0), objectUsed(objects_.size(), 0);
    for (const Pair& p : pairs) {
        if (trackUsed[p.track] || objectUsed[p.object]) continue;
        trackUsed[p.track] = objectUsed[p.object] = 1;
        TrafficTrack& tr = tracks_[p.track];
        const Object& o = objects_[p.object];
        const double dt = t - tr.lastUpdate;
        tr.height = std::max(tr.height, o.height);
        tr.width = std::max(tr.width, o.width);
        tr.faceHalf = std::max(tr.faceHalf, o.faceHalf);
        // Out of order, or twice the same frame: no step in time to take a velocity from (it would be a jump over a millisecond).
        if (dt < kMinStep) {
            tr.lastSeen = std::max(tr.lastSeen, t);
            continue;
        }
        if (!tr.velocityKnown) {
            tr.vel = (o.world - tr.pos) * (1.0 / dt);
            tr.pos = o.world;
            tr.velocityKnown = true;
        } else {
            const Vec3 predicted = tr.pos + tr.vel * dt;
            const Vec3 r = o.world - predicted;
            tr.pos = predicted + r * kAlpha;
            tr.vel = tr.vel + r * (kBeta / dt);
        }
        const double speed = Length(tr.vel);
        if (speed > 50.0) tr.vel = tr.vel * (50.0 / speed);
        tr.lastSeen = tr.lastUpdate = t;
        ++tr.hits;
    }
    for (int oi = 0; oi < static_cast<int>(objects_.size()); ++oi) {
        if (objectUsed[oi]) continue;
        TrafficTrack tr;
        tr.id = nextId_++;
        tr.pos = objects_[oi].world;
        tr.firstSeen = tr.lastSeen = tr.lastUpdate = t;
        tr.hits = 1;
        tr.height = objects_[oi].height;
        tr.width = objects_[oi].width;
        tr.faceHalf = objects_[oi].faceHalf;
        tracks_.push_back(tr);
    }
    // Coming the other way: moving on its own at 6 m/s or more, within 37 deg of straight at me, followed for a fifth of a
    // second. Once so, it stays so until it is gone (its course coasts on out of view).
    const Vec3 forward = Horizontal(Rotate(pose.truckOri, Vec3{0.0, 0.0, -1.0}));
    stats_.oncoming = 0;
    for (TrafficTrack& tr : tracks_) {
        if (!tr.velocityKnown) continue;
        if (tr.lastUpdate < t) { // not seen this time: its course goes on
            tr.pos = tr.pos + tr.vel * (t - tr.lastUpdate);
            tr.lastUpdate = t;
        }
        const Vec3 vh = Horizontal(tr.vel);
        const double speed = Length(vh);
        if (!tr.oncoming && tr.hits >= 5 && t - tr.firstSeen >= 0.2 && speed >= 6.0 && Dot(vh, forward) <= -0.8 * speed) tr.oncoming = true;
        if (tr.oncoming) ++stats_.oncoming;
    }
    std::erase_if(tracks_, [&](const TrafficTrack& tr) { return t - tr.lastSeen > (tr.oncoming ? 3.0 : 0.5); });
    stats_.tracks = static_cast<int>(tracks_.size());
}

void TrafficTracker::AddSynthetic(VehicleKind kind, double speed, double ahead, double lateral, double time, double mySpeed) {
    OncomingPass p;
    p.kind = kind;
    p.theirSpeed = std::max(speed, 3.0);
    p.start = time + std::max(ahead, 0.0) / std::max(mySpeed + p.theirSpeed, 1.0);
    p.side = lateral < 0.0 ? -1 : 1;
    p.gap = std::max(std::fabs(lateral) - 0.5 * ClassOf(kind).width - kMyHalfWidth, 0.3);
    p.synthetic = true;
    p.id = --nextSyntheticId_; // its own, negative: never a track's
    p.seed = PassSeed(p.id, p.start);
    passes_.push_back(p);
    ++stats_.passes;
}

const std::vector<OncomingPass>& TrafficTracker::Passes(double time, const Vec3& truckWorld, const Euler& truckOri, double mySpeed,
                                                        double windshieldZ) {
    mySpeed = std::max(mySpeed, 0.0);
    for (const TrafficTrack& tr : tracks_) {
        if (!tr.oncoming) continue;
        // Its course to now, in my vehicle space.
        const Vec3 p = tr.pos + tr.vel * std::max(time - tr.lastUpdate, 0.0);
        const Vec3 q = RotateInverse(truckOri, p - truckWorld);
        const double along = windshieldZ - q.z; // its front, m ahead of my windshield
        const double speed = Length(Horizontal(tr.vel));
        const VehicleKind kind = KindFromHeight(tr.height);
        // From the face's own edge to my side: the wider of the face seen and its kind's width (a few cells of a far vehicle
        // show less than its width, a vehicle seen side-on shows more).
        const double gap = std::fabs(q.x) - std::max(tr.faceHalf, 0.5 * ClassOf(kind).width) - kMyHalfWidth;
        // Only on this road (a lane or two over), and only once it is near enough to matter.
        if (gap > 8.0 || along > 200.0) continue;
        if (std::find(passed_.begin(), passed_.end(), tr.id) != passed_.end()) continue;
        auto it = std::find_if(passes_.begin(), passes_.end(), [&](const OncomingPass& op) { return !op.synthetic && op.id == tr.id; });
        if (it == passes_.end()) {
            if (along < 0.0) continue; // already by: its water has gone past unseen
            OncomingPass op;
            op.id = tr.id;
            passes_.push_back(op);
            it = passes_.end() - 1;
            ++stats_.passes;
        }
        it->kind = kind;
        it->theirSpeed = speed;
        it->gap = std::clamp(gap, 0.3, 8.0);
        it->side = q.x < 0.0 ? -1 : 1;
        it->start = time + along / std::max(mySpeed + speed, 1.0);
        if (it->seed == 0) it->seed = PassSeed(it->id, it->start); // fixed at its first sight: start keeps being refined
        // A few metres before the front reaches the windshield its course is no longer measured (it is out of view): fixed.
        if (along < 5.0) passed_.push_back(tr.id);
    }
    std::erase_if(passes_, [&](const OncomingPass& op) { return time > op.start + PassDuration(op, mySpeed) + 0.5; });
    std::erase_if(passed_, [&](int id) {
        return std::none_of(passes_.begin(), passes_.end(), [&](const OncomingPass& op) { return op.id == id && !op.synthetic; });
    });
    return passes_;
}

} // namespace rr::sim
