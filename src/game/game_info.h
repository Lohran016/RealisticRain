#pragma once
// Which SCS game the plugin runs in (Euro Truck Simulator 2 or American Truck Simulator) and what differs between them: the
// Documents folder (config, game.log.txt, profiles), the name shown to the player, the TruckersMP-style multiplayer module
// (the panel and the developer tools stay off while it is loaded), the Steam app id and the executable's name.
//
// One small place that knows it, free of the game and of D3D so it is tested (tests/test_game_info.cpp): the plugin sets the
// current game once at start from the SDK's game id ("eut2", "ats"), with the executable's name as the fallback.

#include <cstdint>
#include <string>
#include <string_view>

namespace rr::game {

enum class GameId { Unknown, Ets2, Ats };

struct GameInfo {
    GameId id;
    const char* sdkId;             // the telemetry SDK's game_id: "eut2", "ats" ("" when unknown)
    const char* displayName;       // "Euro Truck Simulator 2"
    const char* shortName;         // "ETS2"
    const char* documentsFolder;   // under the user's Documents: "Euro Truck Simulator 2"
    const char* exeName;           // bin\win_x64\<exe>: "eurotrucks2.exe"
    const char* multiplayerModule; // core_ets2mp.dll / core_atsmp.dll
    int steamAppId;                // 227300 / 270880
};

// The descriptor of `id`. Unknown carries Euro Truck Simulator 2's folder and module names (what the plugin assumed before it
// knew another game), with the display name "the game".
const GameInfo& InfoFor(GameId id);

// "eut2" -> Ets2, "ats" -> Ats (exact, as the SDK passes it); anything else Unknown.
GameId GameFromSdkId(std::string_view sdkId);
// The game of an executable's name or path ("eurotrucks2.exe", "C:\...\bin\win_x64\amtrucks.exe"), without regard to case and to
// the ".exe"; Unknown for any other.
GameId GameFromExeName(std::string_view nameOrPath);
// The SDK's id first, the executable's name when the id is missing or unknown.
GameId DetectGame(std::string_view sdkId, std::string_view exePath);

// The game the plugin runs in: Unknown until SetCurrent (tools outside the game never set it).
GameId Current();
void SetCurrent(GameId id);
inline const GameInfo& CurrentInfo() { return InfoFor(Current()); }

// Whether the multiplayer module of the current game is loaded in this process (Unknown: either game's). Windows only.
bool MultiplayerLoaded();

// The telemetry game version against the SDK constants of `id` (Unknown uses Euro Truck Simulator 2's):
enum class TelemetryVersion {
    Ok,
    TooOld, // below the SDK's 1.00
    Newer,  // a newer major version than the SDK knows: channel semantics may have changed
};
TelemetryVersion CheckTelemetryVersion(GameId id, std::uint32_t gameVersion);

} // namespace rr::game
