#include "dev/game_catalog.h"

#include <windows.h>

#include <atomic>
#include <exception>
#include <filesystem>
#include <mutex>
#include <string>

#include "dev/dev_host.h"
#include "game/game_info.h"
#include "game/mod_device.h"
#include "utils/worker.h"

namespace rr::dev {
namespace {

std::mutex g_mutex; // g_scan
std::shared_ptr<const game::GameVehicleScan> g_scan;
// Made on first use and never deleted: its thread is ended by StopGameVehicles (detach), not by a static destructor.
std::atomic<BackgroundWorker*> g_worker{nullptr};
std::atomic<bool> g_started{false}, g_stopped{false};

std::string Utf8(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

// The game's root folder: from this DLL's own path (<root>\bin\win_x64\plugins\RealisticRainDev.dll), else the executable's.
std::filesystem::path GameRoot() {
    auto pathOf = [](HMODULE module) {
        wchar_t buf[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(module, buf, static_cast<DWORD>(std::size(buf)));
        return n ? std::filesystem::path(std::wstring(buf, n)) : std::filesystem::path();
    };
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&GameRoot), &self);
    std::filesystem::path root = self ? game::GameRootFromModulePath(pathOf(self)) : std::filesystem::path();
    if (root.empty()) root = game::GameRootFromModulePath(pathOf(nullptr));
    return root;
}

// On the worker: the archives listed and scanned, the result published and logged.
void ScanJob() {
    std::shared_ptr<game::GameVehicleScan> scan;
    try {
        const std::filesystem::path root = GameRoot();
        if (root.empty()) {
            LogWarn("Game vehicles: the game's folder was not found from the module paths");
            scan = std::make_shared<game::GameVehicleScan>();
            scan->notes.push_back("the game's folder was not found");
        } else {
            const std::vector<std::string> archives = game::ListVehicleArchives(root);
            const std::filesystem::path locale = root / L"locale.scs";
            std::error_code ec;
            const std::string localeDevice = std::filesystem::exists(locale, ec) ? Utf8(locale) : std::string();
            scan = std::make_shared<game::GameVehicleScan>(game::ScanGameVehicles(archives, localeDevice, &game::OpenModDevice));
            int opened = 0;
            for (const game::ArchiveScanInfo& a : scan->archives) opened += a.error.empty() ? 1 : 0;
            LogInfo("Game vehicles: {} ({}): {} archives ({} opened), {} trucks and {} cars, {} ready configurations, names from the game's locale: {} ({} strings), "
                    "{:.1f} ms",
                    game::CurrentInfo().displayName, Utf8(root), scan->archives.size(), opened, scan->Trucks(), scan->Cars(), scan->Configs(),
                    scan->localeLoaded ? "yes" : "no", scan->localeStrings, scan->scanMs);
            for (const game::ArchiveScanInfo& a : scan->archives)
                if (a.trucks + a.cars > 0 || !a.error.empty())
                    LogInfo("Game vehicles: {} ({}, {} entries): {} trucks, {} cars, {} configurations, {:.1f} ms{}{}", a.name, a.kind, a.entries, a.trucks, a.cars,
                            a.configs, a.ms, a.error.empty() ? "" : "; not opened: ", a.error);
            if (!scan->localeLoaded) LogWarn("Game vehicles: the game's names were not read ({}): tidied model keys are shown", scan->localeWhy);
            for (const std::string& n : scan->notes) LogInfo("Game vehicles: {}", n);
        }
    } catch (const std::exception& e) {
        LogWarn("Game vehicles: scan failed: {}", e.what());
        scan = std::make_shared<game::GameVehicleScan>();
        scan->notes.push_back(std::string("scan failed: ") + e.what());
    }
    std::lock_guard lock(g_mutex);
    g_scan = std::move(scan);
}

} // namespace

std::shared_ptr<const game::GameVehicleScan> GameVehicles() {
    std::lock_guard lock(g_mutex);
    return g_scan;
}

void PollGameVehicles() {
    if (g_stopped.load() || g_started.load()) return;
    BackgroundWorker* w = g_worker.load();
    if (!w) {
        w = new BackgroundWorker("game vehicles");
        g_worker.store(w);
    }
    if (w->Busy() || w->Faulted()) return;
    if (w->TryRun([] { ScanJob(); })) g_started.store(true);
}

bool GameVehiclesBusy() {
    const BackgroundWorker* w = g_worker.load();
    return w && w->Busy();
}

bool GameVehiclesFaulted() {
    const BackgroundWorker* w = g_worker.load();
    return w && w->Faulted();
}

void StopGameVehicles() {
    g_stopped.store(true);
    if (BackgroundWorker* w = g_worker.load()) w->Stop();
}

} // namespace rr::dev
