#pragma once
// MinHook wrapper with bookkeeping and an "in flight" counter so shutdown can wait until no thread is still
// executing plugin code inside a hook before the DLL is unloaded.

#include <atomic>

namespace rr::hooks {

bool Initialize();
// Creates and enables an inline hook. Returns false (and logs) on failure; the caller degrades gracefully.
bool Install(void* target, void* detour, void** original, const char* name);
// Several hooks at once: those installed between the two calls are switched on together when the batch ends. MinHook stops
// the process's other threads to switch a hook on; one at a time, the 23 context hooks froze a player's game for 2.1 s at its
// first frame (a log of 2026-11-10: about 90 ms a hook).
void BeginBatch();
void EndBatch();
// Disables and removes every hook (safe to call more than once).
void DisableAll(); // every hook off (the original code runs again); trampolines kept
void RemoveAll();
void Uninitialize();

// Every detour body is wrapped in an InFlight scope.
extern std::atomic<int> g_inFlight;
struct InFlight {
    InFlight() { g_inFlight.fetch_add(1, std::memory_order_acq_rel); }
    ~InFlight() { g_inFlight.fetch_sub(1, std::memory_order_acq_rel); }
    InFlight(const InFlight&) = delete;
    InFlight& operator=(const InFlight&) = delete;
};
// Waits until no detour is executing (or the timeout elapses). Returns true when idle.
bool WaitIdle(int timeoutMs);

// Returns the file name of the module that contains `address` ("?" when unknown); used to log who owns a vtable.
const char* ModuleNameOf(const void* address, char* buffer, unsigned size);

} // namespace rr::hooks
