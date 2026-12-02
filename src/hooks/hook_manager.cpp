#include "hooks/hook_manager.h"

#include <windows.h>

#include <MinHook.h>

#include <mutex>
#include <string>
#include <vector>

#include "utils/log.h"

namespace rr::hooks {

std::atomic<int> g_inFlight{0};

namespace {
struct Entry {
    void* target;
    std::string name;
};
std::mutex g_mutex;
std::vector<Entry> g_hooks;
bool g_initialized = false;
bool g_batch = false;
std::vector<void*> g_queued; // created in this batch, not switched on yet
} // namespace

void BeginBatch() {
    std::lock_guard lock(g_mutex);
    g_batch = true;
    g_queued.clear();
}

void EndBatch() {
    std::lock_guard lock(g_mutex);
    g_batch = false;
    if (g_queued.empty() || !g_initialized) return;
    const MH_STATUS s = MH_ApplyQueued();
    if (s != MH_OK) {
        // One by one then: a hook that stays off is a method never seen.
        LogWarn("MH_ApplyQueued failed ({}): switching {} hooks on one by one", MH_StatusToString(s), g_queued.size());
        for (void* target : g_queued) {
            const MH_STATUS e = MH_EnableHook(target);
            if (e != MH_OK && e != MH_ERROR_ENABLED) LogError("MH_EnableHook({}) failed: {}", target, MH_StatusToString(e));
        }
    }
    g_queued.clear();
}

bool Initialize() {
    std::lock_guard lock(g_mutex);
    if (g_initialized) return true;
    const MH_STATUS s = MH_Initialize();
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
        LogError("MinHook initialisation failed: {}", MH_StatusToString(s));
        return false;
    }
    g_initialized = true;
    return true;
}

bool Install(void* target, void* detour, void** original, const char* name) {
    std::lock_guard lock(g_mutex);
    if (!g_initialized || !target) {
        LogError("Hook '{}' not installed: {}", name, target ? "MinHook not initialised" : "null target");
        return false;
    }
    MH_STATUS s = MH_CreateHook(target, detour, original);
    if (s != MH_OK) {
        LogError("MH_CreateHook({}) failed: {}", name, MH_StatusToString(s));
        return false;
    }
    s = g_batch ? MH_QueueEnableHook(target) : MH_EnableHook(target);
    if (s == MH_OK && g_batch) g_queued.push_back(target);
    if (s != MH_OK) {
        LogError("MH_EnableHook({}) failed: {}", name, MH_StatusToString(s));
        MH_RemoveHook(target);
        return false;
    }
    char mod[MAX_PATH];
    LogInfo("Hooked {} at {} ({})", name, target, ModuleNameOf(target, mod, sizeof(mod)));
    g_hooks.push_back({target, name});
    return true;
}

void DisableAll() {
    std::lock_guard lock(g_mutex);
    if (g_initialized) MH_DisableHook(MH_ALL_HOOKS);
}

void RemoveAll() {
    std::lock_guard lock(g_mutex);
    if (!g_initialized) return;
    // MinHook suspends other threads while restoring the original bytes, so no thread can be caught mid-patch.
    MH_DisableHook(MH_ALL_HOOKS);
    for (const auto& h : g_hooks) MH_RemoveHook(h.target);
    if (!g_hooks.empty()) LogInfo("Removed {} hooks", g_hooks.size());
    g_hooks.clear();
}

void Uninitialize() {
    RemoveAll();
    std::lock_guard lock(g_mutex);
    if (g_initialized) {
        MH_Uninitialize();
        g_initialized = false;
    }
}

bool WaitIdle(int timeoutMs) {
    const ULONGLONG start = GetTickCount64();
    while (g_inFlight.load(std::memory_order_acquire) > 0) {
        if (GetTickCount64() - start > static_cast<ULONGLONG>(timeoutMs)) return false;
        Sleep(1);
    }
    return true;
}

const char* ModuleNameOf(const void* address, char* buffer, unsigned size) {
    HMODULE mod = nullptr;
    if (size == 0) return "?";
    buffer[0] = '\0';
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &mod) &&
        GetModuleFileNameA(mod, buffer, size)) {
        return buffer;
    }
    strncpy_s(buffer, size, "?", _TRUNCATE);
    return buffer;
}

} // namespace rr::hooks
