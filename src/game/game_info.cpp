#include "game/game_info.h"

#include <windows.h>

#include <atomic>

#include "eurotrucks2/scssdk_eut2.h"
#include "eurotrucks2/scssdk_telemetry_eut2.h"
#include "amtrucks/scssdk_ats.h"
#include "amtrucks/scssdk_telemetry_ats.h"

namespace rr::game {
namespace {

constexpr GameInfo kEts2{GameId::Ets2, SCS_GAME_ID_EUT2, "Euro Truck Simulator 2", "ETS2", "Euro Truck Simulator 2", "eurotrucks2.exe",
                         "core_ets2mp.dll", 227300};
constexpr GameInfo kAts{GameId::Ats, SCS_GAME_ID_ATS, "American Truck Simulator", "ATS", "American Truck Simulator", "amtrucks.exe",
                        "core_atsmp.dll", 270880};
constexpr GameInfo kUnknown{GameId::Unknown, "", "the game", "?", "Euro Truck Simulator 2", "", "core_ets2mp.dll", 0};

std::atomic<GameId> g_current{GameId::Unknown};

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool EqualsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (Lower(a[i]) != Lower(b[i])) return false;
    return true;
}

bool MultiplayerModuleLoaded(const GameInfo& g) {
    return g.multiplayerModule[0] && GetModuleHandleA(g.multiplayerModule) != nullptr;
}

} // namespace

const GameInfo& InfoFor(GameId id) {
    switch (id) {
    case GameId::Ets2: return kEts2;
    case GameId::Ats: return kAts;
    case GameId::Unknown: break;
    }
    return kUnknown;
}

GameId GameFromSdkId(std::string_view sdkId) {
    if (sdkId == kEts2.sdkId) return GameId::Ets2;
    if (sdkId == kAts.sdkId) return GameId::Ats;
    return GameId::Unknown;
}

GameId GameFromExeName(std::string_view nameOrPath) {
    const std::size_t slash = nameOrPath.find_last_of("/\\");
    std::string_view name = slash == std::string_view::npos ? nameOrPath : nameOrPath.substr(slash + 1);
    if (name.size() > 4 && EqualsNoCase(name.substr(name.size() - 4), ".exe")) name.remove_suffix(4);
    for (const GameInfo* g : {&kEts2, &kAts}) {
        std::string_view exe = g->exeName;
        exe.remove_suffix(4);
        if (EqualsNoCase(name, exe)) return g->id;
    }
    return GameId::Unknown;
}

GameId DetectGame(std::string_view sdkId, std::string_view exePath) {
    const GameId bySdk = GameFromSdkId(sdkId);
    return bySdk != GameId::Unknown ? bySdk : GameFromExeName(exePath);
}

GameId Current() { return g_current.load(); }
void SetCurrent(GameId id) { g_current.store(id); }

bool MultiplayerLoaded() {
    const GameId id = Current();
    if (id == GameId::Unknown) return MultiplayerModuleLoaded(kEts2) || MultiplayerModuleLoaded(kAts);
    return MultiplayerModuleLoaded(InfoFor(id));
}

TelemetryVersion CheckTelemetryVersion(GameId id, std::uint32_t gameVersion) {
    const std::uint32_t oldest = id == GameId::Ats ? SCS_TELEMETRY_ATS_GAME_VERSION_1_00 : SCS_TELEMETRY_EUT2_GAME_VERSION_1_00;
    const std::uint32_t current = id == GameId::Ats ? SCS_TELEMETRY_ATS_GAME_VERSION_CURRENT : SCS_TELEMETRY_EUT2_GAME_VERSION_CURRENT;
    if (gameVersion < oldest) return TelemetryVersion::TooOld;
    if (SCS_GET_MAJOR_VERSION(gameVersion) > SCS_GET_MAJOR_VERSION(current)) return TelemetryVersion::Newer;
    return TelemetryVersion::Ok;
}

} // namespace rr::game
