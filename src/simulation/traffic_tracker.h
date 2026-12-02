#pragma once
// The vehicles coming the other way, from the scene depth (the design notes). The game tells a plugin
// nothing about its traffic, so the plugin looks: a GPU pass (shaders/traffic.hlsl) reduces the depth to a grid of the
// nearest surface above the road per cell; here each cell becomes a point in the world - through the camera, the cabin and
// the truck's placement of the frame the depth was drawn - and the points of the vertical faces gather into objects that are
// followed from one read-back to the next. The world does not move: a sign or a pole keeps its place however fast the truck
// goes, and anything that does move on its own toward the truck is a vehicle coming the other way. Its height tells its kind,
// its course where and when it passes the windshield.
// No graphics: tests/test_traffic_tracker.cpp casts rays at boxes for its grids.

#include <cstdint>
#include <vector>

#include "simulation/glass_mapping.h"
#include "simulation/spray_model.h"
#include "utils/vec.h"

namespace rr::sim {

// Where everything stood when the depth was drawn.
struct TrafficPose {
    CameraModel cam;      // cabin space
    Vec3 truckWorld;      // the truck's placement (world, m)
    Euler truckOri;
    Vec3 cabinJoint;      // the cabin's joint in vehicle space
    Vec3 cabinOffset;     // its offset (vehicle space) and orientation
    Euler cabinOffsetOri;
    double windshieldZ = -2.9; // vehicle space z of my windshield (m, z backward)
    double time = 0.0;
};

// The nearest surface above the road per cell (view depth, m; 0: none), row by row from the top of the picture.
struct TrafficGrid {
    int width = 0, height = 0;
    std::vector<float> depth;
};

struct TrafficTrack {
    int id = 0;
    Vec3 pos;            // world: the middle of its nearest face
    Vec3 vel;            // world, m/s
    double lastSeen = 0.0, firstSeen = 0.0, lastUpdate = 0.0;
    int hits = 0;
    double height = 0.0; // the most it showed above the road (m)
    double width = 0.0;  // the widest face seen (m)
    double faceHalf = 0.0; // half the widest lateral extent of its nearest face (m): the gap to my truck is measured from the face's edge
    bool oncoming = false;
    bool velocityKnown = false;
};

struct TrafficTrackerStats {
    int objects = 0;  // in the last grid
    int tracks = 0;
    int oncoming = 0;
    int passes = 0;   // registered since the start
};

class TrafficTracker {
public:
    // One read-back of the grid. Read-backs must come in the order of their pose time: one whose time is less than 10 ms after
    // its track's last update (out of order, or the same frame twice) refreshes the track's last-seen time and nothing else.
    void Update(const TrafficGrid& grid, const TrafficPose& pose);
    // The passes of the vehicles coming the other way, predicted from their courses up to `time` with the truck's placement
    // now: refreshed while they are seen, kept as they were once out of view. Passes that are over are dropped.
    const std::vector<OncomingPass>& Passes(double time, const Vec3& truckWorld, const Euler& truckOri, double mySpeed, double windshieldZ);
    // A test's vehicle: at `ahead` m in front of the windshield, `lateral` m to the side (negative left), coming at `speed`.
    void AddSynthetic(VehicleKind kind, double speed, double ahead, double lateral, double time, double mySpeed);
    void Clear();
    const std::vector<TrafficTrack>& Tracks() const { return tracks_; }
    const TrafficTrackerStats& Stats() const { return stats_; }

    static constexpr double kMinDepth = 4.0, kMaxDepth = 150.0; // m
    static constexpr double kMinHeight = 0.4, kMaxHeight = 5.0; // m above the road

private:
    struct Object {
        Vec3 world;   // middle of its nearest face
        Vec3 vehicle; // the same in my vehicle space
        double height = 0.0, width = 0.0, range = 0.0;
        double faceHalf = 0.0; // half the lateral extent (vehicle space x) of the cells of its nearest face, with one cell of the grid
    };
    std::vector<Object> objects_;
    std::vector<TrafficTrack> tracks_;
    std::vector<OncomingPass> passes_;
    std::vector<int> passed_; // tracks whose pass is fixed (front within a few metres)
    TrafficTrackerStats stats_;
    int nextId_ = 1;
    int nextSyntheticId_ = 0; // counts down from -1
};

} // namespace rr::sim
