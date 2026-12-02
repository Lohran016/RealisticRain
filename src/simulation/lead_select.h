#pragma once
// Who is ahead of my truck, from the game's own traffic (2026-11-17; the traffic list read from the game's memory -
// src/telemetry/engine_traffic.h - feeds it; the spray of the vehicle ahead, src/simulation/follow_spray.h, takes what it chooses).
// Pure functions and a little state, no graphics: tests/test_lead_select.cpp.
//
// A vehicle of the world becomes a "lead" when it drives my way (its heading within ~30 degrees of mine), ahead of my windshield (its
// rear 0..150 m along my path), on my road (within a few metres of my path - which bends with my yaw rate, so a truck ahead in a curve
// stays in my lane - and within 3 m of my height: an overpass is no lead), and is not parked, nor mine (my truck, my trailers: the host
// passes their ids). Its class comes from its own size (traffic packs bring their own models: no names). It fades in over a few tenths of
// a second and is held a second after it is no longer seen - a reading missed, a vehicle half hidden for a frame - so the spray never
// pops.

#include <cstdint>
#include <vector>

#include "simulation/follow_spray.h"
#include "utils/vec.h"

namespace rr::sim {

// A vehicle of the world as the game holds it.
struct WorldVehicle {
    std::uint64_t id = 0;     // stable while it lives (the game's object, or its own id)
    Vec3 position;            // m, world space (X east, Y up, Z south): the centre of its bounding box
    Vec3 forward;             // unit, world space: the way it faces
    double length = 4.5, width = 1.8, height = 1.5; // m: its bounding box (with its trailers when the host chains them)
    double speed = 0.0;       // m/s along its forward (negative: reversing)
    bool parked = false;
    bool hasTrailer = false;
};

// My truck, world space.
struct MyVehicle {
    Vec3 position;        // m: the truck's origin (the SDK's world placement)
    Euler orientation;    // the SDK's (heading, pitch, roll in rotations)
    Vec3 windshield;      // m, vehicle space (X right, Y up, Z backward): where my windshield's bottom centre lies
    double speed = 0.0;   // m/s
    double yawRate = 0.0; // rad/s, + turning left (the SDK's angular velocity y x 2 pi)
};

struct LeadSelectTuning {
    double maxGap = 150.0;      // m
    double corridor = 6.0;      // m either side of my path (the next lane's lead spreads its cloud into mine: the model weighs it)
    double maxHeightDiff = 3.0; // m (overpasses, the road below)
    double minHeadingCos = 0.866; // 30 degrees
    double fadeIn = 0.4;        // s
    double hold = 1.0;          // s
    double fadeOut = 0.4;       // s
    int maxLeads = 4;
};

// The class by its size: a car under 1.9 m tall, a van under 2.7 m (and under 7.5 m long), a semi when it pulls a trailer or is longer than
// 13 m, else a coach or rigid truck.
LeadKind LeadKindOfSize(double length, double height, bool hasTrailer);

// One vehicle in my frame (no state): false when it is not a lead candidate (parked, behind, beside, too far, another way, another level).
// `out` gets its gap (my windshield to its rear along my path), its lateral offset from my path (+ right), its speed along my way.
bool LeadInMyFrame(const WorldVehicle& v, const MyVehicle& me, const LeadSelectTuning& tuning, LeadVehicle& out);

class LeadSelector {
public:
    // The world's vehicles this reading (`now` s); `mine`: ids to leave out (my truck, my trailers). Returns the leads with their weight
    // (fade in/hold/out), nearest first, at most tuning.maxLeads.
    const std::vector<LeadVehicle>& Update(double now, const std::vector<WorldVehicle>& world, const MyVehicle& me,
                                           const std::vector<std::uint64_t>& mine, const LeadSelectTuning& tuning = {});
    void Reset();
    const std::vector<LeadVehicle>& Leads() const { return leads_; }

private:
    struct Track {
        std::uint64_t id = 0;
        LeadVehicle last;
        double weight = 0.0;
        double seenAt = -1e9;
        double updatedAt = -1e9;
    };
    std::vector<Track> tracks_;
    std::vector<LeadVehicle> leads_;
};

} // namespace rr::sim
