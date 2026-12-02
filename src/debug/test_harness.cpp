#include "debug/test_harness.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <vector>

#include "config/ini.h"
#include "core/plugin.h"
#include "graphics/rain_system.h"
#include "core/dev_extension.h"
#include "ui/panel.h"
#include "utils/log.h"

namespace rr {

void TestHarness::Configure(const std::filesystem::path& dir) {
    commandFile_ = dir / L"RealisticRainPlugin.commands";
    statusFile_ = dir / L"RealisticRainPlugin.status.json";
    captureDir_ = dir / L"RealisticRainCaptures";
}

void TestHarness::Poll(double dt, Plugin& plugin, RainSystem* rain, ID3D11Texture2D* bb) {
    // (the status's gpuPassMs and gpuSimPassMs: timed while a test session runs - SimOverrides::partTimings, timedFor_; `override clear`
    // resets it, set again here)
    timedFor_ = std::max(0.0, timedFor_ - dt);
    if (rain) rain->Overrides().partTimings = timedFor_ > 0.0;
    // Running recording: one screenshot every `interval` seconds.
    if (rec_.remaining > 0.0 && rain && bb) {
        rec_.timer -= dt;
        rec_.remaining -= dt;
        if (rec_.timer <= 0.0) {
            rec_.timer += rec_.interval;
            rain->SaveScreenshot(bb, captureDir_ / std::format("{}_{:04}.png", rec_.name, rec_.index++));
        }
        if (rec_.remaining <= 0.0) LogInfo("Recording '{}' finished: {} frames", rec_.name, rec_.index);
    }
    // Running drop-dump series: the drops (and the blades) of one frame every `interval` seconds.
    if (dumps_.remaining > 0.0 && rain) {
        dumps_.timer -= dt;
        dumps_.remaining -= dt;
        if (dumps_.timer <= 0.0) {
            dumps_.timer += dumps_.interval;
            std::error_code ec;
            std::filesystem::create_directories(captureDir_, ec);
            rain->DumpDrops(captureDir_ / std::format("{}_t{:04}_drops.csv", dumps_.name, dumps_.index++));
        }
        if (dumps_.remaining <= 0.0) LogInfo("Drop dumps '{}' finished: {} frames", dumps_.name, dumps_.index);
    }
    RunShots(plugin, rain, bb);
    if (rain) {
        rain->BurstFrame(bb);
        const int left = rain->BurstLeft();
        if (burstLeft_ > 0 && left == 0 && burstViewSet_) {
            plugin.ShowDebugView(static_cast<DebugView>(shotsRestoreView_), shotsRestoreMode_);
            burstViewSet_ = false;
        }
        burstLeft_ = left;
    }
    activeFor_ = std::max(0.0, activeFor_ - dt);
    statusTimer_ += dt;
    if (statusTimer_ >= (activeFor_ > 0.0 ? 0.1 : 0.5)) {
        statusTimer_ = 0.0;
        WriteStatus(plugin);
    }
    pollTimer_ += dt;
    if (pollTimer_ < (activeFor_ > 0.0 ? 0.0 : 0.25)) return;
    pollTimer_ = 0.0;
    std::error_code ec;
    if (!std::filesystem::exists(commandFile_, ec)) return;
    std::ifstream in(commandFile_, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    // A file caught while a script writes it (created, not yet filled: polled every frame, s126 lost 3 of 360 commands that
    // way) is left for a later frame - unless it stays empty or unfinished for a second.
    if (text.empty() || text.back() != '\n') {
        const auto written = std::filesystem::last_write_time(commandFile_, ec);
        if (!ec && std::filesystem::file_time_type::clock::now() - written < std::chrono::seconds(1)) return;
    }
    std::filesystem::remove(commandFile_, ec);
    std::vector<std::string> lines;
    {
        std::istringstream ls(text);
        for (std::string line; std::getline(ls, line);) lines.push_back(line);
    }
    for (const auto& l : lines) {
        const std::string trimmed(Trim(l));
        if (trimmed.empty() || trimmed[0] == '#') continue;
        LogInfo("Harness: {}", trimmed);
        Execute(trimmed, plugin, rain, bb);
    }
    ++batches_;
    activeFor_ = 30.0;
    timedFor_ = 600.0;
    statusTimer_ = 0.0;
    WriteStatus(plugin); // the script waiting for this batch sees it at once
}

namespace {

// A debug view by its name (the Debug.View names, any case; plain or none: no view), or -1.
int DebugViewByName(const std::string& name) {
    auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string n = lower(name);
    if (n == "plain") return 0;
    for (int i = 0; i <= static_cast<int>(DebugView::Water); ++i)
        if (lower(ToString(static_cast<DebugView>(i))) == n) return i;
    return -1;
}

// A pane slot by its harness name, or -1.
int PaneByName(const std::string& name) {
    static const char* const kNames[] = {"windshield", "left", "right", "roof", "lower_left", "lower_right", "rear", "left_sleeper", "right_sleeper"};
    for (int i = 0; i < static_cast<int>(std::size(kNames)); ++i)
        if (name == kNames[i]) return i;
    return -1;
}

} // namespace

void TestHarness::RunShots(Plugin& plugin, RainSystem* rain, ID3D11Texture2D* bb) {
    if (shots_.empty() || !rain || !bb) return;
    if (--shotWait_ > 0) return;
    const Shot shot = shots_.front();
    shots_.erase(shots_.begin());
    if (!rain->SaveScreenshot(bb, shot.file)) LogWarn("Harness shots: {} FAILED", shot.file.string());
    if (!shots_.empty()) {
        const int v = shots_.front().view;
        plugin.ShowDebugView(static_cast<DebugView>(v), v != 0 || shotsRestoreMode_);
        shotWait_ = 2;
    } else {
        plugin.ShowDebugView(static_cast<DebugView>(shotsRestoreView_), shotsRestoreMode_);
        ++shotsDone_;
        statusTimer_ = 1.0; // written this frame
    }
}

void TestHarness::Execute(const std::string& line, Plugin& plugin, RainSystem* rain, ID3D11Texture2D* bb) {
    std::istringstream ss(line);
    std::string cmd;
    ss >> cmd;
    auto rest = [&] {
        std::string r;
        std::getline(ss, r);
        return std::string(Trim(r));
    };
    if (cmd == "panel") {
        // panel open|close [page]: page as PanelPageId ("diagnostics") or its number
        std::string v, page;
        ss >> v >> page;
        plugin.SetPanelOpen(v == "open");
        if (!page.empty())
            for (int i = 0; i < ui::PanelPageCount(); ++i)
                if (page == ui::PanelPageId(i) || page == std::to_string(i)) ui::SetPanelPage(i);
    } else if (cmd == "dev_window") {
        // dev_window on|off: the developer DLL's window next to the open panel (nothing without RealisticRainDev.dll)
        std::string v;
        ss >> v;
        ui::ShowDevWindow(v == "on");
    } else if (cmd == "screenshot" && rain) {
        const auto file = captureDir_ / (rest() + ".png");
        LogInfo("Harness screenshot {} -> {}", file.string(), rain->SaveScreenshot(bb, file) ? "ok" : "FAILED");
    } else if (cmd == "burst" && rain) {
        // burst <name> <frames> [every] [view]: the picture of one frame in `every` (under a debug view, when one is named), written
        // when the last is taken
        std::string name, view;
        int frames = 0, every = 1;
        ss >> name >> frames >> every >> view;
        if (name.empty() || frames < 1 || !rain->StartBurst(captureDir_ / name, frames, every)) {
            LogWarn("Harness: burst needs a name and a frame count (or one is running)");
        } else {
            burstLeft_ = rain->BurstLeft();
            const int v = view.empty() ? -1 : DebugViewByName(view);
            if (v > 0 && shots_.empty()) {
                const Config& c = plugin.MutableConfig();
                shotsRestoreView_ = static_cast<int>(c.debugView);
                shotsRestoreMode_ = c.debugMode;
                plugin.ShowDebugView(static_cast<DebugView>(v), true);
                burstViewSet_ = true;
            }
        }
    } else if (cmd == "shots" && rain) {
        std::string name;
        ss >> name;
        std::vector<int> views;
        for (std::string v; ss >> v;) {
            const int idx = DebugViewByName(v);
            if (idx < 0) LogWarn("Harness shots: unknown view '{}'", v);
            else views.push_back(idx);
        }
        if (name.empty() || views.empty()) {
            LogWarn("Harness: shots needs a name and at least one view");
            return;
        }
        if (shots_.empty()) {
            const Config& c = plugin.MutableConfig();
            shotsRestoreView_ = static_cast<int>(c.debugView);
            shotsRestoreMode_ = c.debugMode;
        }
        std::error_code ec;
        std::filesystem::create_directories(captureDir_, ec);
        for (int v : views) {
            std::string file = name;
            if (v != 0) {
                std::string suffix = ToString(static_cast<DebugView>(v));
                for (char& ch : suffix) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                file += "_" + suffix;
            }
            shots_.push_back({v, captureDir_ / (file + ".png")});
        }
        const int first = shots_.front().view;
        plugin.ShowDebugView(static_cast<DebugView>(first), first != 0 || shotsRestoreMode_);
        shotWait_ = 2;
    } else if (cmd == "look_at" && rain) {
        std::string pane;
        ss >> pane;
        double extra[3] = {0.0, 0.0, 1.0}; // heading offset, pitch offset, tolerance
        for (double& e : extra) {
            std::string tok;
            if (!(ss >> tok)) break;
            try {
                e = std::stod(tok);
            } catch (...) {
            }
        }
        const int slot = PaneByName(pane);
        double heading = 0.0, pitch = 0.0;
        bool measured = false;
        const RRDevExtension* dev = DevExtension();
        if (slot < 0 || !rain->AimAtPane(slot, plugin.LastTelemetry().headPosition, heading, pitch, measured)) {
            LogWarn("Harness look_at: no aim at '{}'", pane);
        } else if (!dev || !dev->harnessCommand) {
            LogWarn("Harness look_at: needs RealisticRainDev.dll");
        } else {
            LogInfo("Harness look_at {}: {} centre at heading {:.1f} pitch {:.1f}", pane, measured ? "its measured" : "an assumed", heading, pitch);
            dev->harnessCommand("look_to", std::format("{:.2f} {:.2f} {:.2f}", heading + extra[0], pitch + extra[1], extra[2]).c_str());
        }
    } else if (cmd == "look_at_uv" && rain) {
        // look_at_uv <pane> <fu> <fv> [tolerance]: a point of a measured pane, in fractions of its half size from its centre
        // (-1 0: the middle of its left edge; 0 0.8: near its top). The same on every truck, where degrees are not.
        std::string pane;
        double fu = 0.0, fv = 0.0, tol = 1.0;
        ss >> pane >> fu >> fv >> tol;
        const int slot = PaneByName(pane);
        double heading = 0.0, pitch = 0.0;
        bool measured = false;
        const RRDevExtension* dev = DevExtension();
        if (slot < 0 || !rain->AimAtPane(slot, plugin.LastTelemetry().headPosition, heading, pitch, measured, fu, fv)) {
            LogWarn("Harness look_at_uv: no aim at '{}'", pane);
        } else if (!dev || !dev->harnessCommand) {
            LogWarn("Harness look_at_uv: needs RealisticRainDev.dll");
        } else {
            LogInfo("Harness look_at_uv {} ({:+.2f}, {:+.2f}): {} at heading {:.1f} pitch {:.1f}", pane, fu, fv,
                    measured ? "its measured pane" : "an assumed centre (the fractions need the pane measured)", heading, pitch);
            dev->harnessCommand("look_to", std::format("{:.2f} {:.2f} {:.2f}", heading, pitch, tol > 0.0 ? tol : 1.0).c_str());
        }
    } else if (cmd == "calibrate_now" && rain) {
        rain->CalibrateSoon();
    } else if (cmd == "label") {
        // label <text>: the words drawn large at the top of the screen with the panel closed - which behaviour this step of a test
        // shows, for the user watching it (Plugin::SetTestLabel); `label` alone takes them away
        plugin.SetTestLabel(rest());
        LogInfo("Harness: label '{}'", plugin.TestLabel());
    } else if (cmd == "weather") {
        // weather rain|storm|clear|cloudy|auto: the preset's request to the game and the check of its rain (status.json
        // "weatherRequest"), as the panel's weather tiles make it - without changing or saving the settings
        std::string v;
        ss >> v;
        const WeatherPreset preset = v == "rain" ? WeatherPreset::Rain
                                     : (v == "storm" ? WeatherPreset::Storm
                                                     : (v == "clear" ? WeatherPreset::Clear : (v == "cloudy" ? WeatherPreset::Cloudy : WeatherPreset::Auto)));
        plugin.TakeWeatherByHand(ToString(preset)); // (above the rain schedule, until its next change)
        const bool sent = plugin.RequestGameWeather(preset);
        LogInfo("Harness weather {}: {}", ToString(preset), sent ? "asked of the game" : "not sent (multiplayer)");
    } else if (cmd == "game_rain") {
        // game_rain <0..1>|off: the game's own rain held at a value instead of the manual intensity (GameMemory::
        // HoldBadWeatherRain; status.json "gameRainHold", "gameRainProfiles", "gameRainOwn")
        const std::string v = rest();
        const float x = v == "off" || v.empty() ? -1.0f : static_cast<float>(std::atof(v.c_str()));
        plugin.HoldGameRain(x);
        LogInfo("Harness game_rain: {}", x < 0.0f ? std::string("released") : std::format("held at {:.2f}", x));
    } else if (cmd == "schedule") {
        // The rain schedule (Plugin::StepSchedule; status.json "schedule"). A schedule of the test's own, never saved: the first
        // command that changes it starts from the one in use. schedule on|off | add <slot words> (sim::ParseSlotSpec) | clear |
        // user (the player's again) | file <path> | clock game|pc | outside dry|game | seed <n> | speed <x> (the schedule's clock x
        // times the game's) | pcclock <yyyy-mm-dd hh:mm>|off (a fake PC time) | eval <day> <hh:mm> | next | resume
        std::string v;
        ss >> v;
        const std::string arg = rest();
        sim::RainSchedule t = plugin.ScheduleInUse();
        bool changed = true;
        if (v == "on" || v == "off") {
            t.enabled = v == "on";
        } else if (v == "add") {
            std::string err;
            const auto slot = sim::ParseSlotSpec(arg, &err);
            if (slot) t.slots.push_back(*slot);
            else LogWarn("Harness schedule add: {}", err);
            changed = slot.has_value();
        } else if (v == "clear") {
            t.slots.clear();
        } else if (v == "clock") {
            t.clock = arg == "pc" ? sim::ScheduleClock::Pc : sim::ScheduleClock::Game;
        } else if (v == "outside") {
            t.outside = arg == "game" ? sim::OutsideSlots::Game : sim::OutsideSlots::Dry;
        } else if (v == "seed") {
            t.seed = static_cast<std::uint32_t>(std::strtoul(arg.c_str(), nullptr, 10));
        } else if (v == "file") {
            std::ifstream in(arg, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const sim::ScheduleParse p = sim::ParseSchedule(text);
            for (const auto& w : p.warnings) LogWarn("Harness schedule file: {}", w);
            t = p.schedule;
            changed = !text.empty();
            if (!changed) LogWarn("Harness schedule file: {} not read", arg);
        } else {
            changed = false;
            if (v == "user") {
                plugin.SetScheduleTest(std::nullopt);
            } else if (v == "speed") {
                plugin.SetScheduleSpeed(std::atof(arg.c_str()));
            } else if (v == "pcclock") {
                int y = 0, mo = 0, d = 0, h = 0, mi = 0;
                if (arg == "off") plugin.SetScheduleFakePcClock(std::nullopt);
                else if (std::sscanf(arg.c_str(), "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) == 5)
                    plugin.SetScheduleFakePcClock(sim::PcClockMinutes(y, mo, d, h, mi, 0, 0));
                else LogWarn("Harness schedule pcclock: expected yyyy-mm-dd hh:mm or off");
            } else if (v == "eval") {
                std::istringstream a(arg);
                long long day = 0;
                std::string hhmm;
                a >> day >> hhmm;
                const double m = static_cast<double>(day) * sim::kDayMinutes + sim::ParseClockTime(hhmm).value_or(0);
                const sim::ScheduleState st = sim::Evaluate(t, m);
                LogInfo("Harness schedule eval {}: {}, rain {:.3f}, sky {}, slot {}", sim::MomentText(m), sim::PhaseName(st.phase), st.intensity,
                        st.badWeather ? "closed" : "open", st.slot + 1);
            } else if (v == "next") {
                const auto any = plugin.ScheduleNext(false), sure = plugin.ScheduleNext(true);
                auto text = [](const std::optional<sim::UpcomingRain>& u) {
                    return u ? std::format("slot {} {} between {} and {} (draw {}, {}, chance {} %)", u->slot + 1, sim::KindName(u->kind),
                                           sim::MomentText(u->earliest), sim::MomentText(u->latest), sim::MomentText(u->start),
                                           u->happens ? "comes" : "does not come", u->chance)
                             : std::string("none");
                };
                LogInfo("Harness schedule next: {}; the next that comes: {}", text(any), text(sure));
            } else if (v == "resume") {
                plugin.ResumeSchedule();
            } else {
                LogWarn("Harness: schedule needs on|off|add|clear|user|file|clock|outside|seed|speed|pcclock|eval|next|resume");
            }
        }
        if (changed) plugin.SetScheduleTest(t);
        const sim::RainSchedule& now = plugin.ScheduleInUse();
        LogInfo("Harness schedule {}: {} ({} slots, {} clock, outside {})", v, now.enabled ? "on" : "off", now.slots.size(),
                now.clock == sim::ScheduleClock::Pc ? "the PC's" : "the game's", now.outside == sim::OutsideSlots::Dry ? "dry" : "the game's");
    } else if (cmd == "ac") {
        // ac on|off|toggle: the cabin's air conditioning (status.json "climate")
        std::string v;
        ss >> v;
        if (v == "on" || v == "off") plugin.SetAirConditioning(v == "on", "test harness");
        else if (v == "toggle") plugin.SetAirConditioning(!plugin.AirConditioning(), "test harness");
        else LogWarn("Harness: ac needs on, off or toggle");
    } else if (cmd == "hud_path") {
        // hud_path first_draw|final|auto: where the water goes in ahead of the game's HUD (Plugin::SetHudPathMode; final: the separate
        // final pass whenever there is one, a temporal upscaler or not - as before 2026-11-17)
        const std::string v = rest();
        const int mode = v == "first_draw" ? 1 : (v == "final" ? 2 : 0);
        plugin.SetHudPathMode(mode);
        LogInfo("Harness hud_path: {}", mode == 1 ? "before the HUD's first draw into the back buffer"
                                                  : (mode == 2 ? "the separate final pass whenever there is one" : "automatic"));
    } else if ((cmd == "drop_camera" || cmd == "proj_scan") && rain) {
        // drop_camera on|off: the cabin's projection from the game's raindrop draw while the scan has none (robustness item 3B);
        // proj_scan off|on: the scan's projection treated as missing (tests); status.json "projectionSource"
        const std::string v = rest();
        if (cmd == "drop_camera") rain->SetDropCamera(v == "on");
        else rain->ForceProjectionScanOff(v == "off");
    } else if (cmd == "fov_judge" && rain) {
        // fov_judge on|off: the scan's field of view judged by the game's raindrop draw (on by default; off: the old behaviour, for
        // tests); status.json "fovJudge"
        rain->SetFovJudge(rest() != "off");
    } else if (cmd == "fov_judge_tol" && rain) {
        // fov_judge_tol <share>: the field of view check's tolerance (tests; 0.01 by default)
        rain->SetFovJudgeTolerance(std::atof(rest().c_str()));
    } else if (cmd == "drop_anchor" || cmd == "depth_wrong") {
        // drop_anchor on|off: the scene depth told by the game's raindrop draw (robustness item 3); depth_wrong on|off: the
        // structural choice denied that depth, as on a PC where it takes another (tests); status.json "dropAnchor"
        const bool on = rest() == "on";
        if (cmd == "drop_anchor") plugin.SetDropAnchor(on);
        else plugin.ForceDepthWrong(on);
        LogInfo("Harness {}: {}", cmd, on ? "on" : "off");
    } else if (cmd == "dry_now" && rain) {
        rain->AssumeDry(); // dry glass comes to rest after 3 s (status "dryIdle")
        LogInfo("Harness dry_now: the glass taken as never wet");
    } else if (cmd == "fog_hint") {
        plugin.ShowFogHint(); // the fog's on-screen hint, now (it shows while the panel is closed)
    } else if (cmd == "fog" && rain) {
        // fog <0..1>: the cabin's air that damp and the glass fogged as it would be after a long while, at once
        double damp = 1.0;
        ss >> damp;
        rain->FogUp(std::clamp(damp, 0.0, 1.0));
        LogInfo("Harness fog {:.2f}: the cabin's air set that damp, the glass fogged to match", std::clamp(damp, 0.0, 1.0));
    } else if (cmd == "record") {
        double seconds = 5.0, fps = 10.0;
        ss >> rec_.name >> seconds >> fps;
        rec_.interval = 1.0 / std::max(0.5, fps);
        rec_.remaining = seconds;
        rec_.timer = 0.0;
        rec_.index = 0;
    } else if (cmd == "nomemory" && rain) {
        // nomemory on|off: the test window's "without the game's memory" switch (dev_extension.cpp, kRROverrideEngineMemory) without
        // the window - the vehicle starts over with or without the engine's objects read, its stores and its label with it
        std::string which;
        ss >> which;
        SetDevOverride(kRROverrideEngineMemory, which == "on" ? 0.0 : -1.0);
    } else if (cmd == "wrongdevice") {
        // wrongdevice on|off: the hooks follow a context of another device, as on the installations of the players' "no water"
        // logs (Plugin::TestFollowWrongDevice) - the game's context must be told by its raindrop shader, the fault said on the screen
        std::string which;
        ss >> which;
        plugin.TestFollowWrongDevice(which == "on");
    } else if (cmd == "stats_reset" && rain) {
        rain->ResetTestCounters();
    } else if (cmd == "wiper_store" && rain) {
        // wiper_store test|user: the arms measured during tests go to their own store
        std::string which;
        ss >> which;
        rain->UseTestWiperStore(which == "test");
    } else if (cmd == "truck_reset" && rain) {
        rain->ForceTruckReset();
    } else if (cmd == "dumps") {
        // dumps <name> <seconds> <per second>: drop dumps over time (tools: scratchpad wiper_leak.py)
        double seconds = 2.0, fps = 10.0;
        ss >> dumps_.name >> seconds >> fps;
        dumps_.interval = 1.0 / std::max(0.5, fps);
        dumps_.remaining = seconds;
        dumps_.timer = 0.0;
        dumps_.index = 0;
    } else if (cmd == "dump" && rain) {
        const auto file = captureDir_ / (rest() + ".csv");
        std::error_code ec;
        std::filesystem::create_directories(captureDir_, ec);
        LogInfo("Harness drop dump {} -> {}", file.string(), rain->DumpDrops(file) ? "ok" : "FAILED");
    } else if (cmd == "highlight" && rain) {
        // highlight <pass> <first draw> <count> | highlight off
        std::string a;
        ss >> a;
        int first = 0, count = 8;
        if (a == "off") rain->SetDrawHighlight(-1, 0, 0);
        else if (ss >> first >> count) rain->SetDrawHighlight(std::stoi(a), first, count);
    } else if (cmd == "probe_rain") {
        // probe_rain <frames>: logs the constants of the game's own rain passes (window frames, wiper blades)
        int frames = 300;
        ss >> frames;
        plugin.SetRainProbe(frames);
    } else if (cmd == "skip") {
        // skip <pass> <first draw> <count> | skip off: the game's draws left out (frame-capture numbering)
        std::string a;
        ss >> a;
        int first = 0, count = 1;
        if (a == "off") plugin.SetDrawSkip(-1, 0, 0);
        else if (ss >> first >> count) plugin.SetDrawSkip(std::stoi(a), first, count);
    } else if (cmd == "dump_constants" && rain) {
        rain->RequestConstantsDump();
        LogInfo("Harness: the next scanned frame's constant uploads will be saved");
    } else if (cmd == "trace_blades" && rain) {
        // trace_blades <name> <frames>: the windshield's blades in the engine's memory at each Present and in each frame's raindrop draw
        std::string name;
        int frames = 600;
        ss >> name >> frames;
        LogInfo("Harness blade trace {} ({} frames) -> {}", name, frames, rain->TraceBlades(captureDir_ / (name + ".csv"), frames) ? "recording" : "FAILED");
    } else if (cmd == "cabin_reset" && rain) {
        rain->ForgetCabinMeshes(); // the interior model's meshes told again (override cabinrule picks the rule)
    } else if (cmd == "dump_glass" && rain) {
        // dump_glass <name> [all]: the next frame's cabin draws (constants; the glass's geometry) and the engine's glass panes,
        // raw, in the capture folder (`all`: every draw's constants, not only the cabin's)
        std::string name, what;
        ss >> name >> what;
        rain->RequestGlassProbe(captureDir_, name.empty() ? "glass" : name, what == "all");
        LogInfo("Harness: the next frame's cabin draws will be saved as '{}'", name.empty() ? "glass" : name);
    } else if (cmd == "probe_depth" && rain) {
        // probe_depth <x> <y> [<x> <y> ...]: the scene depth and game glass at these back-buffer pixels, logged
        std::vector<std::pair<int, int>> pixels;
        int x = 0, y = 0;
        while (ss >> x >> y) pixels.emplace_back(x, y);
        rain->ProbeDepth(std::move(pixels));
    } else if (cmd == "trace_fov" && rain) {
        // trace_fov <frames>: the field of view the water is drawn with, frame by frame, in the log
        int frames = 120;
        ss >> frames;
        rain->TraceFov(frames);
    } else if (cmd == "probe_depth_dump" && rain) {
        // probe_depth_dump <name> <draw> [<draw> ...]: the game's depth after those draws of the transparent pass and at the
        // depth-ready event, raw, in the capture folder
        std::string name;
        ss >> name;
        std::vector<int> draws;
        int d = 0;
        while (ss >> d) draws.push_back(d);
        std::error_code ec;
        std::filesystem::create_directories(captureDir_, ec);
        rain->DumpDepth(captureDir_ / name, std::move(draws));
    } else if (cmd == "dump_calib" && rain) {
        const auto file = captureDir_ / (rest() + ".txt");
        LogInfo("Harness calibration dump {} -> {}", file.string(), rain->DumpCalibration(file) ? "ok" : "FAILED (no read-back yet)");
    } else if (cmd == "dump_wiper" && rain) {
        // dump_wiper <name> [samples]: the moving contact on the windshield (the game's blades) for rain_lab --wiper-samples
        std::string name;
        int samples = 300;
        ss >> name >> samples;
        std::error_code ec;
        std::filesystem::create_directories(captureDir_, ec);
        const auto file = captureDir_ / (name + ".csv");
        LogInfo("Harness wiper samples {} ({} read-backs) -> {}", file.string(), samples, rain->DumpWiperSamples(file, samples) ? "recording" : "FAILED");
    } else if (cmd == "dump_wiper_angles" && rain) {
        // dump_wiper_angles <name> [read-backs]: the wiper state per frame (game angle, the depth's blade against it, sweeps)
        std::string name;
        int rows = 2000;
        ss >> name >> rows;
        std::error_code ec;
        std::filesystem::create_directories(captureDir_, ec);
        const auto file = captureDir_ / (name + ".csv");
        LogInfo("Harness wiper angles {} ({} read-backs) -> {}", file.string(), rows, rain->DumpWiperAngles(file, rows) ? "recording" : "FAILED");
    } else if (cmd == "dump_game_blades" && rain) {
        // dump_game_blades <name>: the game's own blade segments kept for the arms' fit, per lane (pane metres), as CSV
        std::error_code ec;
        std::filesystem::create_directories(captureDir_, ec);
        const auto file = captureDir_ / (rest() + ".csv");
        LogInfo("Harness game blades {} -> {}", file.string(), rain->DumpGameBlades(file) ? "ok" : "FAILED (no samples)");
    } else if (cmd == "debug_window" && rain) {
        std::string v;
        ss >> v;
        rain->SetWindowDiagnostics(v == "on");
    } else if (cmd == "window_trace" && rain) {
        // window_trace <name>|off: the door windows' glass readings and their trackers, every frame, into <name>.csv
        const std::string name = rest();
        if (name.empty() || name == "off") {
            rain->TraceWindows({});
            LogInfo("Harness window trace off");
        } else {
            std::error_code ec;
            std::filesystem::create_directories(captureDir_, ec);
            const auto file = captureDir_ / (name + ".csv");
            LogInfo("Harness window trace {} -> {}", file.string(), rain->TraceWindows(file) ? "recording" : "FAILED");
        }
    } else if (cmd == "wiper_remeasure" && rain) {
        rain->RemeasureWipers();
    } else if (cmd == "capture_frames") {
        int n = 2;
        ss >> n;
        plugin.RequestFrameCapture(n);
    } else if (cmd == "diag_pack") {
        // The panel's diagnostic pack (Plugin::MakeDiagnosticPack): its path in the log.
        plugin.MakeDiagnosticPack();
    } else if (cmd == "diag_stall") {
        // One frame held this long on the game's thread (at most 2 s): the flight recorder's hitch, end to end (tests only).
        int ms = 300;
        ss >> ms;
        Sleep(static_cast<DWORD>(ms < 0 ? 0 : (ms > 2000 ? 2000 : ms)));
    } else if (cmd == "reset" && rain) {
        rain->ResetSimulation();
    } else if (cmd == "set") {
        // set Section.Key=value  -> parsed through the regular config parser (validation, clamping, warnings).
        const std::string arg = rest();
        const size_t dot = arg.find('.');
        const size_t eq = arg.find('=');
        if (dot == std::string::npos || eq == std::string::npos || eq < dot) {
            LogWarn("Harness: malformed set '{}'", arg);
            return;
        }
        const std::string text = std::format("[{}]\n{}={}\n", arg.substr(0, dot), arg.substr(dot + 1, eq - dot - 1), arg.substr(eq + 1));
        const auto r = ParseConfigText(text, plugin.MutableConfig());
        for (const auto& w : r.warnings) LogWarn("Harness set: {}", w);
        plugin.ApplyConfigNow();
    } else if (cmd == "save") {
        plugin.SaveConfig();
    } else if (cmd == "console") {
        plugin.QueueConsoleCommand(rest());
    } else if (cmd == "override" && rain) {
        SimOverrides& o = rain->Overrides();
        std::string key;
        ss >> key;
        double a = 0.0, b = 0.0;
        // (the keys in two chains one after the other: one chain of them all went past MSVC's limit of nested blocks, C1061)
        bool known = true;
        if (key == "clear") {
            o = SimOverrides{};
            rain->ClearOncoming(); // the vehicles coming the other way, what they threw and the water sheet
            // (the test window's drive without the engine's memory went with its override: its stores, its label and the vehicle
            // as it stood go too - dev_extension.cpp, kRROverrideEngineMemory)
            if (rain->NoMemoryDrive()) {
                rain->BorrowTestStores(false);
                rain->ForceTruckReset();
                plugin.SetTestLabel("");
                LogInfo("Harness: the test window's drive without the engine's memory ended with 'override clear' - the vehicle starts over");
            }
        }
        else if (key == "sheet") {
            // override sheet <u0> <v0> <u1> <v1> <depth mm> [ellipse|rect] [once|rate]: water laid into the windshield's sheet
            // (glass metres, u across from the centre, v up from the bottom); once, or depth as mm/s while the override stays
            SheetInject si;
            std::string shape, mode;
            if (ss >> si.u0 >> si.v0 >> si.u1 >> si.v1 >> si.depthMm) {
                if (ss >> shape) si.ellipse = shape == "ellipse";
                if (ss >> mode) si.once = mode != "rate";
                o.sheetInject = si;
            }
        }
        else if (key == "speed" && (ss >> a)) o.speedKmh = a;
        else if (key == "lateral" && (ss >> a)) o.lateralAccel = a;
        else if (key == "longitudinal" && (ss >> a)) o.longitudinalAccel = a;
        else if (key == "wind" && (ss >> a >> b)) { o.windSpeed = a; o.windFromDeg = b; }
        else if (key == "windrel" && (ss >> a >> b)) { o.windSpeed = a; o.windFromDeg = b; o.windRelative = true; }
        else if (key == "rain" && (ss >> a)) o.rainIntensity = a;
        else if (key == "cabinwear" && (ss >> a)) o.cabinWear = std::clamp(a, 0.0, 1.0);
        else if (key == "cabinwear_game") o.cabinWear.reset();
        else if (key == "residue" && (ss >> a)) o.residue = std::clamp(a, 0.0, 1.0);
        else if (key == "residue_config") o.residue.reset();
        // (the reference water's worn blades, A/B: override wearmodes <bits 1 smear, 2 rivulets, 4 chatter, 8 tip, 16 torn> | -1 all;
        // override wearveil <0..1> | -1 none)
        else if (key == "wearmodes" && (ss >> a)) {
            if (a < 0.0) o.wearModes.reset();
            else o.wearModes = static_cast<int>(a) & 31;
        }
        else if (key == "wearveil" && (ss >> a)) {
            if (a < 0.0) o.wearVeil.reset();
            else o.wearVeil = std::clamp(a, 0.0, 1.0);
        }
        else if (key == "vehicle") {
            // override vehicle <car|van|bus|truck> [km/h] [m ahead] [m across, negative left]: one coming the other way
            std::string kind;
            ss >> kind;
            TestVehicle v;
            v.kind = kind == "car" ? 0 : (kind == "van" ? 1 : (kind == "bus" ? 2 : 3));
            if (ss >> a) v.speedKmh = a;
            if (ss >> a) v.ahead = a;
            if (ss >> a) v.lateral = a;
            o.testVehicle = v;
        }
        else if (key == "cover" && (ss >> a)) o.cover = a;
        else if (key == "wipers" && (ss >> a)) o.wiperMode = static_cast<int>(a);
        else if (key == "interior" && (ss >> a)) o.interior = a != 0.0;
        else if (key == "gameblades" && (ss >> a)) o.gameBlades = a != 0.0;
        else if (key == "parkclear" && (ss >> a)) o.parkedClear = a != 0.0;
        else if (key == "camfix" && (ss >> a)) o.cameraFix = a != 0.0;
        else if (key == "cabincam" && (ss >> a)) o.cabinCam = a != 0.0;
        else if (key == "cabinhold" && (ss >> a)) o.cabinHold = a != 0.0;
        else if (key == "cabinfov" && (ss >> a)) o.cabinFov = a != 0.0;
        else if (key == "gamedrops" && (ss >> a)) o.gameDropDraws = a != 0.0;
        else known = false;
        if (!known) {
        known = true;
        if (key == "enginepanes" && (ss >> a)) o.enginePanes = a != 0.0;
        else if (key == "cabinrule" && (ss >> a)) o.cabinRule = static_cast<int>(a);
        else if (key == "panebox" && (ss >> a)) o.paneBox = a != 0.0;
        else if (key == "engineblades" && (ss >> a)) o.engineBlades = a != 0.0;
        else if (key == "fogwipers" && (ss >> a)) o.fogWipers = a != 0.0;
        else if (key == "bladeoffset" && (ss >> a)) o.bladeOffset = a != 0.0;
        else if (key == "enginetravel" && (ss >> a)) o.engineTravel = a != 0.0;
        else if (key == "sealwater" && (ss >> a)) o.sealWater = a != 0.0;
        else if (key == "viewseams" && (ss >> a)) o.viewSeams = a != 0.0;
        else if (key == "lightseams" && (ss >> a)) o.lightSeams = a != 0.0;
        else if (key == "waterscale" && (ss >> a)) o.waterScale = a;
        else if (key == "learntbend" && (ss >> a)) o.learntBend = a != 0.0;
        else if (key == "unclaimed" && (ss >> a)) o.unclaimedGlass = a != 0.0;
        else if (key == "calibgamecam" && (ss >> a)) o.calibGameCam = a != 0.0;
        else if (key == "panelink" && (ss >> a)) o.paneLink = a != 0.0;
        else if (key == "flatwater" && (ss >> a)) o.flatWater = a != 0.0;
        else if (key == "margins" && (ss >> a)) o.glassMargins = a != 0.0;
        else if (key == "drawpane" && (ss >> a)) o.drawPane = a != 0.0;
        else if (key == "mirrorcab" && (ss >> a)) o.mirrorCabPane = a != 0.0;
        else if (key == "bladelag" && (ss >> a)) o.bladeLag = static_cast<int>(std::lround(a));
        else if (key == "bladepicture" && (ss >> a)) o.bladePicture = a != 0.0;
        else if (key == "lanelead" && (ss >> a)) o.laneLead = a != 0.0;
        else if (key == "windowrimcut" && (ss >> a)) o.windowRimCut = a != 0.0;
        else if (key == "sidecabincam" && (ss >> a)) o.sideCabinCam = a != 0.0;
        else if (key == "engineseed" && (ss >> a)) o.engineSeed = a != 0.0;
        else if (key == "enginedoors" && (ss >> a)) o.engineDoors = a != 0.0;
        else if (key == "enginewindshield" && (ss >> a)) o.engineWindshield = a != 0.0;
        else if (key == "worldglass" && (ss >> a)) o.worldGlass = a != 0.0;
        else if (key == "fogrest" && (ss >> a)) o.fogRest = a != 0.0;
        else if (key == "bladeshift" && (ss >> a)) o.bladeShift = a != 0.0;
        // (1: the water leaving the windshield's side edges runs down the pillar's channel, only its surplus crosses to the door glass at
        // road speed; 0: all of it laid on the door glass at once, the way until 2026-11-15 - src/simulation/pillar_gutter.h)
        else if (key == "pillar" && (ss >> a)) o.pillarGutter = a != 0.0;
        // (1: the sheet a hard impact leaves is water like the rest - it takes in the drops it lands on, a drop that runs through it
        // takes it, it draws together into a bead; 0: a picture only, the way until 2026-11-15 - WATER_PHASE stage I)
        else if (key == "onewater" && (ss >> a)) o.oneWater = a != 0.0;
        // (the water's look: 0 the one until 2026-11-15, 1 the rebuild after the reference look; `looktune`: up to 32 numbers of the new
        // look's material in the order of composite.hlsl's LookNumbers, a negative one keeps the built-in value)
        else if (key == "look" && (ss >> a)) o.look = static_cast<int>(a);
        else if (key == "looktune") {
            for (double& v : o.lookTune)
                if (ss >> a) v = a;
        }
        // (how strongly the rain's film is drawn as water, 0 .. 1 .. 2: shaders/common/film_relief.hlsli, WATER_PHASE stage A1)
        else if (key == "filmrelief" && (ss >> a)) o.filmRelief = a;
        // (tests of that relief, as built 1 1 1 1 1 64 1 1 1 1: the ripples' slope, their spacing, the craters' depth, the squeeze, the
        // film's depth taken, the most a pixel is squeezed, the impacts, the trains' turns, the crests' length, the groups' speed)
        else if (key == "filmtune") {
            for (double& v : o.filmTune)
                if (ss >> a) v = std::clamp(a, 0.0, 64.0);
        }
        else if (key == "waterfault" && (ss >> a)) o.waterFault = a != 0.0; // (1: no water can be drawn - the player's notice, the game's drops back)
        else if (key == "camheading" && (ss >> a)) o.cameraHeadingDeg = a; // (deg; 'override clear' ends it)
        else if (key == "paneturnguard" && (ss >> a)) o.paneTurnGuard = a != 0.0;
        else if (key == "lod" && (ss >> a)) o.lod = a != 0.0;
        else if (key == "windownow" && (ss >> a)) o.windowNow = a != 0.0;
        else if (key == "doormask" && (ss >> a)) o.doorMask = a != 0.0;
        else if (key == "doormaskflip" && (ss >> a)) o.doorMaskFlip = static_cast<int>(a + 0.5);
        else if (key == "steercam" && (ss >> a)) o.steerCam = a != 0.0;
        else if (key == "buswindows" && (ss >> a)) o.busWindows = a != 0.0;
        else if (key == "perfmask" && (ss >> a)) o.perfMask = static_cast<int>(a);
        else if (key == "variants" && (ss >> a)) o.compositeVariants = a != 0.0;
        else if (key == "doormaskoutside" && (ss >> a)) o.doorMaskOutside = a != 0.0;
        else if (key == "wearhaze" && (ss >> a)) {
            if (a < 0.0) o.wearHaze.reset();
            else o.wearHaze = std::clamp(a, 0.0, 1.0);
        }
        // override lead <car|van|bus|semi> <gap: 1s, 1.5s or 25m> [km/h, negative: mine] [m across, + right] | off: a vehicle ahead whose
        // spray reaches the glass (src/simulation/follow_spray.h; [Visual] VehicleSpray above 0, the new look) - no real one is detected yet
        else if (key == "lead") {
            std::string kind, gap;
            ss >> kind;
            if (kind.empty() || kind == "off" || kind == "0") {
                o.lead.reset();
            } else {
                TestLead l;
                l.kind = kind == "car" ? 0 : (kind == "van" ? 1 : (kind == "bus" ? 2 : 3));
                if (ss >> gap && !gap.empty()) {
                    l.gapSeconds = gap.back() != 'm';
                    l.gap = std::max(std::atof(gap.c_str()), 0.05);
                }
                if (ss >> a) l.speedKmh = a;
                if (ss >> a) l.lateral = a;
                o.lead = l;
            }
        }

        else LogWarn("Harness: unknown override '{}'", key);
        } // (the second chain)
        (void)known;
    } else if (const RRDevExtension* dev = DevExtension(); dev && dev->harnessCommand && dev->harnessCommand(cmd.c_str(), rest().c_str())) {
        // the developer DLL's: enable_cheat, look, mouse_wheel, mouse_button (src/core/dev_api.h)
    } else {
        LogWarn("Harness: unknown command '{}'", line);
    }
}

void TestHarness::WriteStatus(Plugin& plugin) {
    const RuntimeStats& s = plugin.Stats();
    const auto& t = plugin.LastTelemetry();
    std::ofstream out(statusFile_, std::ios::trunc);
    out << "{\n";
    out << std::format("  \"frames\": {},\n  \"fps\": {:.2f},\n  \"cpuPluginMs\": {:.4f},\n", s.frames, s.fps, s.cpuPluginMs);
    out << std::format("  \"harness\": {{\"batches\": {}, \"shotsPending\": {}, \"shotsDone\": {}, \"burstLeft\": {}}},\n", batches_, shots_.size(), shotsDone_,
                       burstLeft_);
    out << std::format("  \"calib\": {{\"views\": {}, \"windshield\": {}, \"ago\": {:.2f}}},\n", s.calibViews, s.calibWindshield,
                       std::min(s.calibViewAgo, 1e6));
    if (const char* d = DevStatus()) out << "  \"dev\": " << d << ",\n";
    out << std::format("  \"cpuPluginPeakMs\": {:.3f},\n  \"hitches\": {},\n", s.cpuPluginPeakMs, s.hitches);
    out << std::format("  \"gameDraws\": {},\n  \"hookCalls\": {},\n  \"hookMs\": {:.4f},\n  \"hookClockMs\": {:.4f},\n  \"glassReplayMs\": {:.4f},\n  "
                       "\"glassDrawsSkipped\": {},\n  \"dryIdle\": {},\n",
                       s.gameDraws, s.hookCalls, s.hookMs, s.hookClockMs, s.glassReplayMs, s.glassDrawsSkipped, s.dryIdle ? "true" : "false");
    out << std::format("  \"gpuSimMs\": {:.4f},\n  \"gpuCompositeMs\": {:.4f},\n  \"gpuTotalMs\": {:.4f},\n", s.gpuSimMs, s.gpuCompositeMs, s.gpuTotalMs);
    out << std::format("  \"gpuPassMs\": [{:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}],\n", s.gpuPassMs[0], s.gpuPassMs[1], s.gpuPassMs[2],
                       s.gpuPassMs[3], s.gpuPassMs[4], s.gpuPassMs[5], s.gpuPassMs[6]);
    out << std::format("  \"gpuSimPassMs\": [{:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}, {:.4f}],\n", s.gpuSimPassMs[0], s.gpuSimPassMs[1], s.gpuSimPassMs[2],
                       s.gpuSimPassMs[3], s.gpuSimPassMs[4], s.gpuSimPassMs[5], s.gpuSimPassMs[6]);
    // The reference water's micro map on the windshield (round 11): the pane's mean coverage, the droplets' mean radius, the coverage on
    // glass with no water now and that glass's share; the drops' mean birth size at this rain.
    out << std::format("  \"fxMicro\": {{\"cover\": {:.4f}, \"radiusMm\": {:.3f}, \"dryCover\": {:.4f}, \"dryShare\": {:.4f}, \"birthSizeMean\": {:.3f}}},\n",
                       s.fxMicroCover, s.fxMicroRadiusMm, s.fxMicroDryCover, s.fxMicroDryShare, s.fxBirthSizeMean);
    // The windshield's drops that left over a side edge (cumulative mL, left and right): laid on the door glass, or down the pillar.
    out << std::format("  \"edgeDrops\": {{\"pillarGutter\": {}, \"outMl\": [{:.4f}, {:.4f}], \"toDoorMl\": [{:.4f}, {:.4f}], \"downMl\": [{:.4f}, {:.4f}]}},\n",
                       s.pillarGutter ? "true" : "false", s.edgeDropsMl[0], s.edgeDropsMl[1], s.edgeDropsToDoorMl[0], s.edgeDropsToDoorMl[1],
                       s.edgeDropsDownMl[0], s.edgeDropsDownMl[1]);
    out << std::format("  \"projectionScanMs\": {:.4f},\n  \"constantsMs\": {:.4f},\n", s.projectionScanMs, s.constantsMs);
    out << std::format("  \"vramUsageMb\": {:.0f},\n  \"vramBudgetMb\": {:.0f},\n  \"gameFovDeg\": {:.2f},\n  \"projectionSource\": {},\n", s.vramUsageMb,
                       s.vramBudgetMb, s.gameFovDeg, s.projectionSource);
    out << std::format("  \"fovCheck\": {{\"frames\": {}, \"off05\": {}, \"off2\": {}, \"jumps\": {}, \"maxPct\": {:.3f}, \"cabin\": {}, \"cabinOff05\": {}, "
                       "\"cabinMaxPct\": {:.3f}}},\n  \"dropFovDeg\": {:.3f},\n",
                       s.fovCheckFrames, s.fovCheckOff05, s.fovCheckOff2, s.fovCheckJumps, s.fovCheckMaxPct, s.fovCheckCabin, s.fovCheckCabinOff05,
                       s.fovCheckCabinMaxPct, s.dropFovDeg);
    out << std::format("  \"fovJudge\": {{\"on\": {}, \"armed\": {}, \"gaveUp\": {}, \"judged\": {}, \"off\": {}, \"replaced\": {}, \"zoom\": {}, "
                       "\"researched\": {}}},\n",
                       s.fovJudgeOn ? "true" : "false", s.fovJudgeArmed ? "true" : "false", s.fovJudgeGaveUp ? "true" : "false", s.fovJudgeFrames,
                       s.fovJudgeOff, s.fovJudgeReplaced, s.fovJudgeZoom, s.fovJudgeResearched);
    out << std::format("  \"camFix\": {{\"live\": {}, \"held\": {}, \"none\": {}, \"overOld\": {}, \"holdErrMaxMm\": {:.1f}}},\n", s.camFixLive, s.camFixHeld,
                       s.camFixNone, s.camFixOverOld, s.camFixHoldErrMax);
    out << std::format("  \"cabinCam\": {{\"live\": {}, \"exact\": {}, \"without\": {}, \"side\": {}, \"interiorMeshes\": {}, \"otherMeshes\": {}, \"age\": {:.3f}}},\n",
                       s.cabinCamLive ? "true" : "false", s.cabinCamExact, s.cabinCamWithout, s.cabinCamSide, s.cabinInteriorMeshes, s.cabinOtherMeshes,
                       s.cabinCamAge);
    out << std::format("  \"views\": {{\"count\": {}, \"main\": {}}},\n", s.viewsCount, s.viewsMain);
    out << "  \"enginePanes\": " << s.enginePanes << ",\n";
    out << std::format("  \"engineBlades\": {{\"feed\": {}, \"blades\": {}, \"reads\": {}, \"torn\": {}, \"fed\": {}, \"compared\": {}, \"differ\": {}, "
                       "\"maxMm\": {:.4f}, \"endGapMm\": [{:.2f}, {:.2f}, {:.2f}, {:.2f}], \"leads\": {}, \"leadsOverHalf\": {}, \"leadMeanDeg\": {:.4f}, "
                       "\"leadMaxDeg\": {:.3f}, \"turns\": {}, \"turnMaxDeg\": {:.3f}, \"sweepPastDeg\": {:.3f}, \"offReads\": {}, \"armsDropped\": {}, "
                       "\"armsFromPoses\": {}}},\n",
                       s.engineBlades.feed ? "true" : "false", s.engineBlades.blades, s.engineBlades.reads, s.engineBlades.torn, s.engineBlades.fed,
                       s.engineBlades.compared, s.engineBlades.differ, s.engineBlades.maxMm, s.engineBlades.endGapMm[0], s.engineBlades.endGapMm[1],
                       s.engineBlades.endGapMm[2], s.engineBlades.endGapMm[3], s.engineBlades.leads, s.engineBlades.leadsOverHalf, s.engineBlades.leadMeanDeg,
                       s.engineBlades.leadMaxDeg, s.engineBlades.turns, s.engineBlades.turnMaxDeg, s.engineBlades.sweepPastDeg, s.engineBlades.offReads,
                       s.engineBlades.armsDropped, s.engineBlades.armsFromPoses);
    out << std::format("  \"windowRim\": [{}, {}],\n", s.windowRim[0] ? "true" : "false", s.windowRim[1] ? "true" : "false");
    out << std::format("  \"activeDrops\": {},\n  \"capacity\": {},\n  \"waterMl\": {:.4f},\n  \"impactsPerSecond\": {:.1f},\n", s.activeDrops,
                       s.dropCapacity, s.waterVolumeMl, s.impactsPerSecond);
    out << std::format("  \"rainIntensity\": {:.4f},\n  \"rainRateMmH\": {:.3f},\n  \"rainSource\": \"{}\",\n", s.rainIntensity, s.rainRateMmH, s.rainSource);
    out << std::format("  \"cover\": {:.4f},\n  \"coverSource\": \"{}\",\n  \"wiper\": \"{}\",\n", s.coverFactor, s.coverSource, s.wiperState);
    out << std::format("  \"interior\": {},\n  \"cameraSource\": \"{}\",\n  \"gameCamera\": {},\n", s.interiorCamera ? "true" : "false", s.cameraSource,
                       s.gameCamera);
    out << std::format("  \"gameRain\": {:.4f},\n  \"gameRainAtVehicle\": {:.4f},\n  \"gameWeather\": {},\n  \"gameWiperMode\": {},\n",
                       s.gameRainIntensity, s.gameRainAtVehicle, s.gameWeather, s.gameWiperMode);
    out << std::format("  \"gameRainHold\": {:.4f},\n  \"gameRainProfiles\": {},\n  \"gameRainOwn\": [{:.4f}, {:.4f}],\n  \"gameRoadWetness\": {:.4f},\n",
                       s.gameRainHold, s.gameRainProfiles, s.gameRainOwnLo, s.gameRainOwnHi, s.gameRoadWetness);
    {
        static const char* const names[] = {"idle", "bad weather", "default climate", "raining", "no rain"};
        out << std::format("  \"weatherRequest\": {{\"state\": \"{}\", \"viaClimate\": {}}},\n", names[std::clamp(s.weatherRequestState, 0, 4)],
                           s.weatherRequestViaClimate ? "true" : "false");
    }
    {
        // The game's clock as the SDK gives it (day 0 a Monday), and the rain schedule (Plugin::StepSchedule).
        const auto& tel = plugin.LastTelemetry();
        out << std::format("  \"gameMinutes\": {},\n  \"weekday\": {},\n  \"localScale\": {:.3f},\n  \"multiplayerTimeOffset\": {},\n", tel.gameTimeMinutes,
                           (tel.gameTimeMinutes / 1440u) % 7u, static_cast<double>(tel.localScale), tel.multiplayerTimeOffset);
        const RuntimeStats::Schedule& sc = s.schedule;
        out << std::format("  \"schedule\": {{\"enabled\": {}, \"owns\": {}, \"state\": \"{}\", \"clock\": \"{}\", \"slots\": {}, \"phase\": \"{}\", "
                           "\"intensity\": {:.4f}, \"slot\": {}, \"minutes\": {:.3f}, \"moment\": \"{}\", \"weekday\": {}, ",
                           sc.enabled ? "true" : "false", sc.owns ? "true" : "false", sc.state, sc.pcClock ? "pc" : "game", sc.slots,
                           sim::PhaseName(static_cast<sim::SchedulePhase>(sc.phase)), sc.intensity, sc.slot, sc.minutes,
                           sc.minutes >= 0.0 ? sim::MomentText(sc.minutes) : std::string(), sc.weekday);
        out << std::format("\"eventStart\": {:.3f}, \"eventEnd\": {:.3f}, \"nextStart\": {:.3f}, \"nextEarliest\": {:.3f}, \"nextLatest\": {:.3f}, "
                           "\"nextSlot\": {}, \"overrideUntil\": {:.3f}, \"jumps\": {}, \"commands\": {}, \"lastCommand\": \"{}\"}},\n",
                           sc.eventStart, sc.eventEnd, sc.nextStart, sc.nextEarliest, sc.nextLatest, sc.nextSlot, sc.overrideUntil, sc.jumps, sc.commands,
                           sc.lastCommand);
    }
    out << std::format("  \"injection\": \"{}\",\n  \"depth\": \"{}\",\n  \"glass\": \"{}\",\n  \"glassDraws\": {},\n", s.injection, s.depthInfo, s.glassInfo, s.glassDraws);
    // (water owed and not drawn: Plugin::WaterFaultReason, and how much of the notice to the player is on the screen)
    out << std::format("  \"waterFault\": {{\"reason\": {}, \"notice\": {:.3f}, \"noticeReason\": {}, \"gameDropsHidden\": {}, \"raindropBinds\": {}}},\n",
                       plugin.WaterFault(), static_cast<double>(plugin.WaterNoticeAlpha()), plugin.WaterNoticeReason(), s.gameDropsHidden,
                       s.gameRaindropBinds);
    {
        const auto a = plugin.DropAnchorStatus(); // (robustness item 3: the scene depth told by the game's raindrop draw)
        out << std::format("  \"dropAnchor\": {{\"on\": {}, \"owns\": {}, \"frames\": {}, \"differs\": {}, \"taken\": {}, \"held\": {}}},\n", a.on ? "true" : "false",
                           a.owns ? "true" : "false", a.frames, a.differs, a.taken, a.held);
    }
    out << std::format("  \"speedKmh\": {:.2f},\n  \"paused\": {},\n  \"truck\": \"{}\",\n", t.speed * 3.6, t.paused ? "true" : "false", t.truckId);
    // Test scripts toggle the engine (the game's wipers and power windows need it) only when it is not already in the state they want.
    out << std::format("  \"engine\": {},\n  \"electric\": {},\n  \"wipersNoPower\": {},\n", t.engineEnabled ? "true" : "false",
                       t.electricEnabled ? "true" : "false", s.wipersUnpowered ? "true" : "false");
    out << std::format("  \"headOffset\": [{:.4f}, {:.4f}, {:.4f}, {:.5f}, {:.5f}, {:.5f}],\n", t.headOffsetPosition.x, t.headOffsetPosition.y,
                       t.headOffsetPosition.z, t.headOffsetOrientation.heading, t.headOffsetOrientation.pitch, t.headOffsetOrientation.roll);
    out << std::format("  \"headPosition\": [{:.4f}, {:.4f}, {:.4f}],\n", t.headPosition.x, t.headPosition.y, t.headPosition.z);
    out << std::format("  \"accel\": [{:.4f}, {:.4f}, {:.4f}],\n", t.linearAcceleration.x, t.linearAcceleration.y, t.linearAcceleration.z);
    out << std::format("  \"wiperTrack\": \"{}\",\n", s.wiperTrack);
    out << std::format("  \"blade\": {{\"cabinWearGame\": {:.4f}, \"cabinWearOverride\": {:.4f}, \"damage\": {:.4f}, \"streakWear\": {:.4f}, "
                       "\"filmUm\": {:.3f}, \"filmWetUm\": {:.3f}, \"tipMissM\": {:.4f}, \"chatter\": {:.4f}, \"pits\": {:.4f}, "
                       "\"setStrength\": {:.4f}, \"tear\": {:.4f}, \"clawGap\": {:.4f}, \"tipLiftM\": {:.4f}, \"strokes\": [{}, {}, {}, {}]}},\n",
                       s.cabinWearGame, s.cabinWearOverride, s.bladeDamage, s.bladeStreakWear, s.bladeFilmUm, s.bladeFilmWetUm, s.bladeTipMissM,
                       s.bladeChatter, s.bladePits, s.bladeSetStrength, s.bladeTear, s.bladeClawGap, s.bladeTipLiftM, s.bladeStrokes[0],
                       s.bladeStrokes[1], s.bladeStrokes[2], s.bladeStrokes[3]);
    out << std::format("  \"traffic\": {{\"probes\": {}, \"objects\": {}, \"tracks\": {}, \"oncoming\": {}, \"passes\": {}, \"roadWaterMm\": {:.3f}, "
                       "\"mistLwc\": {:.3f}, \"splashLwc\": {:.3f}, \"gust\": {:.2f}, \"sheetFlux\": {:.1f}, \"lastPass\": {{\"kind\": \"{}\", \"kmh\": {:.1f}, "
                       "\"gap\": {:.2f}, \"side\": {}, \"test\": {}, \"ago\": {:.2f}}}}},\n",
                       s.trafficProbes, s.trafficObjects, s.trafficTracks, s.trafficOncoming, s.trafficPasses, s.roadWaterMm, s.sprayMistLwc,
                       s.spraySplashLwc, s.sprayGust, s.sheetFlux, s.lastPassKind, s.lastPassSpeedKmh, s.lastPassGap, s.lastPassSide,
                       s.lastPassSynthetic ? "true" : "false", std::min(s.lastPassAgo, 1e6));
    // The spray of the vehicle ahead (src/simulation/follow_spray.h; 'override lead'): the vehicle, what the windshield takes (um/s), the cloud,
    // what the windshield's reference water was given.
    out << std::format("  \"lead\": {{\"on\": {}, \"kind\": \"{}\", \"gap\": {:.1f}, \"kmh\": {:.1f}, \"tau\": {:.2f}, \"flux\": {:.2f}, \"fine\": {:.2f}, "
                       "\"medium\": {:.2f}, \"coarse\": {:.2f}, \"cloudTop\": {:.2f}, \"axis\": {:.2f}, \"roadMm\": {:.3f}, \"candidates\": {:.0f}, "
                       "\"microDeposit\": {:.4f}, \"test\": {}, \"traffic\": {{\"known\": {}, \"gaveUp\": {}, \"entries\": {}, \"vehicles\": {}, "
                       "\"rejected\": {}, \"leads\": {}, \"why\": \"{}\"}}}},\n",
                       s.leadOn ? "true" : "false", s.leadKind, s.leadGap, s.leadKmh, s.leadTau, s.sprayFlux, s.sprayFine, s.sprayMedium, s.sprayCoarse,
                       s.sprayCloudTop, s.sprayAxis, s.sprayRoadMm, s.sprayCandidates, s.sprayMicroDeposit, s.leadFromTest ? "true" : "false",
                       s.trafficKnown ? "true" : "false", s.trafficGaveUp ? "true" : "false", s.trafficEntries, s.trafficVehicles, s.trafficRejected,
                       s.trafficLeads, s.trafficWhy);
    // The windshield's water sheet (the ledger, shaders/sheet.hlsl): the state of the frame read back, the flows cumulative since
    // the start or "override clear" (mL); the step rule's rate (1/s) and the sheet time over the real time of the last frame; the
    // spray's water laid on the near half (mL), the shear of its momentum now (Pa) and the slaps laid; the solver's stops (each
    // handed what was left to the film); the blades' bow wave: of the water wiped, the drops made of it (mL, count), what waits in
    // their load (mL, state), the bins the spawn budget refused, what rode on ahead of them in the sheet (mL, cumulative; riding:
    // the reading frame's, on its way), the carried drops' spill their load took back while the sheet ran (mL, cumulative); at the
    // blades, what the bow wave's load cap spilled (taken back or not) and a parked blade took (mL, cumulative) and what the blades
    // carry now (mL); the share of the sheet's tiles the frame's substeps ran on (tileShare: those water could reach); of outMl, what
    // a remap of the pane took off the glass (remapOutMl: over no edge; edgeOutMl adds up to the rest); of wipeReturnedMl, what the
    // blades pushed off the glass (wipeRodeOffMl, cumulative: in outMl and edgeOutMl too); of wipeEmittedMl, what they threw off where
    // they turned back (wipeThrownMl, cumulative); of the spray's flux now, the splash's part (splashFlux, um/s: the impacts that churn
    // the water); the Courant number the frame read really met and the greatest since the sheet was cleared (cflSeen, cflPeak), the same
    // without the Courant cap (cflWanted, cflWantedPeak; the peaks start again at stats_reset) and the cells the cap held (courantCapped,
    // cumulative); of absorbedMl, the drops that joined once nothing was laid, whose water ran off with the sheet (joinRunOffMl: in outMl,
    // over no edge), and the rain's film that fell on the drawn sheet (rainFilmMl); the share of the cells dewetting holes cover now
    // (holeShare) and the holes opened (holeNuclei, cumulative).
    out << std::format("  \"sheet\": {{\"volumeMl\": {:.5f}, \"maxMm\": {:.4f}, \"wetShare\": {:.5f}, \"steps\": {:.0f}, \"activePanes\": {}, "
                       "\"gpuMs\": {:.4f}, \"depositMl\": {:.5f}, \"absorbedMl\": {:.5f}, \"toFilmMl\": {:.5f}, \"wipedMl\": {:.5f}, "
                       "\"outMl\": {:.5f}, \"shedMl\": {:.5f}, \"beads\": {:.0f}, \"beadMl\": {:.5f}, \"clampedMl\": {:.5f}, \"ledgerLost\": {}, "
                       "\"rate\": {:.1f}, \"timeShare\": {:.4f}, \"depositNearMl\": {:.5f}, \"sprayShearPa\": {:.4f}, \"slaps\": {:.0f}, "
                       "\"stops\": {:.0f}, \"wipeEmittedMl\": {:.5f}, \"wipeDrops\": {:.0f}, \"wipeHeldMl\": {:.5f}, \"wipeRefused\": {:.0f}, "
                       "\"wipeReturnedMl\": {:.5f}, \"wipeRidingMl\": {:.5f}, \"wipeSpillInMl\": {:.5f}, \"bladeSpilledMl\": {:.5f}, \"bladeParkedMl\": {:.5f}, "
                       "\"bowWaveMl\": {:.5f}, \"edgeOutMl\": [{:.5f}, {:.5f}, {:.5f}, {:.5f}], \"edgeLaidMl\": [{:.5f}, {:.5f}], "
                       "\"edgeLostMl\": [{:.5f}, {:.5f}, {:.5f}, {:.5f}], \"edgeWaitMl\": {:.5f}, \"windowDepositMl\": [{:.5f}, {:.5f}], "
                       "\"windowVolumeMl\": [{:.5f}, {:.5f}], \"tileShare\": {:.4f}, \"remapOutMl\": {:.5f}, \"wipeRodeOffMl\": {:.5f}, "
                       "\"wipeThrownMl\": {:.5f}, \"splashFlux\": {:.1f}, \"cflSeen\": {:.3f}, \"cflPeak\": {:.3f}, \"joinRunOffMl\": {:.5f}, "
                       "\"cflWanted\": {:.3f}, \"cflWantedPeak\": {:.3f}, \"courantCapped\": {:.0f}, \"rainFilmMl\": {:.5f}, \"holeShare\": {:.5f}, "
                       "\"holeNuclei\": {:.0f}, \"wipeOverflowMl\": {:.5f}}},\n",
                       s.sheetVolumeMl, s.sheetMaxMm, s.sheetWetShare, s.sheetSteps, s.sheetActivePanes, s.gpuSheetMs, s.sheetDepositMl,
                       s.sheetAbsorbedMl, s.sheetToFilmMl, s.sheetWipedMl, s.sheetOutMl, s.sheetShedMl, s.sheetBeads, s.sheetBeadMl, s.sheetClampedMl,
                       s.sheetLedgerLost, s.sheetRate, s.sheetTimeShare, s.sheetDepositNearMl, s.sheetSprayShear, s.sheetSlaps, s.sheetStops,
                       s.sheetWipeEmittedMl, s.sheetWipeDrops, s.sheetWipeHeldMl, s.sheetWipeRefused, s.sheetWipeReturnedMl, s.sheetWipeRidingMl,
                       s.sheetWipeSpillInMl, s.bladeSpilledMl, s.bladeParkedMl, s.bowWaveMl, s.sheetEdgeOutMl[0], s.sheetEdgeOutMl[1],
                       s.sheetEdgeOutMl[2], s.sheetEdgeOutMl[3], s.sheetEdgeLaidMl[0], s.sheetEdgeLaidMl[1], s.sheetEdgeLostMl[0],
                       s.sheetEdgeLostMl[1], s.sheetEdgeLostMl[2], s.sheetEdgeLostMl[3], s.sheetEdgeWaitMl, s.sheetWindowDepositMl[0],
                       s.sheetWindowDepositMl[1], s.sheetWindowVolumeMl[0], s.sheetWindowVolumeMl[1], s.sheetTileShare, s.sheetRemapOutMl,
                       s.sheetWipeRodeOffMl, s.sheetWipeThrownMl, s.sheetSplashFlux, s.sheetCflSeen, s.sheetCflPeak, s.sheetJoinRunOffMl,
                       s.sheetCflWanted, s.sheetCflWantedPeak, s.sheetCourantCapped, s.sheetRainFilmMl, s.sheetHoleShare, s.sheetHoleNuclei,
                       s.sheetWipeOverflowMl);
    // Test counters, cumulative since stats_reset (tools/truck_matrix reads them).
    out << std::format("  \"wiperDrive\": \"{}\",\n  \"wiperArmsMeasured\": {},\n  \"wiperArmCount\": {},\n", s.wiperDrive,
                       s.wiperArmsMeasured ? "true" : "false", s.wiperArmCount);
    out << "  \"armTrack\": [";
    for (int a = 0; a < s.wiperArmCount && a < 4; ++a) {
        const auto& at = s.armTotals[a];
        out << std::format("{}{{\"tracked\": {}, \"borrowed\": {}, \"missing\": {}, \"lost\": {}, \"still\": {}, \"frames\": {}, \"game\": {}, \"coast\": {}}}",
                           a ? ", " : "", at.tracked, at.borrowed, at.missing, at.lost, at.still, at.frames, at.game, at.coast);
    }
    out << "],\n";
    out << std::format("  \"bladeCover\": {{\"moving\": {:.0f}, \"explained\": {:.0f}}},\n  \"leak\": {{\"under\": {}, \"leaked\": {}}},\n", s.bladeMoving,
                       s.bladeExplained, s.leakUnder, s.leakLeaked);
    out << "  \"leakArms\": [";
    for (int a = 0; a < s.wiperArmCount && a < 4; ++a)
        out << std::format("{}{{\"under\": {}, \"leaked\": {}, \"ahead\": {}}}", a ? ", " : "", s.leakArmUnder[a], s.leakArmLeaked[a], s.leakArmAhead[a]);
    out << "],\n";
    out << "  \"bladeSeenAhead\": [";
    for (int a = 0; a < s.wiperArmCount && a < 4; ++a)
        out << std::format("{}{{\"frames\": {}, \"meanDeg\": {:.3f}, \"sdDeg\": {:.3f}}}", a ? ", " : "", s.bladeSeenAhead[a].frames, s.bladeSeenAhead[a].meanDeg,
                           s.bladeSeenAhead[a].sdDeg);
    out << "],\n";
    out << std::format("  \"wiperArmsFromGame\": {},\n  \"gameBlades\": \"{}\",\n", s.wiperArmsFromGame ? "true" : "false", s.gameBlades);
    {
        const RuntimeStats::RearWiper& r = s.rearWiper;
        out << std::format("  \"rearWiper\": {{\"pane\": {}, \"arms\": {}, \"feed\": {}, \"readbacks\": {}, \"reads\": {}, \"bladeReads\": {}, "
                           "\"movedReads\": {}, \"dispatched\": {}, \"fed\": {}, \"coast\": {}, \"sweeping\": {}, \"angleDeg\": {:.2f}, "
                           "\"angleLoDeg\": {:.2f}, \"angleHiDeg\": {:.2f}, \"strokeDeg\": {:.1f}, \"lengthM\": {:.3f}, \"innerM\": {:.3f}, "
                           "\"drawLo\": {}, \"drawHi\": {}, \"drawsMax\": {}, \"parkKnown\": {}, \"parkDeg\": {:.2f}, \"catchUps\": {}, \"loaded\": {}, \"placedMoving\": {}, \"carried\": {}, "
                           "\"shareMm\": {:.2f}}},\n",
                           r.pane ? "true" : "false", r.arms, r.feed ? "true" : "false", r.readbacks, r.reads, r.bladeReads, r.movedReads, r.dispatched, r.fed,
                           r.coast, r.sweeping, r.angleDeg, r.angleLoDeg, r.angleHiDeg, r.strokeDeg, r.lengthM, r.innerM, r.drawLo, r.drawHi, r.drawsMax,
                           r.parkKnown ? "true" : "false", r.parkDeg, r.catchUps, r.loaded ? "true" : "false", r.placedMoving ? "true" : "false", r.carried,
                           r.shareMm);
    }
    out << std::format("  \"wiperOff\": {{\"frames\": {}, \"moving\": {}, \"reads\": {}, \"carried\": {}}},\n", s.wiperOffFrames, s.wiperOffMoving,
                       s.wiperOffReads, s.wiperOffCarried);
    auto gap = [](const RuntimeStats::CameraGap& g) {
        return std::format("{{\"frames\": {}, \"meanMm\": {:.2f}, \"maxMm\": {:.2f}, \"meanDeg\": {:.3f}, \"maxDeg\": {:.3f}}}", g.frames, g.meanMm, g.maxMm,
                           g.meanDeg, g.maxDeg);
    };
    out << std::format("  \"cameraGap\": {{\"rest\": {}, \"moving\": {}, \"still\": {}}},\n", gap(s.cameraGapRest), gap(s.cameraGapMoving), gap(s.cameraGapStill));
    out << std::format("  \"windowEvents\": {{\"lowered\": {}}},\n  \"configApplies\": {},\n", s.windowLowered, s.configApplies);
    auto glass = [](const RuntimeStats::WindowGlass& w) {
        return std::format("{{\"known\": {}, \"moving\": {}, \"closed\": {}, \"frameLearnt\": {}, \"travel\": {:.4f}, \"target\": {:.4f}, \"speed\": {:.4f}, "
                           "\"closedTop\": {:.4f}, \"noise\": {:.4f}, \"tolerance\": {:.4f}, \"stopChance\": {:.3f}, \"latencyMs\": {:.1f}, \"fieldRest\": {:.4f}, "
                           "\"sheetRest\": {:.4f}, \"readings\": {}, \"rejected\": {}, \"outliers\": {}, \"runs\": {}, \"stops\": {}, \"relevels\": {}, "
                           "\"taken\": {}, \"holds\": {}, \"mapKnown\": {}, \"mapGlass\": {}, \"mapGlassAboveEdge\": {}, \"shapeKnown\": {}, \"shapeMin\": {:.4f}, \"shapeMax\": {:.4f}}}",
                           w.known ? "true" : "false", w.moving ? "true" : "false", w.closed ? "true" : "false", w.frameLearnt ? "true" : "false", w.travel,
                           w.target, w.speed, w.closedTop, w.noise, w.tolerance, w.stopChance, w.latencyMs, w.fieldRest, w.sheetRest, w.readings, w.rejected,
                           w.outliers, w.runs, w.stops, w.relevels, w.taken, w.holds, w.mapKnown, w.mapGlass, w.mapGlassAboveEdge, w.shapeKnown ? "true" : "false", w.shapeMin, w.shapeMax);
    };
    out << std::format("  \"windows\": {{\"left\": {}, \"right\": {}}},\n", glass(s.windowGlass[0]), glass(s.windowGlass[1]));
    // The cabin's air: the switch, the blower (the fan's speed now), the intensity it runs at (Climate AcIntensity as the model has
    // it), the air's dampness and the mean fog of the windshield and the two door windows.
    {
        const auto zero = [](double v) { return std::isfinite(v) ? v : 0.0; };
        out << std::format("  \"climate\": {{\"ac\": {}, \"blower\": {:.2f}, \"intensity\": {:.2f}, \"humidity\": {:.3f}, \"fog\": [{:.3f}, {:.3f}, {:.3f}]}},\n",
                           s.acOn ? "true" : "false", zero(s.blower), zero(s.acIntensity), zero(s.cabinHumidity), zero(s.fogMean[0]), zero(s.fogMean[1]),
                           zero(s.fogMean[2]));
    }
    // Every pane slot, so that a test script loops over the glass this truck has instead of a fixed list: measured or not,
    // where look_at aims for it from the eye now (degrees: heading to the left, pitch up), and of a measured pane its size
    // (m), its centre and its outward normal (cabin space: x right, y up, z back).
    if (RainSystem* rain = plugin.Rain()) {
        out << "  \"panes\": [";
        // A number that is not finite would make the whole file unreadable for the scripts ("nan" is not JSON).
        const auto fin = [](double v) { return std::isfinite(v) ? v : 0.0; };
        for (int i = 0; i < RainSystem::PaneCount(); ++i) {
            const RainSystem::PaneAim a = rain->DescribePane(i, t.headPosition);
            out << std::format("{}{{\"name\": \"{}\", \"slot\": {}, \"measured\": {}, \"aimed\": {}, \"active\": {}, \"heading\": {:.2f}, \"pitch\": {:.2f}, "
                               "\"width\": {:.3f}, \"height\": {:.3f}, \"centre\": [{:.3f}, {:.3f}, {:.3f}], \"normal\": [{:.3f}, {:.3f}, {:.3f}]}}",
                               i ? ", " : "", RainSystem::PaneName(i), i, a.measured ? "true" : "false", a.aimed ? "true" : "false", a.active ? "true" : "false",
                               fin(a.headingDeg), fin(a.pitchDeg), fin(a.width), fin(a.height), fin(a.centre.x), fin(a.centre.y), fin(a.centre.z),
                               fin(a.normal.x), fin(a.normal.y), fin(a.normal.z));
        }
        out << "],\n";
    }
    out << std::format("  \"relativeAir\": [{:.3f}, {:.3f}, {:.3f}],\n", s.relativeAir.x, s.relativeAir.y, s.relativeAir.z);
    out << std::format("  \"gravityGlass\": [{:.3f}, {:.3f}],\n  \"inertialGlass\": [{:.3f}, {:.3f}]\n", s.gravityGlass.x, s.gravityGlass.y,
                       s.inertialGlass.x, s.inertialGlass.y);
    out << "}\n";
}

} // namespace rr
