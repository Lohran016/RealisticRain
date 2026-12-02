#pragma once
// The interface between RealisticRainPlugin.dll (the player's plugin) and RealisticRainDev.dll, an optional DLL kept on
// the developer's machine only (never in a release). Without it the plugin has none of these tools; with it in the same
// plugins folder, the plugin attaches it at start (RealisticRainDev_Attach) and offers what it adds:
//  - the test window (panel, DIAGNOSTICS > Tests), in two tabs: Glass (where the glass is: every truck of the game a click
//    away, the glass debug views, a report) and Rain (the water itself: its debug views, the rain, the speed and the cabin's
//    damage the blades feel, set for a test);
//  - the game's console command 'cheat' registered (its truck switch);
//  - mouse motion, wheel and buttons given to the game's DirectInput reads (head pitch and zoom for the test scripts);
//  - the test harness commands that drive those (enable_cheat, look, look_to, look_stop, mouse_wheel, mouse_button).
// Plain C types only: the two DLLs are built from the same tree but each has its own C++ runtime state.

#include <cstddef>
#include <cstdint>

extern "C" {

// 2 (2026-11-05): the head's orientation for the plugin's tools, a call every frame and a status for the harness (look_to).
// 3 (2026-11-05): the rain tests - the rain's state and the overrides they set (the cabin's wear the blades feel among them).
// 4 (2026-11-05): vehicles coming the other way - a test's vehicle, the traffic and the water sheet in the rain's state.
// 5 (2026-11-09): the game the plugin runs in (RRHostApi::gameId), for the game's own Documents folder, log and archives.
// 6 (2026-11-12): VR - the headset's pose turned and moved for a test (RRHostApi::setVrHeadOffset; the harness's vr_head).
// 7 (2026-11-15): the plugin without the engine's memory for a test drive (kRROverrideEngineMemory) and where the windshield's
//    rectangle comes from (RRRainState::windshieldSource).
constexpr std::uint32_t kRRDevApiVersion = 7;

// The rain as the plugin simulates it, for the window's rain tests (RRHostApi::rainState). An override that is not set reads -1.
struct RRRainState {
    float rain;              // rain on the glass now (0..1, after the cover and the transition)
    float rainMmH;
    float cover;             // 0 open sky .. 1 covered
    float speedKmh;          // the truck's own speed
    char wipers[32];         // the wipers' state as the panel shows it ("off", "slow", ...)
    float cabinWearGame;     // the cabin's wear the game reports (truck.wear.cabin, 0 new or repaired .. 1)
    // What the blades feel from the wear in use (src/simulation/blade_wear.h).
    float bladeDamage, streakWear, filmUm, filmWetUm, tipMissMm, chatter, pits;
    // The overrides (RRHostApi::setOverride), -1 where the game's value is used.
    float overrideCabinWear, overrideRain, overrideSpeedKmh;
    // Vehicles coming the other way (src/simulation/traffic_tracker.h): the water on the road (mm), what the depth shows (tracks,
    // those coming the other way), passes since the start, the last one ("truck 80 km/h left", empty before any) and how long ago
    // (s), and the water the spray lays on the windshield now (um/s).
    float roadWaterMm;
    int trafficTracks, trafficOncoming, trafficPasses;
    char lastPass[48];
    float lastPassAgo, sheetFlux;
    // Version 7. Whether the engine's own glass objects are read from the game's memory (-1: the plugin's default - read where
    // its reader knows the game; 0: not read, as in a game version it does not know; 1: read), and where the windshield's
    // rectangle comes from now (0: measured on its glass view by view; 1: the engine's pane; 2: the pane the game's own raindrop
    // draws place).
    float overrideEngineMemory;
    int windshieldSource;
};

// What RRHostApi::setOverride changes; a negative value hands it back to the game.
// kRROverrideEngineMemory (version 7): 0 - the engine's glass objects are not read and the vehicle starts over that way (its panes
// from the game's raindrop draws, its windows measured, its wipers by the draws' lanes); negative - the plugin's default again.
enum RROverride : int { kRROverrideCabinWear = 0, kRROverrideRain = 1, kRROverrideSpeedKmh = 2, kRROverrideEngineMemory = 3 };

// What the plugin offers the developer DLL. Every function runs on the thread noted; none may be kept past Detach.
struct RRHostApi {
    std::uint32_t version;
    // Logging into RealisticRainPlugin.log (level 0 debug, 1 info, 2 warning, 3 error). Any thread.
    void (*log)(int level, const char* text);
    // Dear ImGui of the plugin's overlay, shared for drawing in the panel (render thread): its context and allocator.
    void* imguiContext;
    void* (*imguiAlloc)(std::size_t size, void* user);
    void (*imguiFree)(void* ptr, void* user);
    void* imguiAllocUser;
    void (*pushUiFont)(float size); // the panel's UI font at this size (logical pixels); pop with popUiFont
    void (*popUiFont)();
    bool (*portuguese)();           // the panel's language
    // The game (any thread): a console command line queued for the game thread, a function run on the game thread at the
    // end of the next telemetry frame (before the queued console commands), the truck model id ("vehicle.daf.xf_euro6"),
    // and whether TruckersMP is loaded (multiplayer: nothing may be sent to the game).
    void (*queueConsole)(const char* line);
    void (*runOnGameThread)(void (*fn)(void* user), void* user);
    const char* (*truckId)();
    bool (*multiplayer)();
    // The plugin's debug views (render thread): how many, each one's name as the panel shows it, the one shown (0: none),
    // and showing one (debug mode is switched on for any but 0; the choice is saved like the panel's).
    int (*debugViewCount)();
    const char* (*debugViewName)(int index);
    int (*debugView)();
    void (*setDebugView)(int index);
    // A report (render thread): the game's picture without the panel and a text file with the state, saved at the next frame
    // in RealisticRainCaptures\relatos; the last one's picture path (UTF-8, empty before any).
    void (*requestReport)();
    const char* (*lastReport)();
    // The head as the game last reported it (render thread): its turn from straight ahead in degrees, positive to the left
    // (-180..180], and its pitch in degrees, positive up.
    bool (*headOrientation)(double* headingDeg, double* pitchDeg);
    // The rain tests (render thread): the rain's state now (false while the simulation does not run), and an override of
    // the simulation's inputs as the test harness's 'override' sets them (RROverride; negative: the game's value again).
    bool (*rainState)(RRRainState* out);
    void (*setOverride)(int which, double value);
    // A vehicle coming the other way for a test (render thread): its kind (0 car, 1 van, 2 bus, 3 truck), speed, how far ahead
    // of the windshield it starts (m) and how far across it passes (m, negative: on the left).
    void (*testVehicle)(int kind, double speedKmh, double ahead, double lateral);
    // The game the plugin runs in (any thread): its SDK id, "eut2" or "ats" (empty when the plugin does not know it). Version 5.
    const char* (*gameId)();
    // VR on OpenVR (any thread): the headset's pose the game and the plugin take turned (yaw left, pitch up, roll; degrees, the head's
    // own axes) and moved (x right, y up, z back; metres) - SteamVR's null headset never moves; all zeros: as it is. Returns false
    // where the game is not in VR on OpenVR. Version 6.
    bool (*setVrHeadOffset)(const double offset[6]);
};

// What the developer DLL adds. Every pointer may be null.
struct RRDevExtension {
    std::uint32_t version;
    const char* windowButtonPt; // the panel's button that opens its window (DIAGNOSTICS > Tests)
    const char* windowButtonEn;
    // Its window, drawn while the panel is open and the window is toggled on (render thread, inside the plugin's ImGui
    // frame); *open becomes false when it is closed.
    void (*drawWindow)(bool* open);
    // A test harness command the plugin does not know (render thread): true when handled.
    bool (*harnessCommand)(const char* command, const char* arguments);
    // The game's DirectInput mouse reads while the game has the input (any thread that reads it): whether anything is to
    // be given now, a DIMOUSESTATE/DIMOUSESTATE2 to add to, and buffered records to append to (returns the new count).
    bool (*mouseActive)();
    void (*mouseState)(void* state, unsigned size);
    unsigned (*mouseData)(void* records, unsigned recordSize, unsigned count, unsigned capacity);
    // The plugin is shutting down: nothing of the host may be used afterwards.
    void (*detach)();
    // Once a frame on the render thread, after the plugin's own work (dt in seconds): the head aiming of look_to runs here.
    void (*frame)(double dt);
    // A JSON object for the test harness's status file (render thread), or null.
    const char* (*status)();
};

// Exported by RealisticRainDev.dll. Returns its extension, or null when it cannot work with this host (version).
using RRDevAttachFn = const RRDevExtension* (*)(const RRHostApi* host);
}
