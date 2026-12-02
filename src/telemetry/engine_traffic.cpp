#include "telemetry/engine_traffic.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "utils/log.h"
#include "utils/seh.h"

namespace rr {

namespace {

// Layout of the 1.62 games (see the header; E:\RainReal_scratch\rea\NOTES_traffic.md).
constexpr std::uintptr_t kSpawnedLocal = 0xF0, kSpawnedOther = 0x120, kSpawnedStride = 16, kAllowed = 0x5D8;
constexpr std::uintptr_t kArrayData = 0x8, kArrayCount = 0x10;
constexpr std::uintptr_t kActorPos = 0x28, kActorCellX = 0x34, kActorCellZ = 0x36, kActorQuat = 0x38, kActorBoxMin = 0x48, kActorBoxMax = 0x54;
constexpr std::uintptr_t kActorNext = 0x68;
constexpr std::uintptr_t kAiPhysics = 0x238, kAiId = 0x420, kAiKinematicSpeed = 0x43C;
constexpr std::uintptr_t kPhysicsMode = 0x18, kPhysicsFlags = 0x1C, kPhysicsSpeed = 0x70;
constexpr int kTypeAiVehicle = 1, kTypeAiTrailer = 3;
constexpr double kCell = 512.0;
constexpr int kMaxEntries = 500;
constexpr int kMaxTrailers = 4;
constexpr int kGiveUpReadings = 10; // readings in a row that fail before the reader is given up for the session

bool UserPointer(std::uintptr_t p) { return p >= 0x10000 && p <= 0x7FFFFFFEFFFFull && (p & 7) == 0; }

template <class T>
T Load(std::uintptr_t address) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(address), sizeof(T));
    return v;
}

struct Quat {
    double w, x, y, z;
};
// q v q* (w, x, y, z).
Vec3 Rotate(const Quat& q, const Vec3& v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t{2.0 * (u.y * v.z - u.z * v.y), 2.0 * (u.z * v.x - u.x * v.z), 2.0 * (u.x * v.y - u.y * v.x)};
    return {v.x + q.w * t.x + (u.y * t.z - u.z * t.y), v.y + q.w * t.y + (u.z * t.x - u.x * t.z), v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}

// One actor as the reader takes it.
struct Actor {
    Vec3 pos;      // world (the SDK's frame)
    Quat q{1, 0, 0, 0};
    Vec3 boxMin, boxMax;
    bool ok = false;
    const char* why = "";
};

} // namespace

void EngineTraffic::SetGame(std::uintptr_t trafficGlobal, std::uintptr_t textBegin, std::uintptr_t textEnd, std::uintptr_t rdataBegin, std::uintptr_t rdataEnd) {
    global_ = trafficGlobal;
    textBegin_ = textBegin;
    textEnd_ = textEnd;
    rdataBegin_ = rdataBegin;
    rdataEnd_ = rdataEnd;
}

TrafficReading EngineTraffic::Read(std::vector<sim::WorldVehicle>& out, const Vec3& near, double range) {
    out.clear();
    TrafficReading r;
    if (!global_ || gaveUp_) {
        r.why = gaveUp_ ? "given up (another game version)" : "not found";
        return r;
    }
    const std::uintptr_t textB = textBegin_, textE = textEnd_, rdataB = rdataBegin_, rdataE = rdataEnd_;
    // The actor's type by its get_type function's own bytes (`mov eax, N; ret`), without calling the game's code: -1 when it is not that.
    const auto typeOf = [&](std::uintptr_t a) -> int {
        const auto vt = Load<std::uintptr_t>(a);
        if (vt < rdataB || vt + 16 > rdataE || (vt & 7) != 0) return -1;
        const auto fn = Load<std::uintptr_t>(vt + 8);
        if (fn < textB || fn + 6 > textE) return -1;
        const auto* b = reinterpret_cast<const std::uint8_t*>(fn);
        if (b[0] != 0xB8 || b[2] != 0 || b[3] != 0 || b[4] != 0 || b[5] != 0xC3) return -1;
        return b[1];
    };
    const auto actorOf = [&](std::uintptr_t a) {
        Actor o;
        float p[3], qv[4], mn[3], mx[3];
        std::memcpy(p, reinterpret_cast<const void*>(a + kActorPos), sizeof(p));
        std::memcpy(qv, reinterpret_cast<const void*>(a + kActorQuat), sizeof(qv));
        std::memcpy(mn, reinterpret_cast<const void*>(a + kActorBoxMin), sizeof(mn));
        std::memcpy(mx, reinterpret_cast<const void*>(a + kActorBoxMax), sizeof(mx));
        const auto cx = Load<std::int16_t>(a + kActorCellX), cz = Load<std::int16_t>(a + kActorCellZ);
        for (float v : p)
            if (!std::isfinite(v)) return o.why = "place", o;
        if (std::fabs(p[0]) > 1024.0f || std::fabs(p[2]) > 1024.0f || std::fabs(p[1]) > 3000.0f) return o.why = "place", o;
        o.q = {qv[0], qv[1], qv[2], qv[3]};
        const double qn = std::sqrt(o.q.w * o.q.w + o.q.x * o.q.x + o.q.y * o.q.y + o.q.z * o.q.z);
        if (!std::isfinite(qn) || qn < 0.98 || qn > 1.02) return o.why = "quaternion", o;
        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(mn[k]) || !std::isfinite(mx[k]) || !(mn[k] < mx[k]) || std::fabs(mn[k]) > 100.0f || std::fabs(mx[k]) > 100.0f)
                return o.why = "box (its model not loaded yet)", o;
        o.pos = {static_cast<double>(cx) * kCell + p[0], p[1], static_cast<double>(cz) * kCell + p[2]};
        o.boxMin = {mn[0], mn[1], mn[2]};
        o.boxMax = {mx[0], mx[1], mx[2]};
        o.ok = true;
        return o;
    };
    std::vector<sim::WorldVehicle> taken;
    const char* why = "read";
    int entries = 0, rejected = 0, trailers = 0;
    bool layout = true;
    const bool guarded = GuardedInvoke([&] {
        const auto t = Load<std::uintptr_t>(global_);
        if (!t) {
            why = "no traffic (a menu, loading)";
            return;
        }
        if (!UserPointer(t)) {
            why = "the traffic manager's pointer is none";
            layout = false;
            return;
        }
        const auto allowed = Load<std::uint32_t>(t + kAllowed);
        for (const std::uintptr_t arr : {kSpawnedLocal, kSpawnedOther}) {
            const auto data = Load<std::uintptr_t>(t + arr + kArrayData);
            const auto count = Load<std::uint64_t>(t + arr + kArrayCount);
            if (count == 0) continue;
            if (count > static_cast<std::uint64_t>(kMaxEntries) || count > static_cast<std::uint64_t>(allowed) + 64u || !UserPointer(data)) {
                why = "the vehicles' array is none (another game version)";
                layout = false;
                return;
            }
            for (std::uint64_t i = 0; i < count; ++i) {
                ++entries;
                const auto a = Load<std::uintptr_t>(data + kSpawnedStride * i);
                if (!UserPointer(a) || typeOf(a) != kTypeAiVehicle) {
                    ++rejected;
                    continue;
                }
                const Actor body = actorOf(a);
                if (!body.ok) {
                    ++rejected;
                    continue;
                }
                const Vec3 size = body.boxMax - body.boxMin;
                if (size.z < 1.0 || size.z > 25.0 || size.x < 1.0 || size.x > 3.5 || size.y < 0.5 || size.y > 5.0) {
                    ++rejected;
                    continue;
                }
                // (far ones are left: the spray reaches 150 m)
                if (Length(body.pos - near) > range) continue;
                // Its speed as the game's own getter takes it: the physics' when it runs one, else the kinematic.
                double speed = Load<float>(a + kAiKinematicSpeed);
                const auto phys = Load<std::uintptr_t>(a + kAiPhysics);
                if (UserPointer(phys) && (Load<std::uint8_t>(phys + kPhysicsFlags) & 1u) != 0) {
                    const float v = Load<float>(phys + kPhysicsSpeed);
                    const auto mode = Load<std::uint32_t>(phys + kPhysicsMode);
                    speed = mode >= 1 && mode <= 3 ? v : std::fabs(v);
                }
                if (!std::isfinite(speed) || std::fabs(speed) > 70.0) {
                    ++rejected;
                    continue;
                }
                const Vec3 c{0.5 * (body.boxMin.x + body.boxMax.x), 0.5 * (body.boxMin.y + body.boxMax.y), 0.0};
                const Vec3 front = body.pos + Rotate(body.q, {c.x, c.y, body.boxMin.z});
                Vec3 rear = body.pos + Rotate(body.q, {c.x, c.y, body.boxMax.z});
                double width = size.x, height = size.y;
                // Its trailers (the combination's chain): the rig's rear is the last one's.
                int chained = 0;
                std::uintptr_t next = Load<std::uintptr_t>(a + kActorNext);
                while (UserPointer(next) && chained < kMaxTrailers && typeOf(next) == kTypeAiTrailer) {
                    const Actor tr = actorOf(next);
                    if (!tr.ok) break;
                    const Vec3 tc{0.5 * (tr.boxMin.x + tr.boxMax.x), 0.5 * (tr.boxMin.y + tr.boxMax.y), 0.0};
                    rear = tr.pos + Rotate(tr.q, {tc.x, tc.y, tr.boxMax.z});
                    width = std::max(width, tr.boxMax.x - tr.boxMin.x);
                    height = std::max(height, tr.boxMax.y - tr.boxMin.y);
                    ++chained;
                    next = Load<std::uintptr_t>(next + kActorNext);
                }
                trailers += chained;
                sim::WorldVehicle w;
                w.id = (static_cast<std::uint64_t>(Load<std::uint32_t>(a + kAiId)) << 32) ^ static_cast<std::uint64_t>(a);
                w.position = 0.5 * (front + rear);
                const Vec3 fwd = Rotate(body.q, {0.0, 0.0, -1.0});
                w.forward = fwd;
                w.length = std::hypot(front.x - rear.x, front.z - rear.z);
                w.width = width;
                w.height = height;
                w.speed = speed;
                w.hasTrailer = chained > 0;
                taken.push_back(w);
            }
        }
    });
    r.entries = entries;
    r.rejected = rejected;
    r.trailers = trailers;
    if (!guarded) {
        r.why = "a read faulted";
        layout = false;
    } else {
        r.why = why;
    }
    // A reading fails when the layout is not the one known, or when most of its entries fail their checks (a few vehicles whose models are
    // still loading are normal).
    const bool bad = !layout || (entries >= 4 && rejected * 2 > entries);
    if (bad) {
        if (++badReadings_ >= kGiveUpReadings) {
            gaveUp_ = true;
            LogWarn("Traffic reader given up: {} readings in a row did not match the layout known on 1.62 ({}; {} entries, {} rejected) - the spray "
                    "of the vehicle ahead stays without a vehicle (another game version?)",
                    badReadings_, r.why, entries, rejected);
        }
        r.ok = false;
        if (!layout) return r;
        r.why = "most vehicles failed their checks";
        return r;
    }
    badReadings_ = 0;
    r.ok = true;
    r.vehicles = static_cast<int>(taken.size());
    out = std::move(taken);
    if (!loggedFirst_ && entries > 0) {
        loggedFirst_ = true;
        LogInfo("Traffic reader: {} AI vehicles in the game's arrays, {} within {:.0f} m, {} trailers chained, {} rejected", entries, r.vehicles, range,
                trailers, rejected);
    }
    return r;
}

} // namespace rr
