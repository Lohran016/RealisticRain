#include "telemetry/engine_glass.h"

#include <cmath>
#include <cstring>

#include "utils/seh.h"

namespace rr {

namespace {

// Layout of the 1.62 games (see the header).
constexpr std::uintptr_t kInteriorRenderer = 0x31b0, kOwner = 0x20, kPaneArray = 0x98;
constexpr std::uintptr_t kPaneHalf = 0x110, kPaneEdge = 0x118, kPaneWipers = 0x120, kPanePlacement = 0x15cc, kPaneLive = 0x1e8c;
// A window that opens: +0x1618 points at its record, which keeps the pane's placement as it was made (the glass closed) at +0x4c.
constexpr std::uintptr_t kPaneWindow = 0x1618, kWindowClosedPlacement = 0x4c;
// The pane's interior glass config (core_interior_glass_config, rain or snow) at +0x28; its drops_moving_offset at +0xa0 - the lead
// the game's lanes carry (interior_glass.cpp 1405efa60 passes it to the lane builder 1405ee380; ATS: the same code +0xd40, the same
// offsets; the attribute table at 0x142e0d0e0 in ETS2 1.62.3.3 names +0xa0 'drops_moving_offset', +0x9c 'drops_wiping_factor').
constexpr std::uintptr_t kPaneConfig = 0x28, kConfigDropsMovingOffset = 0xa0;
constexpr std::uintptr_t kWiperSize = 0x40;
// The pane's textures: 16-bit handles of its mask and its depth texture (0x3fff in the low 14 bits: none), the depth's range (m).
constexpr std::uintptr_t kPaneMaskHandle = 0x1e2c, kPaneDepthHandle = 0x1e2e, kPaneDepthRange = 0x1e30;
constexpr std::uint16_t kNoTexture = 0x3fff;
// The definitions: owner -> the vehicle -> its accessories -> each one's data unit; the interior's data unit holds the panes'.
constexpr std::uintptr_t kOwnerVehicle = 0x118, kVehicleParts = 0x1f8, kPartsList = 0x38, kListData = 0x8, kListCount = 0x10, kAccessoryData = 0x38;
constexpr std::uintptr_t kInteriorPanes = 0x1128, kDefLocator = 0x18, kDefBone = 0x38, kDefMask = 0x78, kDefDepth = 0x98, kDefSize = 0xb8;

bool UserPointer(std::uintptr_t p) { return p >= 0x10000 && p <= 0x7FFFFFFEFFFFull && (p & 7) == 0; }

template <class T>
T Load(std::uintptr_t address) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(address), sizeof(T));
    return v;
}

// (plain reads: the caller's guard catches a fault)
const char* ReadPanes(std::uintptr_t coreGlobal, std::uintptr_t imageBegin, std::uintptr_t imageEnd, EngineGlassSnapshot& out) {
    const auto game = Load<std::uintptr_t>(coreGlobal);
    if (!UserPointer(game)) return "no game object";
    const auto renderer = Load<std::uintptr_t>(game + kInteriorRenderer);
    if (!renderer) return "no interior (no vehicle, a menu)";
    if (!UserPointer(renderer)) return "the interior's pointer is none";
    const auto owner = Load<std::uintptr_t>(renderer + kOwner);
    if (!owner) return "no interior model";
    if (!UserPointer(owner)) return "the owner's pointer is none";
    const auto data = Load<std::uintptr_t>(owner + kPaneArray + 8);
    const auto count = Load<std::uint64_t>(owner + kPaneArray + 0x10);
    if (count == 0) return "the vehicle declares no glass panes";
    if (count > EngineGlassSnapshot::kMaxPanes || !UserPointer(data)) return "the pane list is none (another game version)";
    out.owner = owner;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto p = Load<std::uintptr_t>(data + 8 * i);
        if (!UserPointer(p)) return "a pane's pointer is none";
        const auto vtable = Load<std::uintptr_t>(p);
        if (vtable < imageBegin || vtable >= imageEnd) return "a pane is no object of the game's (another game version)";
        sim::EnginePane& e = out.pane[i];
        e = sim::EnginePane{};
        e.half = {Load<float>(p + kPaneHalf), Load<float>(p + kPaneHalf + 4)};
        e.edgeDeg = Load<float>(p + kPaneEdge);
        float pl[8];
        std::memcpy(pl, reinterpret_cast<const void*>(p + kPanePlacement), sizeof(pl));
        e.pos = {pl[0], pl[1], pl[2]};
        e.qw = pl[4], e.qx = pl[5], e.qy = pl[6], e.qz = pl[7];
        e.liveDrops = Load<std::uint32_t>(p + kPaneLive);
        {
            // (a config that is none, or a value no lead has: not read - the lane's constant stands; the pane is read all the same)
            const auto cfg = Load<std::uintptr_t>(p + kPaneConfig);
            if (UserPointer(cfg)) {
                const float lead = Load<float>(cfg + kConfigDropsMovingOffset);
                if (std::isfinite(lead) && lead >= 0.0f && lead <= 0.1f) e.dropsMovingOffset = lead;
            }
        }
        e.hasMask = (Load<std::uint16_t>(p + kPaneMaskHandle) & kNoTexture) != kNoTexture;
        e.hasDepth = (Load<std::uint16_t>(p + kPaneDepthHandle) & kNoTexture) != kNoTexture;
        if (e.hasDepth) {
            const float range = Load<float>(p + kPaneDepthRange);
            // (a range that is none a pane has: the depth is left out, the pane stands flat as before)
            if (std::isfinite(range) && range > 0.0f && range < 3.0f) e.depthRange = range;
            else e.hasDepth = false;
        }
        const auto window = Load<std::uintptr_t>(p + kPaneWindow);
        if (window) {
            if (!UserPointer(window)) return "a pane's window record is none (another game version)";
            float closed[8];
            std::memcpy(closed, reinterpret_cast<const void*>(window + kWindowClosedPlacement), sizeof(closed));
            // (the record's copy of the placement: a unit quaternion and a place near the pane's own - else it is not laid out as
            // known, and the pane is taken as it stands)
            const double qn = std::sqrt(static_cast<double>(closed[4]) * closed[4] + static_cast<double>(closed[5]) * closed[5] +
                                        static_cast<double>(closed[6]) * closed[6] + static_cast<double>(closed[7]) * closed[7]);
            const Vec3 closedPos{closed[0], closed[1], closed[2]};
            if (std::isfinite(qn) && std::fabs(qn - 1.0) < 1e-3 && std::isfinite(closed[0]) && std::isfinite(closed[1]) && std::isfinite(closed[2]) &&
                Length(closedPos - e.pos) < 2.0) {
                e.openable = true;
                e.closedPos = closedPos;
            }
        }
        const auto wipers = Load<std::uintptr_t>(p + kPaneWipers + 8);
        const auto wiperCount = Load<std::uint64_t>(p + kPaneWipers + 0x10);
        if (wiperCount > 4 || (wiperCount > 0 && !UserPointer(wipers))) return "a pane's wipers are none (another game version)";
        e.wiperCount = static_cast<int>(wiperCount);
        for (int w = 0; w < e.wiperCount; ++w) {
            const std::uintptr_t a = wipers + kWiperSize * static_cast<std::uintptr_t>(w);
            float f[8];
            std::memcpy(f, reinterpret_cast<const void*>(a), sizeof(f));
            sim::EngineWiper& ew = e.wiper[w];
            ew.p0Prev = {f[0], f[1]};
            ew.p0 = {f[2], f[3]};
            ew.p1Prev = {f[4], f[5]};
            ew.p1 = {f[6], f[7]};
            ew.valid = Load<std::uint8_t>(a + 0x20) != 0;
            ew.bone = Load<std::int32_t>(a + 0x30);
            ew.length = Load<float>(a + 0x34);
        }
        if (!sim::PlausiblePane(e)) return "a pane's values are none a pane has (another game version)";
    }
    out.count = static_cast<int>(count);
    return nullptr;
}

// A string of the game's definitions (a pointer to its characters first): plain text of a path or a name, or nothing.
bool LoadText(std::uintptr_t at, char* out, std::size_t cap) {
    out[0] = '\0';
    const auto chars = Load<std::uintptr_t>(at);
    if (!chars) return true; // (no string: empty)
    if (!UserPointer(chars & ~std::uintptr_t{7})) return false;
    std::size_t n = 0;
    for (; n + 1 < cap; ++n) {
        const char c = Load<char>(chars + n);
        if (c == '\0') break;
        if (c < 0x20 || c > 0x7e) return false; // (no text: not laid out as known)
        out[n] = c;
    }
    out[n] = '\0';
    return n + 1 < cap;
}

// (plain reads: the caller's guard catches a fault)
const char* ReadDefs(std::uintptr_t owner, const EngineGlassSnapshot& of, EngineGlassDefs& out) {
    const auto vehicle = Load<std::uintptr_t>(owner + kOwnerVehicle);
    if (!UserPointer(vehicle)) return "no vehicle behind the panes";
    const auto parts = Load<std::uintptr_t>(vehicle + kVehicleParts);
    if (!UserPointer(parts)) return "the vehicle's parts are none";
    const auto list = Load<std::uintptr_t>(parts + kPartsList);
    if (!UserPointer(list)) return "the vehicle's accessories are none";
    const auto data = Load<std::uintptr_t>(list + kListData);
    const auto count = Load<std::uint64_t>(list + kListCount);
    if (!UserPointer(data) || count == 0 || count > 4096) return "the vehicle's accessory list is none";
    for (std::uint64_t a = 0; a < count; ++a) {
        // Each accessory under a guard of its own: most are no interior, and their data units end long before the interior's
        // pane list would lie (a read past one of them into no memory must not cost the interior's).
        const char* result = "";
        const bool ok = GuardedInvoke([&] {
            const auto accessory = Load<std::uintptr_t>(data + 8 * a);
            if (!UserPointer(accessory)) return;
            const auto unit = Load<std::uintptr_t>(accessory + kAccessoryData);
            if (!UserPointer(unit)) return;
            // The interior's data: as many panes as the engine has, each of its pane's own size.
            const auto panes = Load<std::uintptr_t>(unit + kInteriorPanes + 8);
            const auto paneCount = Load<std::uint64_t>(unit + kInteriorPanes + 0x10);
            if (paneCount != static_cast<std::uint64_t>(of.count) || !UserPointer(panes)) return;
            for (int i = 0; i < of.count; ++i) {
                const auto def = Load<std::uintptr_t>(panes + 8 * static_cast<std::uintptr_t>(i));
                if (!UserPointer(def)) return;
                const float w = Load<float>(def + kDefSize), h = Load<float>(def + kDefSize + 4);
                if (!std::isfinite(w) || !std::isfinite(h) || std::fabs(w - 2.0 * of.pane[i].half.x) > 2e-3 || std::fabs(h - 2.0 * of.pane[i].half.y) > 2e-3) return;
            }
            for (int i = 0; i < of.count; ++i) {
                const auto def = Load<std::uintptr_t>(panes + 8 * static_cast<std::uintptr_t>(i));
                EngineGlassDefs::Pane& d = out.pane[i];
                if (!LoadText(def + kDefLocator, d.name, sizeof(d.name)) || !LoadText(def + kDefBone, d.bone, sizeof(d.bone)) ||
                    !LoadText(def + kDefMask, d.mask, sizeof(d.mask)) || !LoadText(def + kDefDepth, d.depth, sizeof(d.depth))) {
                    result = "a pane's definition holds no text where its names are (another game version)";
                    return;
                }
            }
            result = nullptr;
        });
        if (!ok) continue;
        if (result == nullptr) {
            out.count = of.count;
            return nullptr;
        }
        if (result[0] != '\0') return result;
    }
    return "no accessory of the vehicle holds these panes' definitions (another game version)";
}

} // namespace

const EngineGlassDefs& EngineGlass::Defs(const EngineGlassSnapshot& of) {
    if (!of.valid || !of.owner) {
        if (defs_.owner != 0 || defs_.known) defs_ = EngineGlassDefs{};
        return defs_;
    }
    if (defs_.owner == of.owner && defs_.count == of.count) return defs_; // (read once: known, or not readable for this vehicle)
    defs_ = EngineGlassDefs{};
    defs_.owner = of.owner;
    defs_.count = of.count;
    EngineGlassDefs read;
    const char* why = "a read faulted";
    const bool ok = GuardedInvoke([&] { why = ReadDefs(of.owner, of, read); });
    if (ok && why == nullptr) {
        read.owner = of.owner;
        read.known = true;
        read.why = "";
        defs_ = read;
    } else {
        defs_.why = ok ? why : "a read faulted";
    }
    return defs_;
}

void EngineGlass::SetGame(std::uintptr_t coreGlobal, std::uintptr_t imageBegin, std::uintptr_t imageEnd) {
    coreGlobal_ = coreGlobal;
    imageBegin_ = imageBegin;
    imageEnd_ = imageEnd;
}

void EngineGlass::Read(EngineGlassSnapshot& out) const {
    out.valid = false;
    out.count = 0;
    out.owner = 0;
    if (!coreGlobal_) {
        out.why = "the game object was not found (another game version)";
        return;
    }
    const char* why = "a read faulted";
    const bool ok = GuardedInvoke([&] { why = ReadPanes(coreGlobal_, imageBegin_, imageEnd_, out); });
    if (!ok) why = "a read faulted";
    out.valid = ok && why == nullptr;
    out.why = out.valid ? "" : why;
    if (!out.valid) out.count = 0;
}

} // namespace rr
