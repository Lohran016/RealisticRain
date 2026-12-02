// RealisticRainDev.dll: the developer's tools for RealisticRainPlugin.dll (src/core/dev_api.h). Kept on the developer's
// machine only, never in a release: the player's plugin is the same without it.
//
// The game loads every DLL of bin\win_x64\plugins and calls its scs_telemetry_init: this one registers nothing. The plugin
// finds it among the loaded modules and attaches it (RealisticRainDev_Attach).

#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <format>
#include <string>

#include "dev/dev_host.h"
#include "dev/game_catalog.h"
#include "dev/look_controller.h"
#include "dev/mod_catalog.h"
#include "game/game_info.h"
#include "scssdk_telemetry.h"

namespace rr::dev {
namespace {

std::atomic<const RRHostApi*> g_host{nullptr};

void EnableCheatOnGameThread(void*) { EnableCheatCommand(); }

// The harness's look_to: the head aimed from here, frame by frame (look_controller.h).
LookController g_look;
std::string g_status;

void Frame(double dt) {
    const RRHostApi* h = Host();
    if (!h || !h->headOrientation || g_look.GetState() != LookController::State::Moving) return;
    double heading = 0.0, pitch = 0.0;
    if (!h->headOrientation(&heading, &pitch)) return;
    const LookController::Counts c = g_look.Step(dt, heading, pitch, MotionPending());
    if (c.dx || c.dy) InjectMotion(c.dx, c.dy);
    if (g_look.GetState() != LookController::State::Moving) {
        SetMotionPerRead(40);
        LogInfo("Harness look_to: {} at heading {:.1f} pitch {:.1f} (target {:.1f} {:.1f}) in {:.2f} s, {} bursts, {:.1f} / {:.1f} counts a degree",
                g_look.StateName(), g_look.Heading(), g_look.Pitch(), g_look.TargetHeading(), g_look.TargetPitch(), g_look.Elapsed(),
                g_look.Bursts(), g_look.CountsPerDegreeH(), g_look.CountsPerDegreeP());
    }
}

const char* Status() {
    g_status = std::format("{{\"look\": {{\"state\": \"{}\", \"heading\": {:.2f}, \"pitch\": {:.2f}, \"target\": [{:.2f}, {:.2f}], "
                           "\"seconds\": {:.3f}, \"bursts\": {}, \"limit\": [{}, {}], \"countsPerDeg\": [{:.2f}, {:.2f}]}}}}",
                           g_look.StateName(), g_look.Heading(), g_look.Pitch(), g_look.TargetHeading(), g_look.TargetPitch(), g_look.Elapsed(),
                           g_look.Bursts(), g_look.LimitH() ? "true" : "false", g_look.LimitP() ? "true" : "false", g_look.CountsPerDegreeH(),
                           g_look.CountsPerDegreeP());
    return g_status.c_str();
}

// Test harness commands the plugin does not know (src/debug/test_harness.cpp hands them over).
bool HarnessCommand(const char* command, const char* arguments) {
    const std::string cmd = command ? command : "";
    std::istringstream ss(arguments ? arguments : "");
    if (cmd == "enable_cheat") {
        // the console command 'cheat' (cheat load_truck / export_truck for tools/truck_matrix), registered on the game's
        // own thread at the end of its next frame
        if (const RRHostApi* h = Host()) h->runOnGameThread(&EnableCheatOnGameThread, nullptr);
        return true;
    }
    if (cmd == "look_to") {
        // look_to <heading deg> <pitch deg> [tolerance deg]: the head aimed there (heading positive to the left, pitch up);
        // the status's dev.look tells when it is done (state done, limit or timeout)
        double heading = 0.0, pitch = 0.0, tol = 1.0;
        if (!(ss >> heading >> pitch)) {
            LogWarn("Harness: look_to needs a heading and a pitch");
            return true;
        }
        if (!(ss >> tol)) tol = 1.0;
        SetMotionPerRead(400);
        g_look.Start(heading, pitch, tol);
        LogInfo("Harness: look_to {:.1f} {:.1f} (tolerance {:.1f})", heading, pitch, tol);
        return true;
    }
    if (cmd == "look_stop") {
        g_look.Stop();
        SetMotionPerRead(40);
        return true;
    }
    if (cmd == "dev_tab") {
        // dev_tab glass|rain: the test window's tab (open it with 'panel open' and 'dev_window on')
        std::string tab;
        ss >> tab;
        SelectTestTab(tab == "rain" ? 1 : 0);
        return true;
    }
    if (cmd == "look") {
        // look <dx> <dy>: mouse motion in DirectInput counts (the interior camera: +dy looks down, -dy up)
        long dx = 0, dy = 0;
        ss >> dx >> dy;
        InjectMotion(dx, dy);
        LogInfo("Harness: look {} {}", dx, dy);
        return true;
    }
    if (cmd == "mouse_wheel") {
        // mouse_wheel <counts>: 120 a notch, positive away from the user
        long counts = 0;
        ss >> counts;
        InjectWheel(counts);
        LogInfo("Harness: mouse_wheel {}", counts);
        return true;
    }
    if (cmd == "vr_head") return VrHeadCommand(ss); // vr_head <yaw> <pitch> [roll] [dx dy dz cm] (vr_head.cpp)
    if (cmd == "mouse_button") {
        // mouse_button <0|1|2> <ms>: a button held down (2: the middle one, the interior camera's zoom)
        int b = 2;
        unsigned ms = 500;
        ss >> b >> ms;
        InjectButton(b, ms);
        LogInfo("Harness: mouse_button {} {} ms", b, ms);
        return true;
    }
    return false;
}

void Detach() {
    VrHeadRestore();
    StopModTrucks(); // their threads log through the host: ended first
    StopGameVehicles();
    g_host.store(nullptr);
}

const RRDevExtension kExtension = {
    kRRDevApiVersion,
    "Testes: vidro e chuva",
    "Tests: glass and rain",
    &DrawTruckWindow,
    &HarnessCommand,
    &MouseActive,
    &MouseState,
    &MouseData,
    &Detach,
    &Frame,
    &Status,
};

} // namespace

const RRHostApi* Host() { return g_host.load(); }

} // namespace rr::dev

extern "C" const RRDevExtension* RealisticRainDev_Attach(const RRHostApi* host) {
    if (!host || host->version != kRRDevApiVersion) return nullptr;
    rr::dev::g_host.store(host);
    {
        // the game the plugin runs in (its Documents folder, its game.log): the plugin's id, the executable's name as the fallback
        wchar_t exePath[MAX_PATH * 2];
        const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
        const std::string exe = std::filesystem::path(std::wstring(exePath, exeLen)).filename().string();
        rr::game::SetCurrent(rr::game::DetectGame(host->gameId ? host->gameId() : "", exe));
    }
    rr::dev::LogInfo("RealisticRainDev.dll attached ({}): truck test window, the game's 'cheat' command, mouse input for the test scripts",
                     rr::game::CurrentInfo().displayName);
    return &rr::dev::kExtension;
}

SCSAPI_RESULT scs_telemetry_init(const scs_u32_t, const scs_telemetry_init_params_t* const) { return SCS_RESULT_ok; }
SCSAPI_VOID scs_telemetry_shutdown(void) {}

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
