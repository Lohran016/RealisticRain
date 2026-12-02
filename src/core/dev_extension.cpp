#include "core/dev_extension.h"

#include <windows.h>

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/plugin.h"
#include "game/game_info.h"
#include "graphics/rain_system.h"
#include "graphics/vr_eyes.h"
#include "hooks/input_hooks.h"
#include "ui/i18n.h"
#include "ui/panel.h"
#include "ui/panel_fields.h"
#include "utils/log.h"

namespace rr {
namespace {

using ui::EnumField;
using ui::EnumIndex;
using ui::FindEnum;
using ui::OptionOf;

std::atomic<const RRDevExtension*> g_extension{nullptr};
std::mutex g_taskMutex;
std::vector<std::pair<void (*)(void*), void*>> g_tasks;
std::string g_lastReport;
RRHostApi g_host{};
hooks::MouseInjector g_injector{};

void HostLog(int level, const char* text) {
    if (!text) return;
    switch (level) {
    case 0: LogDebug("[dev] {}", text); break;
    case 2: LogWarn("[dev] {}", text); break;
    case 3: LogError("[dev] {}", text); break;
    default: LogInfo("[dev] {}", text); break;
    }
}

const EnumField* ViewField() { return FindEnum("Debug", "View"); }

int ViewCount() {
    const EnumField* f = ViewField();
    return f ? f->count : 0;
}
const char* ViewName(int i) {
    const EnumField* f = ViewField();
    return f && i >= 0 && i < f->count ? OptionOf(*f, i) : "";
}
int ViewIndex() {
    const Config& c = Plugin::Instance().MutableConfig();
    const EnumField* f = ViewField();
    return f && c.debugMode ? EnumIndex(c, *f) : 0;
}
void SetView(int i) {
    const EnumField* f = ViewField();
    if (!f || i < 0 || i >= f->count) return;
    Config& c = Plugin::Instance().MutableConfig();
    if (i != 0) c.debugMode = true;
    f->set(c, f->values[i]);
    Plugin::Instance().SaveConfig();
}

bool RainState(RRRainState* out) {
    if (!out) return false;
    RainSystem* rain = Plugin::Instance().Rain();
    if (!rain || !rain->Ok()) return false;
    const RuntimeStats& s = Plugin::Instance().Stats();
    const SimOverrides& o = rain->Overrides();
    const auto& t = Plugin::Instance().LastTelemetry();
    *out = RRRainState{};
    out->rain = static_cast<float>(s.rainIntensity);
    out->rainMmH = static_cast<float>(s.rainRateMmH);
    out->cover = static_cast<float>(s.coverFactor);
    out->speedKmh = static_cast<float>(std::abs(t.speed) * 3.6);
    std::strncpy(out->wipers, s.wiperState.c_str(), sizeof(out->wipers) - 1);
    out->cabinWearGame = static_cast<float>(s.cabinWearGame);
    out->bladeDamage = static_cast<float>(s.bladeDamage);
    out->streakWear = static_cast<float>(s.bladeStreakWear);
    out->filmUm = static_cast<float>(s.bladeFilmUm);
    out->filmWetUm = static_cast<float>(s.bladeFilmWetUm);
    out->tipMissMm = static_cast<float>(s.bladeTipMissM * 1000.0);
    out->chatter = static_cast<float>(s.bladeChatter);
    out->pits = static_cast<float>(s.bladePits);
    out->overrideCabinWear = static_cast<float>(o.cabinWear.value_or(-1.0));
    out->overrideRain = static_cast<float>(o.rainIntensity.value_or(-1.0));
    out->overrideSpeedKmh = static_cast<float>(o.speedKmh.value_or(-1.0));
    out->roadWaterMm = static_cast<float>(s.roadWaterMm);
    out->trafficTracks = s.trafficTracks;
    out->trafficOncoming = s.trafficOncoming;
    out->trafficPasses = static_cast<int>(s.trafficPasses);
    if (s.trafficPasses > 0)
        std::snprintf(out->lastPass, sizeof(out->lastPass), "%s %.0f km/h %s%s", s.lastPassKind.c_str(), s.lastPassSpeedKmh,
                      s.lastPassSide < 0 ? "left" : "right", s.lastPassSynthetic ? " (test)" : "");
    out->lastPassAgo = static_cast<float>(std::min(s.lastPassAgo, 1e6));
    out->sheetFlux = static_cast<float>(s.sheetFlux);
    out->overrideEngineMemory = o.enginePanes ? (*o.enginePanes ? 1.0f : 0.0f) : -1.0f;
    out->windshieldSource = s.windshieldSource;
    return true;
}

void TestVehicleNow(int kind, double speedKmh, double ahead, double lateral) {
    RainSystem* rain = Plugin::Instance().Rain();
    if (!rain || !std::isfinite(speedKmh) || !std::isfinite(ahead) || !std::isfinite(lateral)) return;
    TestVehicle v;
    v.kind = std::clamp(kind, 0, 3);
    v.speedKmh = std::clamp(speedKmh, 10.0, 160.0);
    v.ahead = std::clamp(ahead, 0.0, 300.0);
    v.lateral = std::clamp(lateral, -12.0, 12.0);
    rain->Overrides().testVehicle = v;
}

void SetOverride(int which, double value) {
    RainSystem* rain = Plugin::Instance().Rain();
    if (!rain || !std::isfinite(value)) return;
    SimOverrides& o = rain->Overrides();
    const bool game = value < 0.0;
    switch (which) {
    case kRROverrideCabinWear:
        if (game) o.cabinWear.reset();
        else o.cabinWear = std::clamp(value, 0.0, 1.0);
        LogInfo("Test window: cabin wear {}", game ? std::string("the game's") : std::format("{:.2f}", *o.cabinWear));
        break;
    case kRROverrideRain:
        if (game) o.rainIntensity.reset();
        else o.rainIntensity = std::clamp(value, 0.0, 1.0);
        LogInfo("Test window: rain {}", game ? std::string("the weather's") : std::format("{:.2f}", *o.rainIntensity));
        break;
    case kRROverrideSpeedKmh:
        if (game) o.speedKmh.reset();
        else o.speedKmh = std::clamp(value, 0.0, 200.0);
        LogInfo("Test window: speed {}", game ? std::string("the truck's") : std::format("{:.0f} km/h", *o.speedKmh));
        break;
    case kRROverrideEngineMemory: {
        // The plugin as in a game version its reader does not know, for a drive (2026-11-15: the test sessions cannot show the
        // wipers there as the user's own drives do). The vehicle starts over, so that nothing read from the engine stays in use;
        // the mode is written on the screen while it lasts (Plugin::SetTestLabel), as the harness's steps are.
        const bool off = !game && value < 0.5;
        if (off == (o.enginePanes.has_value() && !*o.enginePanes) && off == rain->NoMemoryDrive()) break; // (as it is)
        if (off) o.enginePanes = false;
        else o.enginePanes.reset();
        rain->BorrowTestStores(off); // (what this drive measures: not into the player's own stores; taken at the reset below)
        rain->ForceTruckReset();
        Plugin::Instance().SetTestLabel(off ? "TESTE: SEM LER A MEMORIA DO JOGO (como em outra versao)" : "");
        LogInfo("Test window: the engine's glass objects are {} - the vehicle starts over",
                off ? "NOT read from the game's memory (as in a game version the reader does not know)" : "read again where the reader knows the game");
        break;
    }
    default: break;
    }
}

void BuildHost() {
    g_host.version = kRRDevApiVersion;
    g_host.log = &HostLog;
    g_host.imguiContext = ImGui::GetCurrentContext();
    ImGuiMemAllocFunc alloc = nullptr;
    ImGuiMemFreeFunc free = nullptr;
    void* user = nullptr;
    ImGui::GetAllocatorFunctions(&alloc, &free, &user);
    g_host.imguiAlloc = alloc;
    g_host.imguiFree = free;
    g_host.imguiAllocUser = user;
    g_host.pushUiFont = [](float size) { ui::PushPanelFont(size); };
    g_host.popUiFont = [] { ui::PopPanelFont(); };
    g_host.portuguese = [] { return ui::CurrentLang() == ui::Lang::PtBR; };
    g_host.queueConsole = [](const char* line) {
        if (line && *line) Plugin::Instance().QueueConsoleCommand(line);
    };
    g_host.runOnGameThread = [](void (*fn)(void*), void* user) {
        if (!fn) return;
        std::lock_guard lock(g_taskMutex);
        g_tasks.emplace_back(fn, user);
    };
    g_host.truckId = [] { return Plugin::Instance().LastTelemetry().truckId; };
    g_host.multiplayer = [] { return game::MultiplayerLoaded(); };
    g_host.debugViewCount = &ViewCount;
    g_host.debugViewName = &ViewName;
    g_host.debugView = &ViewIndex;
    g_host.setDebugView = &SetView;
    g_host.requestReport = [] { Plugin::Instance().RequestReport(); };
    g_host.lastReport = [] {
        const auto u8 = Plugin::Instance().LastReport().u8string();
        g_lastReport.assign(reinterpret_cast<const char*>(u8.c_str()), u8.size());
        return g_lastReport.c_str();
    };
    g_host.headOrientation = [](double* heading, double* pitch) {
        if (!heading || !pitch) return false;
        const auto& o = Plugin::Instance().LastTelemetry().headOffsetOrientation; // turns
        double h = o.heading * 360.0;
        h -= 360.0 * std::floor((h + 180.0) / 360.0);
        *heading = h;
        *pitch = o.pitch * 360.0;
        return true;
    };
    g_host.rainState = &RainState;
    g_host.setOverride = &SetOverride;
    g_host.testVehicle = &TestVehicleNow;
    g_host.gameId = [] { return game::CurrentInfo().sdkId; };
    g_host.setVrHeadOffset = [](const double offset[6]) {
        if (!vr::HookOpenVrPoses()) return false;
        vr::SetPoseOffset(offset);
        return true;
    };
}

} // namespace

void TryAttachDevExtension() {
    if (g_extension.load()) return;
    HMODULE dev = GetModuleHandleW(L"RealisticRainDev.dll");
    if (!dev) return;
    const auto attach = reinterpret_cast<RRDevAttachFn>(GetProcAddress(dev, "RealisticRainDev_Attach"));
    if (!attach || !ImGui::GetCurrentContext()) return; // the overlay's ImGui comes with the device: try again later
    BuildHost();
    const RRDevExtension* ext = attach(&g_host);
    if (!ext || ext->version != kRRDevApiVersion) {
        LogWarn("RealisticRainDev.dll found but not attached (its interface version differs from {})", kRRDevApiVersion);
        return;
    }
    g_injector = {ext->mouseActive, ext->mouseState, ext->mouseData};
    if (ext->mouseActive && ext->mouseState && ext->mouseData) hooks::SetMouseInjector(&g_injector);
    g_extension.store(ext);
    LogInfo("Developer tools attached (RealisticRainDev.dll)");
}

void DetachDevExtension() {
    const RRDevExtension* ext = g_extension.exchange(nullptr);
    if (!ext) return;
    hooks::SetMouseInjector(nullptr);
    if (ext->detach) ext->detach();
    std::lock_guard lock(g_taskMutex);
    g_tasks.clear();
}

const RRDevExtension* DevExtension() { return g_extension.load(); }

void SetDevOverride(int which, double value) { SetOverride(which, value); }

void RunDevFrame(double dt) {
    if (const RRDevExtension* ext = g_extension.load(); ext && ext->frame) ext->frame(dt);
}

const char* DevStatus() {
    const RRDevExtension* ext = g_extension.load();
    return ext && ext->status ? ext->status() : nullptr;
}

void RunDevGameThreadTasks() {
    std::vector<std::pair<void (*)(void*), void*>> tasks;
    {
        std::lock_guard lock(g_taskMutex);
        tasks.swap(g_tasks);
    }
    for (const auto& [fn, user] : tasks) fn(user);
}

} // namespace rr
