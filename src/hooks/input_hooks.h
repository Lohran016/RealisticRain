#pragma once
// Input plumbing for the overlay:
//  - WndProc subclass of the game window (feeds Dear ImGui, swallows input while the panel is open)
//  - DirectInput 8 GetDeviceState/GetDeviceData hooks (ETS2 reads keyboard and mouse through DirectInput, so this
//    is the only way to stop the truck from steering while the user drags a slider)

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace rr::hooks {

struct MouseSample {
    long dx = 0, dy = 0, wheel = 0;
    bool buttons[3] = {};
};

struct InputCallbacks {
    // Return true to swallow the message (the game never sees it). *result is returned to Windows.
    bool (*onWndProc)(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* result) = nullptr;
    // DirectInput mouse state read by the game this frame (delivered before it is neutralised when blocked).
    void (*onDirectInputMouse)(const MouseSample& sample) = nullptr;
};

bool InstallWndProc(HWND hwnd, const InputCallbacks& callbacks);
// Restores the original WndProc. Returns false when another module subclassed the window after us; in that case
// the plugin keeps its DLL pinned in memory so the chain never points to unloaded code.
bool RestoreWndProc();
bool InstallDirectInputHooks();

// While blocked, DirectInput returns a neutral mouse to the game (the panel is open: it is used with the mouse). The keyboard
// stays the game's - its console, the driving keys (the user, 2026-11-12) - except while a hotkey is being changed
// (SetGameKeyboardBlocked). A game controller (a wheel, a joystick, a gamepad) is never held.
void SetGameInputBlocked(bool blocked);
bool IsGameInputBlocked();
void SetGameKeyboardBlocked(bool blocked);
// Hides one keyboard key (DIK scan code) from the game until it is released (used for the hotkey's main key).
void SuppressKeyUntilReleased(std::uint8_t dikScanCode);
// The developer DLL's mouse input given to the game (src/core/dev_api.h, RealisticRainDev.dll; null without it): while the
// game has the input, its DirectInput mouse reads pass through these. Players never have one.
struct MouseInjector {
    bool (*active)();
    void (*state)(void* diMouseState, unsigned size);
    unsigned (*data)(void* records, unsigned recordSize, unsigned count, unsigned capacity);
};
void SetMouseInjector(const MouseInjector* injector);

// Diagnostics: how the game reads its devices (shown in the Debug tab).
struct DirectInputCounters {
    std::atomic<unsigned long long> keyboardStateCalls{0};
    std::atomic<unsigned long long> mouseStateCalls{0};
    std::atomic<unsigned long long> otherStateCalls{0};
    std::atomic<unsigned long long> dataCalls{0};
    std::atomic<unsigned long long> blockedCalls{0};
};
const DirectInputCounters& Counters();

} // namespace rr::hooks
