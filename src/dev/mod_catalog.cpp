#include "dev/mod_catalog.h"

#include <windows.h>

#include <atomic>
#include <exception>
#include <mutex>
#include <string>

#include "dev/dev_host.h"
#include "game/game_log.h"
#include "game/mod_device.h"
#include "utils/worker.h"

namespace rr::dev {
namespace {

constexpr ULONGLONG kPollMs = 5000;

std::mutex g_mutex; // g_catalog
std::shared_ptr<const game::ModCatalog> g_catalog;
// Made on first use and never deleted: its thread is ended by StopModTrucks (detach), not by a static destructor.
std::atomic<BackgroundWorker*> g_worker{nullptr};
std::atomic<bool> g_force{false}, g_stopped{false};
ULONGLONG g_lastPoll = 0;  // render thread
std::string g_scannedKey;  // the worker's own: the mod set of the last scan
std::uint64_t g_scanCount = 0; // the worker's own: scans published so far (ModCatalog::scanId)

// What makes another mod set: a later profile selection, other devices.
std::string KeyOf(const game::ModLogState& s) {
    std::string key = std::to_string(s.selectionAt) + "|" + s.profile + "|" + std::to_string(s.poolPacks);
    for (const game::ActiveMod& m : s.mods) key += "|" + m.device;
    return key;
}

void Publish(std::shared_ptr<const game::ModCatalog> cat) {
    std::lock_guard lock(g_mutex);
    g_catalog = std::move(cat);
}

// On the worker: the log read, the mods scanned when their set changed (or `force`), the result published and logged.
void ScanJob(bool force) {
    try {
        const std::string text = ReadGameLog(0);
        const game::ModLogState state = game::ParseActiveMods(text);
        const std::string key = KeyOf(state);
        if (!force && key == g_scannedKey) return;
        auto cat = std::make_shared<game::ModCatalog>(game::BuildModCatalog(state, &game::OpenModDevice));
        if (text.empty()) cat->note = "game.log.txt not read";
        cat->scanId = ++g_scanCount;
        g_scannedKey = key;
        int withTrucks = 0;
        for (const game::ModEntry& m : cat->mods) withTrucks += m.scan.trucks.empty() ? 0 : 1;
        LogInfo("Mod trucks: profile '{}', {} active mods ({} with trucks), {} trucks in {} rows, {:.1f} ms{}{}", state.profile,
                cat->mods.size(), withTrucks, cat->Trucks(), cat->Rows(), cat->scanMs, cat->note.empty() ? "" : "; ", cat->note);
        for (const game::ModEntry& m : cat->mods) {
            if (!m.opened) {
                LogWarn("Mod trucks: '{}' not opened ({}): {}", m.mod.name, m.mod.device, m.openError);
                continue;
            }
            for (const game::ModTruck& t : m.scan.trucks) {
                int loadable = 0;
                for (const game::ModTruckConfig& c : t.configs) loadable += c.loadable ? 1 : 0;
                LogInfo("Mod trucks: '{}' ({}): {} ({} {}), {} ready configurations, {} loadable", m.mod.name, m.scan.kind, t.id, t.brand,
                        t.model, t.configs.size(), loadable);
            }
            for (const std::string& n : m.scan.notes) LogInfo("Mod trucks: '{}': {}", m.mod.name, n);
        }
        Publish(std::move(cat));
    } catch (const std::exception& e) {
        LogWarn("Mod trucks: scan failed: {}", e.what());
        auto cat = std::make_shared<game::ModCatalog>();
        cat->note = std::string("scan failed: ") + e.what();
        cat->scanId = ++g_scanCount;
        g_scannedKey.clear();
        Publish(std::move(cat));
    }
}

} // namespace

std::shared_ptr<const game::ModCatalog> ModTrucks() {
    std::lock_guard lock(g_mutex);
    return g_catalog;
}

void PollModTrucks() {
    if (g_stopped.load()) return;
    const ULONGLONG now = GetTickCount64();
    if (!g_force.load() && g_lastPoll != 0 && now - g_lastPoll < kPollMs) return;
    BackgroundWorker* w = g_worker.load();
    if (!w) {
        w = new BackgroundWorker("mod trucks");
        g_worker.store(w);
    }
    if (w->Busy() || w->Faulted()) return;
    const bool force = g_force.exchange(false);
    if (w->TryRun([force] { ScanJob(force); })) g_lastPoll = now;
    else if (force) g_force.store(true);
}

void RefreshModTrucks() { g_force.store(true); }

bool ModTrucksBusy() {
    const BackgroundWorker* w = g_worker.load();
    return w && w->Busy();
}

bool ModTrucksFaulted() {
    const BackgroundWorker* w = g_worker.load();
    return w && w->Faulted();
}

void StopModTrucks() {
    g_stopped.store(true);
    if (BackgroundWorker* w = g_worker.load()) w->Stop();
}

} // namespace rr::dev
