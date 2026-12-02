#include "test_framework.h"

#include <string>

#include "game/game_cfg.h"
#include "game/game_info.h"

using namespace rr::game;

// The two games: the SDK's ids, the names, folders, executables, multiplayer modules and Steam ids the plugin keys on.
RR_TEST(GameInfo_Descriptors) {
    const GameInfo& e = InfoFor(GameId::Ets2);
    RR_CHECK(e.id == GameId::Ets2);
    RR_CHECK_EQ(std::string(e.sdkId), std::string("eut2"));
    RR_CHECK_EQ(std::string(e.displayName), std::string("Euro Truck Simulator 2"));
    RR_CHECK_EQ(std::string(e.documentsFolder), std::string("Euro Truck Simulator 2"));
    RR_CHECK_EQ(std::string(e.exeName), std::string("eurotrucks2.exe"));
    RR_CHECK_EQ(std::string(e.multiplayerModule), std::string("core_ets2mp.dll"));
    RR_CHECK_EQ(e.steamAppId, 227300);
    const GameInfo& a = InfoFor(GameId::Ats);
    RR_CHECK(a.id == GameId::Ats);
    RR_CHECK_EQ(std::string(a.sdkId), std::string("ats"));
    RR_CHECK_EQ(std::string(a.displayName), std::string("American Truck Simulator"));
    RR_CHECK_EQ(std::string(a.documentsFolder), std::string("American Truck Simulator"));
    RR_CHECK_EQ(std::string(a.exeName), std::string("amtrucks.exe"));
    RR_CHECK_EQ(std::string(a.multiplayerModule), std::string("core_atsmp.dll"));
    RR_CHECK_EQ(a.steamAppId, 270880);
    // an unknown game keeps what the plugin assumed before it knew another (ETS2's folder), without a game of its own
    const GameInfo& u = InfoFor(GameId::Unknown);
    RR_CHECK(u.id == GameId::Unknown);
    RR_CHECK_EQ(std::string(u.documentsFolder), std::string("Euro Truck Simulator 2"));
    RR_CHECK_EQ(u.steamAppId, 0);
}

RR_TEST(GameInfo_FromSdkId) {
    RR_CHECK(GameFromSdkId("eut2") == GameId::Ets2);
    RR_CHECK(GameFromSdkId("ats") == GameId::Ats);
    RR_CHECK(GameFromSdkId("") == GameId::Unknown);
    RR_CHECK(GameFromSdkId("ATS") == GameId::Unknown); // exact, as the SDK passes it
    RR_CHECK(GameFromSdkId("eut") == GameId::Unknown);
    RR_CHECK(GameFromSdkId("scs") == GameId::Unknown);
}

RR_TEST(GameInfo_FromExeName) {
    RR_CHECK(GameFromExeName("eurotrucks2.exe") == GameId::Ets2);
    RR_CHECK(GameFromExeName("EuroTrucks2.EXE") == GameId::Ets2);
    RR_CHECK(GameFromExeName("eurotrucks2") == GameId::Ets2);
    RR_CHECK(GameFromExeName("amtrucks.exe") == GameId::Ats);
    RR_CHECK(GameFromExeName("AmTrucks.exe") == GameId::Ats);
    RR_CHECK(GameFromExeName("C:\\Program Files (x86)\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe") == GameId::Ats);
    RR_CHECK(GameFromExeName("F:/SteamLibrary/steamapps/common/Euro Truck Simulator 2/bin/win_x64/eurotrucks2.exe") == GameId::Ets2);
    RR_CHECK(GameFromExeName("") == GameId::Unknown);
    RR_CHECK(GameFromExeName("rain_lab.exe") == GameId::Unknown);
    RR_CHECK(GameFromExeName("amtrucks.exe.bak") == GameId::Unknown);
    RR_CHECK(GameFromExeName("notamtrucks.exe") == GameId::Unknown);
}

// The SDK's id wins; the executable's name only when the id is missing or one the plugin does not know.
RR_TEST(GameInfo_DetectGame) {
    RR_CHECK(DetectGame("ats", "eurotrucks2.exe") == GameId::Ats);
    RR_CHECK(DetectGame("eut2", "amtrucks.exe") == GameId::Ets2);
    RR_CHECK(DetectGame("", "amtrucks.exe") == GameId::Ats);
    RR_CHECK(DetectGame("something", "eurotrucks2.exe") == GameId::Ets2);
    RR_CHECK(DetectGame("", "") == GameId::Unknown);
    RR_CHECK(DetectGame("x", "y.exe") == GameId::Unknown);
}

RR_TEST(GameInfo_Current) {
    const GameId before = Current();
    SetCurrent(GameId::Ats);
    RR_CHECK(Current() == GameId::Ats);
    RR_CHECK_EQ(std::string(CurrentInfo().documentsFolder), std::string("American Truck Simulator"));
    SetCurrent(GameId::Ets2);
    RR_CHECK_EQ(std::string(CurrentInfo().documentsFolder), std::string("Euro Truck Simulator 2"));
    // no multiplayer module of either game is loaded in the test process
    RR_CHECK(!MultiplayerLoaded());
    SetCurrent(GameId::Ats);
    RR_CHECK(!MultiplayerLoaded());
    SetCurrent(GameId::Unknown);
    RR_CHECK(!MultiplayerLoaded());
    SetCurrent(before);
}

// The telemetry game version against each game's own SDK constants (ETS2's current is 1.21, ATS's 1.8).
RR_TEST(GameInfo_TelemetryVersion) {
    auto v = [](unsigned major, unsigned minor) { return (major << 16) | minor; };
    RR_CHECK(CheckTelemetryVersion(GameId::Ets2, v(1, 21)) == TelemetryVersion::Ok);
    RR_CHECK(CheckTelemetryVersion(GameId::Ats, v(1, 8)) == TelemetryVersion::Ok);
    RR_CHECK(CheckTelemetryVersion(GameId::Ats, v(1, 0)) == TelemetryVersion::Ok);
    RR_CHECK(CheckTelemetryVersion(GameId::Ets2, v(0, 9)) == TelemetryVersion::TooOld);
    RR_CHECK(CheckTelemetryVersion(GameId::Ats, 0) == TelemetryVersion::TooOld);
    RR_CHECK(CheckTelemetryVersion(GameId::Ats, v(2, 0)) == TelemetryVersion::Newer);
    RR_CHECK(CheckTelemetryVersion(GameId::Ets2, v(2, 3)) == TelemetryVersion::Newer);
    // a newer minor version of the same major is compatible by the SDK's own rule
    RR_CHECK(CheckTelemetryVersion(GameId::Ats, v(1, 30)) == TelemetryVersion::Ok);
    RR_CHECK(CheckTelemetryVersion(GameId::Unknown, v(1, 21)) == TelemetryVersion::Ok); // checked as ETS2
}

// The game's config.cfg: the g_developer value its 'cheat' command needs above 0.
RR_TEST(GameCfg_Developer) {
    const std::string ats = "# comment\nuset g_developer \"0\"\nuset g_console \"0\"\n";
    RR_CHECK(CfgDeveloperEnabled(ats) == std::optional<bool>(false));
    const std::string ets = "uset g_lang \"en_us\"\r\nuset g_developer \"1\"\r\nuset g_console_state \"0\"\r\n";
    RR_CHECK(CfgDeveloperEnabled(ets) == std::optional<bool>(true));
    RR_CHECK_EQ(CfgValue(ets, "g_console_state").value_or("?"), std::string("0"));
    RR_CHECK(!CfgValue(ets, "g_console").has_value()); // a name that only starts like another is not it
    RR_CHECK(!CfgDeveloperEnabled("uset g_console \"1\"\n").has_value());
    RR_CHECK(!CfgDeveloperEnabled("").has_value());
    RR_CHECK(!CfgDeveloperEnabled("uset g_developer \"abc\"\n").has_value());
    RR_CHECK(CfgDeveloperEnabled("uset g_developer \"0\"\nuset g_developer \"2\"\n") == std::optional<bool>(true)); // the last line counts
}
