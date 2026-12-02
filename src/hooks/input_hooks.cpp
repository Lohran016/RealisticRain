#include "hooks/input_hooks.h"

#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "hooks/hook_manager.h"
#include "utils/log.h"

namespace rr::hooks {
namespace {

HWND g_hwnd = nullptr;
WNDPROC g_originalWndProc = nullptr;
InputCallbacks g_cb;
std::atomic<bool> g_blocked{false};     // the mouse (the panel is open)
std::atomic<bool> g_keysBlocked{false}; // the keyboard (a hotkey is being changed)
std::atomic<int> g_suppressedKey{-1};
std::atomic<const MouseInjector*> g_injector{nullptr}; // the developer DLL's (SetMouseInjector)
// When the panel gives the input back, whatever is still held - the Esc or the click that closed it - stays hidden from the
// game until released: with a device read as a state the game saw it pressed, and Esc opened its pause menu. Each flag is
// taken by the next read of its device; the held sets belong to the thread reading that device.
std::atomic<bool> g_releaseKeys{false}, g_releaseButtons{false};
bool g_heldKeys[256] = {};
bool g_heldButtons[4] = {};
int g_heldKeyCount = 0;
DirectInputCounters g_counters;

using GetDeviceStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8W*, DWORD, LPVOID);
using GetDeviceDataFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8W*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
SetCursorPosFn g_setCursorPos = nullptr;
ClipCursorFn g_clipCursor = nullptr;

LRESULT CALLBACK WndProcDetour(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    InFlight guard;
    LRESULT result = 0;
    if (g_cb.onWndProc && g_cb.onWndProc(hwnd, msg, wParam, lParam, &result)) return result;
    return CallWindowProcW(g_originalWndProc, hwnd, msg, wParam, lParam);
}

HRESULT FilterState(HRESULT hr, DWORD size, LPVOID data) {
    if (FAILED(hr) || !data) return hr;
    if (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2)) {
        g_counters.mouseStateCalls.fetch_add(1, std::memory_order_relaxed);
        if (g_blocked.load(std::memory_order_relaxed)) {
            const auto* m = static_cast<const DIMOUSESTATE*>(data);
            if (g_cb.onDirectInputMouse) {
                MouseSample s;
                s.dx = m->lX;
                s.dy = m->lY;
                s.wheel = m->lZ;
                for (int i = 0; i < 3; ++i) s.buttons[i] = (m->rgbButtons[i] & 0x80) != 0;
                g_cb.onDirectInputMouse(s);
            }
            std::memset(data, 0, size);
            g_counters.blockedCalls.fetch_add(1, std::memory_order_relaxed);
        } else {
            auto* m = static_cast<DIMOUSESTATE*>(data);
            if (const MouseInjector* inj = g_injector.load(std::memory_order_acquire)) inj->state(data, size);
            if (g_releaseButtons.exchange(false, std::memory_order_relaxed))
                for (int i = 0; i < 4; ++i) g_heldButtons[i] = (m->rgbButtons[i] & 0x80) != 0;
            for (int i = 0; i < 4; ++i) {
                if (!g_heldButtons[i]) continue;
                if (m->rgbButtons[i] & 0x80) m->rgbButtons[i] = 0;
                else g_heldButtons[i] = false;
            }
        }
    } else if (size == 256) {
        g_counters.keyboardStateCalls.fetch_add(1, std::memory_order_relaxed);
        auto* keys = static_cast<BYTE*>(data);
        if (g_keysBlocked.load(std::memory_order_relaxed)) {
            std::memset(keys, 0, 256);
            g_counters.blockedCalls.fetch_add(1, std::memory_order_relaxed);
        } else {
            const int sk = g_suppressedKey.load(std::memory_order_relaxed);
            if (sk >= 0) {
                if (keys[sk] & 0x80) keys[sk] = 0;
                else g_suppressedKey.store(-1, std::memory_order_relaxed);
            }
            if (g_releaseKeys.exchange(false, std::memory_order_relaxed)) {
                g_heldKeyCount = 0;
                for (int k = 0; k < 256; ++k) g_heldKeyCount += (g_heldKeys[k] = (keys[k] & 0x80) != 0) ? 1 : 0;
            }
            for (int k = 0; k < 256 && g_heldKeyCount > 0; ++k) {
                if (!g_heldKeys[k]) continue;
                if (keys[k] & 0x80) {
                    keys[k] = 0;
                } else {
                    g_heldKeys[k] = false;
                    --g_heldKeyCount;
                }
            }
        }
    } else {
        g_counters.otherStateCalls.fetch_add(1, std::memory_order_relaxed);
    }
    return hr;
}

// Buffered data: the device type is unknown here, so mouse-like objects (axes/buttons at DIMOFS_*) are told apart
// from keyboard scan codes by the caller's data format only indirectly; when blocked, everything is dropped.
HRESULT FilterData(HRESULT hr, DWORD objSize, LPDIDEVICEOBJECTDATA rgdod, LPDWORD inOut, DWORD flags, BYTE type, DWORD capacity) {
    if (FAILED(hr) || !inOut) return hr;
    g_counters.dataCalls.fetch_add(1, std::memory_order_relaxed);
    const bool isMouse = type == DI8DEVTYPE_MOUSE;
    const bool mouseHeld = g_blocked.load(std::memory_order_relaxed), keysHeld = g_keysBlocked.load(std::memory_order_relaxed);
    // (a device of no known kind: held while either is)
    const bool held = isMouse ? mouseHeld : (type == DI8DEVTYPE_KEYBOARD ? keysHeld : (mouseHeld || keysHeld));
    if (held) {
        if (isMouse && rgdod && g_cb.onDirectInputMouse && !(flags & DIGDD_PEEK)) {
            MouseSample s;
            for (DWORD r = 0; r < *inOut; ++r) {
                const auto* e = reinterpret_cast<const DIDEVICEOBJECTDATA*>(reinterpret_cast<const BYTE*>(rgdod) + r * objSize);
                if (e->dwOfs == DIMOFS_X) s.dx += static_cast<LONG>(e->dwData);
                else if (e->dwOfs == DIMOFS_Y) s.dy += static_cast<LONG>(e->dwData);
                else if (e->dwOfs == DIMOFS_Z) s.wheel += static_cast<LONG>(e->dwData);
                else if (e->dwOfs >= DIMOFS_BUTTON0 && e->dwOfs <= DIMOFS_BUTTON2) s.buttons[e->dwOfs - DIMOFS_BUTTON0] = (e->dwData & 0x80) != 0;
            }
            g_cb.onDirectInputMouse(s);
        }
        if (*inOut) g_counters.blockedCalls.fetch_add(1, std::memory_order_relaxed);
        *inOut = 0;
        return hr;
    }
    // The developer DLL's records appended, when the caller's buffer has room (capacity: the count it passed in).
    if (const MouseInjector* inj = g_injector.load(std::memory_order_acquire); inj && isMouse && rgdod && !(flags & DIGDD_PEEK))
        *inOut = inj->data(rgdod, objSize, *inOut, capacity);
    const int sk = g_suppressedKey.load(std::memory_order_relaxed);
    if (sk >= 0 && rgdod && !isMouse) {
        DWORD w = 0;
        for (DWORD r = 0; r < *inOut; ++r) {
            const auto* e = reinterpret_cast<const DIDEVICEOBJECTDATA*>(reinterpret_cast<const BYTE*>(rgdod) + r * objSize);
            if (static_cast<int>(e->dwOfs) == sk) {
                if (!(e->dwData & 0x80)) g_suppressedKey.store(-1, std::memory_order_relaxed);
                continue;
            }
            if (w != r) std::memmove(reinterpret_cast<BYTE*>(rgdod) + w * objSize, e, objSize);
            ++w;
        }
        *inOut = w;
    }
    return hr;
}

// The kind of a device the game reads (DI8DEVTYPE_*, 0 when it does not say), asked of the device itself.
BYTE DeviceType(IDirectInputDevice8W* dev) {
    DIDEVCAPS caps{sizeof(DIDEVCAPS)};
    if (FAILED(dev->GetCapabilities(&caps))) return 0;
    return static_cast<BYTE>(GET_DIDEVICE_TYPE(caps.dwDevType));
}

// One detour pair per distinct target address (a proxy dinput8.dll, the Steam overlay and the system dinput8.dll can
// each own a different implementation); each slot keeps its own trampoline.
template <int N>
struct DiSlot {
    static inline GetDeviceStateFn state = nullptr;
    static inline GetDeviceDataFn data = nullptr;
    static HRESULT STDMETHODCALLTYPE State(IDirectInputDevice8W* d, DWORD size, LPVOID p) {
        InFlight guard;
        return FilterState(state(d, size, p), size, p);
    }
    static HRESULT STDMETHODCALLTYPE Data(IDirectInputDevice8W* d, DWORD objSize, LPDIDEVICEOBJECTDATA rgdod, LPDWORD inOut, DWORD flags) {
        InFlight guard;
        const DWORD capacity = inOut ? *inOut : 0;
        const HRESULT hr = data(d, objSize, rgdod, inOut, flags);
        const MouseInjector* inj = g_injector.load(std::memory_order_acquire);
        const bool blocked = g_blocked.load(std::memory_order_relaxed) || g_keysBlocked.load(std::memory_order_relaxed);
        const bool wantKind = blocked || (inj && inj->active()) || g_suppressedKey.load(std::memory_order_relaxed) >= 0;
        const BYTE type = wantKind ? DeviceType(d) : 0;
        // A game controller - a wheel with its pedals and shifter, a joystick, a gamepad - is never held: the panel takes the
        // keyboard and the mouse only, and the truck goes on being driven while it is open (a player, 2026-11-12: the wheel
        // stopped answering while the panel or its compact bar was open - every device's buffered data was dropped then).
        if (type != 0 && type != DI8DEVTYPE_MOUSE && type != DI8DEVTYPE_KEYBOARD) return hr;
        return FilterData(hr, objSize, rgdod, inOut, flags, type, capacity);
    }
};

struct SlotDef {
    void* stateDetour;
    void** stateOriginal;
    void* dataDetour;
    void** dataOriginal;
};
template <int N>
SlotDef MakeSlot() {
    return {reinterpret_cast<void*>(&DiSlot<N>::State), reinterpret_cast<void**>(&DiSlot<N>::state), reinterpret_cast<void*>(&DiSlot<N>::Data),
            reinterpret_cast<void**>(&DiSlot<N>::data)};
}

BOOL WINAPI SetCursorPosDetour(int x, int y) {
    InFlight guard;
    if (g_blocked.load(std::memory_order_relaxed)) return TRUE; // keep the cursor where the user moved it
    return g_setCursorPos(x, y);
}

BOOL WINAPI ClipCursorDetour(const RECT* rect) {
    InFlight guard;
    if (g_blocked.load(std::memory_order_relaxed)) return g_clipCursor(nullptr);
    return g_clipCursor(rect);
}

} // namespace

bool InstallWndProc(HWND hwnd, const InputCallbacks& callbacks) {
    g_cb = callbacks;
    g_hwnd = hwnd;
    SetLastError(0);
    g_originalWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcDetour)));
    if (!g_originalWndProc && GetLastError() != 0) {
        LogError("SetWindowLongPtr(GWLP_WNDPROC) failed ({})", GetLastError());
        g_hwnd = nullptr;
        return false;
    }
    LogInfo("Subclassed game window {:#x}", reinterpret_cast<std::uintptr_t>(hwnd));
    return true;
}

bool RestoreWndProc() {
    if (!g_hwnd || !g_originalWndProc) return true;
    const auto current = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(g_hwnd, GWLP_WNDPROC));
    if (current != &WndProcDetour) {
        LogWarn("Another module subclassed the game window after the plugin; keeping the plugin pinned in memory");
        g_cb.onWndProc = nullptr; // become a pure pass-through
        return false;
    }
    SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_originalWndProc));
    g_hwnd = nullptr;
    return true;
}

bool InstallDirectInputHooks() {
    // Candidate DirectInput implementations: the module the game resolves "dinput8.dll" to (a proxy in the game folder
    // when present) and the system one. Their device vtables may point to different code (wrappers, overlay hooks).
    std::vector<HMODULE> modules;
    if (HMODULE h = GetModuleHandleW(L"dinput8.dll")) modules.push_back(h);
    wchar_t sysDir[MAX_PATH];
    GetSystemDirectoryW(sysDir, MAX_PATH);
    if (HMODULE h = LoadLibraryW((std::wstring(sysDir) + L"\\dinput8.dll").c_str())) {
        if (modules.empty() || modules[0] != h) modules.push_back(h);
    }
    using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    std::vector<std::pair<void*, void*>> targets; // (GetDeviceState, GetDeviceData)
    for (HMODULE mod : modules) {
        auto create = reinterpret_cast<CreateFn>(GetProcAddress(mod, "DirectInput8Create"));
        if (!create) continue;
        IDirectInput8W* di = nullptr;
        if (FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&di), nullptr)) || !di) continue;
        for (const GUID* g : {&GUID_SysKeyboard, &GUID_SysMouse}) {
            IDirectInputDevice8W* dev = nullptr;
            if (FAILED(di->CreateDevice(*g, &dev, nullptr)) || !dev) continue;
            void** vtbl = *reinterpret_cast<void***>(dev);
            bool known = false;
            for (const auto& t : targets)
                if (t.first == vtbl[9] && t.second == vtbl[10]) known = true;
            if (!known) targets.emplace_back(vtbl[9], vtbl[10]);
            dev->Release();
        }
        di->Release();
    }
    const SlotDef slots[] = {MakeSlot<0>(), MakeSlot<1>(), MakeSlot<2>(), MakeSlot<3>()};
    int installed = 0;
    std::vector<void*> hookedState, hookedData;
    for (size_t i = 0; i < targets.size() && i < std::size(slots); ++i) {
        const auto& [stateFn, dataFn] = targets[i];
        bool dupState = false, dupData = false;
        for (void* p : hookedState) dupState |= p == stateFn;
        for (void* p : hookedData) dupData |= p == dataFn;
        if (!dupState && Install(stateFn, slots[i].stateDetour, slots[i].stateOriginal, "IDirectInputDevice8W::GetDeviceState")) {
            hookedState.push_back(stateFn);
            ++installed;
        }
        if (!dupData && Install(dataFn, slots[i].dataDetour, slots[i].dataOriginal, "IDirectInputDevice8W::GetDeviceData")) {
            hookedData.push_back(dataFn);
            ++installed;
        }
    }
    // The game keeps the cursor centred/clipped for mouse-look; while the panel is open it must be free.
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        Install(reinterpret_cast<void*>(GetProcAddress(user32, "SetCursorPos")), reinterpret_cast<void*>(&SetCursorPosDetour),
                reinterpret_cast<void**>(&g_setCursorPos), "user32!SetCursorPos");
        Install(reinterpret_cast<void*>(GetProcAddress(user32, "ClipCursor")), reinterpret_cast<void*>(&ClipCursorDetour),
                reinterpret_cast<void**>(&g_clipCursor), "user32!ClipCursor");
    }
    if (installed == 0) LogWarn("No DirectInput hook installed; game input cannot be blocked while the panel is open");
    return installed > 0;
}

void SetGameInputBlocked(bool blocked) {
    const bool was = g_blocked.exchange(blocked, std::memory_order_relaxed);
    if (was && !blocked) g_releaseButtons.store(true, std::memory_order_relaxed);
    if (blocked && g_clipCursor) g_clipCursor(nullptr);
}
bool IsGameInputBlocked() { return g_blocked.load(std::memory_order_relaxed); }
void SetGameKeyboardBlocked(bool blocked) {
    const bool was = g_keysBlocked.exchange(blocked, std::memory_order_relaxed);
    if (was && !blocked) g_releaseKeys.store(true, std::memory_order_relaxed); // (the key just assigned, still held)
}
void SuppressKeyUntilReleased(std::uint8_t dik) { g_suppressedKey.store(dik, std::memory_order_relaxed); }
void SetMouseInjector(const MouseInjector* injector) { g_injector.store(injector, std::memory_order_release); }
const DirectInputCounters& Counters() { return g_counters; }

} // namespace rr::hooks
