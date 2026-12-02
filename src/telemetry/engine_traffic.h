#pragma once
// The game's AI traffic, read from its memory (2026-11-17; the spray of the vehicle ahead - src/simulation/follow_spray.h, lead_select.h).
//
// The SCS telemetry SDK carries no other vehicle, so the vehicle ahead is read where the game keeps its traffic (the user chose it:
// "Memória então"). The game has one traffic manager (traffic_u; source prism\eurotrucks\game\traffic\traffic.cpp), its pointer in one
// global (GameMemory::TrafficGlobal: two code signatures that must agree). It keeps its spawned AI vehicles in two engine arrays of 16-byte
// entries (+0xF0 the local ones, +0x120 a second set - the game's own vehicle-ahead search, the ADAS one, reads exactly those two), each
// entry an actor pointer. An actor (traffic_actor_t): +0x00 its virtual table (slot 1 is get_type: `mov eax, N; ret`, 1 an AI vehicle, 3 an
// AI trailer), +0x28 its place in its cell (3 floats), +0x34/+0x36 the cell (int16 x, z; 512 m each: world X = cell x * 512 + x - the SDK's
// own truck placement takes the same form), +0x38 its quaternion (w, x, y, z: forward = q (0, 0, -1) q*), +0x48/+0x54 its model's box (min,
// max: its front at min.z, its rear at max.z), +0x68 the next actor of its combination (its trailer). An AI vehicle: +0x238 its physics
// (speed at +0x70 when its flags at +0x1C hold bit 1, else its kinematic speed at +0x43C - as the game's getter), +0x420 its id.
// Reverse-engineered statically on ETS2 1.62.3.3 and ATS 1.62.2.2 (identical); E:\RainReal_scratch\rea\NOTES_traffic.md. The player's own
// rig is in none of those arrays.
//
// Offsets belong to a game version: every read is guarded, every vehicle checked (its virtual table in the image's read-only data, its type
// by the game's own get_type bytes, a unit quaternion, a box of a vehicle's size, a speed a vehicle has, a place near mine), and readings that
// keep failing give the reader up for the session with one line in the log - the spray then has no vehicle ahead (as before), nothing else
// changes.

#include <cstdint>
#include <vector>

#include "simulation/lead_select.h"
#include "utils/vec.h"

namespace rr {

struct TrafficReading {
    bool ok = false;          // read and checked (an empty road reads ok with no vehicle)
    const char* why = "not read";
    int entries = 0;          // in the game's arrays
    int vehicles = 0;         // taken (checked, within range)
    int rejected = 0;         // failed a check
    int trailers = 0;         // trailers chained to them
};

class EngineTraffic {
public:
    void SetGame(std::uintptr_t trafficGlobal, std::uintptr_t textBegin, std::uintptr_t textEnd, std::uintptr_t rdataBegin, std::uintptr_t rdataEnd);
    bool Known() const { return global_ != 0; }
    bool GaveUp() const { return gaveUp_; }
    // The AI vehicles within `range` m of `near` (world, the SDK's frame), as the game holds them now (the caller's thread: between two of
    // the game's steps - the present). Returns this reading's account; `out` holds the vehicles (empty when not ok).
    TrafficReading Read(std::vector<sim::WorldVehicle>& out, const Vec3& near, double range);

private:
    std::uintptr_t global_ = 0, textBegin_ = 0, textEnd_ = 0, rdataBegin_ = 0, rdataEnd_ = 0;
    int badReadings_ = 0;
    bool gaveUp_ = false;
    bool loggedFirst_ = false;
};

} // namespace rr
