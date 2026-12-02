#include "debug/hang_watchdog.h"

#include <tlhelp32.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <string>

#include "hooks/d3d11_hooks.h"
#include "hooks/dxgi_hooks.h"
#include "utils/log.h"
#include "utils/seh.h"

namespace rr {
namespace {

constexpr ULONGLONG kStallMs = 3000;   // no Present for this long counts as a stall
constexpr ULONGLONG kSampleEveryMs = 4000;
constexpr int kMaxSamples = 24;
constexpr size_t kStackCopy = 48 * 1024;

// Is `addr` a plausible return address: inside readable code of a loaded image, right after a call instruction?
bool LooksLikeReturnAddress(DWORD64 addr) {
    if (addr < 0x10000) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(addr - 8), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    if (!(mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    if (mbi.Type != MEM_IMAGE) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(addr);
    if (p[-5] == 0xE8) return true;                                              // call rel32
    if (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10) return true;                    // call [rip+disp32] / [reg+disp32]
    if (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) return true;                    // call [reg+disp8]
    if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) return true;                    // call reg
    if (p[-3] == 0x41 && p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) return true;   // call r8..r15
    return false;
}

std::string Describe(DWORD64 addr) {
    HMODULE mod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(addr), &mod) &&
        mod) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(mod, path, MAX_PATH);
        const char* base = std::strrchr(path, '\\');
        return std::format("{}+{:#x}", base ? base + 1 : path, addr - reinterpret_cast<DWORD64>(mod));
    }
    return std::format("{:#x}", addr);
}

// Probable call stack of another thread of this process: instruction pointer plus the return addresses found on the
// top of its stack. While the thread is suspended only its registers and stack are copied (no allocation, no lock the
// suspended thread could be holding); everything else happens after it runs again.
std::string SampleThreadStack(DWORD tid, int maxFrames) {
    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!h) return "(no access)";
    static unsigned char stackCopy[kStackCopy];
    size_t copied = 0;
    DWORD64 rip = 0, rsp = 0;
    if (SuspendThread(h) != static_cast<DWORD>(-1)) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(h, &ctx)) {
            rip = ctx.Rip;
            rsp = ctx.Rsp;
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<const void*>(rsp), &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT) {
                const DWORD64 end = reinterpret_cast<DWORD64>(mbi.BaseAddress) + mbi.RegionSize;
                copied = static_cast<size_t>(std::min<DWORD64>(kStackCopy, end - rsp));
                std::memcpy(stackCopy, reinterpret_cast<const void*>(rsp), copied);
            }
        }
        ResumeThread(h);
    }
    CloseHandle(h);
    std::string frames = Describe(rip);
    int found = 0;
    for (size_t off = 0; off + 8 <= copied && found < maxFrames; off += 8) {
        DWORD64 v;
        std::memcpy(&v, stackCopy + off, 8);
        if (!LooksLikeReturnAddress(v)) continue;
        frames += " < " + Describe(v);
        ++found;
    }
    return frames;
}

std::string ThreadName(DWORD tid) {
    using GetDescFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    static const auto getDesc = reinterpret_cast<GetDescFn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    std::string name;
    HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    if (!h) return name;
    PWSTR w = nullptr;
    if (getDesc && SUCCEEDED(getDesc(h, &w)) && w) {
        char buf[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
        name = buf;
        LocalFree(w);
    }
    CloseHandle(h);
    return name;
}

} // namespace

void HangWatchdog::Start(DWORD renderThreadId) {
    if (thread_.joinable()) return;
    tid_ = renderThreadId;
    stop_.store(false);
    Heartbeat();
    thread_ = std::thread([this] { Run(); });
}

void HangWatchdog::Stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
}

void HangWatchdog::Run() {
    ULONGLONG nextSample = 0;
    int samples = 0;
    while (!stop_.load()) {
        Sleep(250);
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG stalled = now - lastBeat_.load(std::memory_order_relaxed);
        if (stalled < kStallMs) {
            samples = 0;
            nextSample = 0;
            continue;
        }
        if (samples >= kMaxSamples || now < nextSample) continue;
        // Diagnostics only: a fault while reading another thread's stack ends the watchdog, never the game.
        if (!GuardedInvoke([&] { SampleAndLog(stalled, samples == 1); })) {
            LogError("Exception in the hang watchdog; it is off for this session");
            return;
        }
        ++samples;
        nextSample = now + kSampleEveryMs;
    }
}

void HangWatchdog::SampleAndLog(ULONGLONG stalledMs, bool allThreads) {
    static std::uint64_t lastCalls = 0;
    const std::uint64_t calls = hooks::ContextCallCount();
    LogInfo("Render thread has not presented for {:.1f} s ({} hooked D3D11 calls since the last sample, constant scan {}); stack: {}", stalledMs / 1000.0,
            calls - lastCalls, hooks::ConstantScanningEnabled() ? "on" : "off", SampleThreadStack(tid_, 28));
    lastCalls = calls;
    // (calls going on and no Present: the game presents past the hook - who holds the Present function now)
    if (allThreads) LogInfo("No Present while drawing: {}", hooks::DescribePresentEntry());
    if (!allThreads) return;
    // Once per stall: every other thread, to find the one the render thread is waiting for.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    int n = 0;
    for (BOOL ok = Thread32First(snap, &te); ok && n < 160; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self || te.th32ThreadID == tid_) continue;
        ++n;
        LogInfo("  thread {} '{}': {}", te.th32ThreadID, ThreadName(te.th32ThreadID), SampleThreadStack(te.th32ThreadID, 10));
    }
    CloseHandle(snap);
}

} // namespace rr
