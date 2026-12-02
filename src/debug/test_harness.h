#pragma once
// File-based automation interface used by the in-game test scripts (tools/ingame_tests.ps1).
// Enabled with [Debug] TestHarness=true, or for one session by the file RealisticRainPlugin.harness next to the DLL while the
// developer DLL is attached (Plugin::harnessSwitch_). The plugin reads RealisticRainPlugin.commands (next to the DLL), executes each line
// and deletes the file; RealisticRainPlugin.status.json is rewritten twice per second. For 30 s after a command (a script
// at work) the file is looked for every frame and the status rewritten ten times a second and right after each batch:
// "harness.batches" counts the batches executed, so a script waits for its own instead of sleeping.
//
// Commands (one per line, '#' starts a comment):
//   panel open|close [page]           screenshot <name>             record <name> <seconds> <fps>
//   dev_window on|off                 (the developer DLL's window next to the open panel)
//   dump <name>                       capture_frames <n>            reset             dump_calib <name>
//   probe_depth <x> <y> [<x> <y> ...] (scene depth and game glass at back-buffer pixels, in the log)
//   probe_depth_dump <name> <draw> [<draw> ...]  (the game's depth after those transparent-pass draws and at depth-ready, raw)
//   trace_fov <frames>
//   burst <name> <frames> [every] [view]  (the picture of one frame in `every`, kept on the GPU and written as <name>_NNN.png
//                                     with <name>_times.txt when the last is taken: the game keeps its frame rate meanwhile;
//                                     "harness.burstLeft" counts down to 0)
//   shots <name> <view> [<view> ...]  (one screenshot per debug view, on consecutive frames: <name>_<view> in lower case,
//                                     None or plain: <name>; "harness.shotsDone" counts the finished series)
//   look_at_uv <pane> <fu> <fv> [tolerance]  a point of a measured pane, in fractions of its half size from its centre
//   look_at <windshield|left|right|roof|lower_left|lower_right|rear> [heading offset] [pitch offset] [tolerance]  (with the
//                                     developer DLL: the head aimed at that pane's centre, measured or assumed; dev.look)
//   ac on|off|toggle                  (the cabin's air conditioning; status.json "climate": ac, blower, intensity, humidity, fog[3];
//                                     the intensity by set Climate.AcIntensity=<0.25..1>)
//   fog <0..1>                        (the cabin's air that damp and the glass fogged to match, at once; the model runs on from there)
//   fog_hint                          (the fog's on-screen hint with the air conditioning's hotkey, now; it shows with the panel closed)
//   hud_path first_draw|auto          (the water before the HUD's first draw into the back buffer even where the game has a
//                                     separate final pass; status "injection" tells where it went in)
//   dry_now                           (the glass taken as never wet: dry glass comes to rest after 3 s; status "dryIdle", "gameDraws",
//                                     "hookCalls", "hookMs", "hookClockMs", "glassReplayMs", "glassDrawsSkipped")
//   calibrate_now                     (the glass measured as soon as the view is steady; "calib.views" counts read-backs)
//   with RealisticRainDev.dll (developer machines only): enable_cheat, look <dx> <dy>, look_to <heading> <pitch> [tol],
//   look_stop, mouse_wheel <counts>, mouse_button <0|1|2> <ms>, dev_tab glass|rain (the test window's tab)
//   highlight <pass> <first> <count> | off   (repaint draws of a pass in solid colours, to identify geometry)
//   set <Section>.<Key>=<value>       save                          console <command line>
//   override speed <km/h> | lateral <m/s2> | longitudinal <m/s2> | wind <m/s> <from deg> | rain <0..1>
//            | cover <0..1> | wipers <0..4> | interior <0|1> | clear
//            | cabinwear <0..1> (the cabin's wear the blades feel, src/simulation/blade_wear.h) | cabinwear_game (the game's again)
//            | vehicle <car|van|bus|truck> [km/h] [m ahead] [m across, negative left] (one coming the other way: its spray)
//            | sheet <u0> <v0> <u1> <v1> <mm> [ellipse|rect] [once|rate] (water laid into the windshield's sheet; glass metres)
//   "override clear" also clears the vehicles coming the other way, their spray and the water sheet of every pane.

#include <d3d11.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rr {

class Plugin;
class RainSystem;

class TestHarness {
public:
    void Configure(const std::filesystem::path& directory);
    void Poll(double dt, Plugin& plugin, RainSystem* rain, ID3D11Texture2D* backBuffer);

private:
    void Execute(const std::string& line, Plugin& plugin, RainSystem* rain, ID3D11Texture2D* backBuffer);
    void WriteStatus(Plugin& plugin);
    void RunShots(Plugin& plugin, RainSystem* rain, ID3D11Texture2D* backBuffer);

    std::filesystem::path commandFile_, statusFile_, captureDir_;
    double pollTimer_ = 0.0, statusTimer_ = 0.0;
    double activeFor_ = 0.0;     // s left of fast polling after the last command
    // s left of the part timings (SimOverrides::partTimings, the status's gpuPassMs/gpuSimPassMs) after the last command, and over the
    // session's first 10 min: a test session keeps them on; a drive of the player's own with the harness on runs as a player's after that
    double timedFor_ = 600.0;
    std::uint64_t batches_ = 0;  // command batches executed
    // The shots series: one debug view per entry, captured two frames after it was set (the composite of the next frame
    // draws it; the screenshot is taken at the end of the frame, after the UI).
    struct Shot {
        int view = 0;
        std::filesystem::path file;
    };
    std::vector<Shot> shots_;
    int shotWait_ = 0;
    int shotsRestoreView_ = 0;
    bool shotsRestoreMode_ = false;
    std::uint64_t shotsDone_ = 0;
    int burstLeft_ = 0; // pictures a running burst still has to take (RainSystem::StartBurst)
    bool burstViewSet_ = false; // the burst runs under a debug view of its own: put back when it ends
    struct Recording {
        std::string name;
        double interval = 0.0, remaining = 0.0, timer = 0.0;
        int index = 0;
    } rec_, dumps_; // screenshots; drop dumps (the drops and the blades of one frame each)
};

} // namespace rr
