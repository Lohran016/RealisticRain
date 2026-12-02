#pragma once
// Diagnoses stalls of the game's render thread (the thread that presents; in ETS2 also the main thread). When no
// frame has been presented for a few seconds - an exit that takes long, a loading hang - it samples that thread's call
// stack (in-process: suspend, unwind, resume) and logs it as module+offset, together with the number of hooked D3D11
// calls still arriving. A slow exit or a hang can then be attributed without attaching a debugger.

#include <windows.h>

#include <atomic>
#include <thread>

namespace rr {

class HangWatchdog {
public:
    void Start(DWORD renderThreadId);
    void Stop();
    void Heartbeat() { lastBeat_.store(GetTickCount64(), std::memory_order_relaxed); }

private:
    void Run();
    void SampleAndLog(ULONGLONG stalledMs, bool allThreads);

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<ULONGLONG> lastBeat_{0};
    DWORD tid_ = 0;
};

} // namespace rr
