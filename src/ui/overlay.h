#pragma once
// Dear ImGui overlay (own ImGui context, DX11 + Win32 backends) drawn on the game's back buffer.

#include <d3d11.h>
#include <windows.h>

#include <atomic>
#include <functional>

#include "hooks/input_hooks.h"

struct ImGuiContext;

namespace rr::ui {

class Overlay {
public:
    // dpiScale > 0 replaces the DPI scale of the window's monitor (tools/panel_preview renders other screens offline).
    bool Init(HWND hwnd, ID3D11Device* device, ID3D11DeviceContext* context, float dpiScale = 0.0f);
    void Shutdown();
    // The panel moves to another device (the plugin's own move to the device the game draws on): the renderer side lets go
    // of the one it has, on the thread that drew with it, and starts on the new one, on the thread that will draw. ImGui's
    // own textures are made again there as they are next used. Nothing is rendered in between.
    void ReleaseDevice();
    bool UseDevice(ID3D11Device* device, ID3D11DeviceContext* context);
    bool Initialized() const { return ctx_ != nullptr; }

    bool IsOpen() const { return open_.load(std::memory_order_relaxed); }
    void SetOpen(bool open);
    void Toggle() { SetOpen(!IsOpen()); }

    // Builds and renders one ImGui frame into `target` when the panel is open or `alwaysDraw` content exists.
    void Render(ID3D11RenderTargetView* target, UINT width, UINT height, const std::function<void()>& drawContent,
                bool alwaysDraw);

    // WndProc hook entry: returns true when the message must not reach the game.
    bool HandleWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* result);
    // DirectInput mouse deltas (used when the game keeps the OS cursor locked).
    void OnDirectInputMouse(const hooks::MouseSample& sample);

private:
    ImGuiContext* ctx_ = nullptr;
    bool hasDevice_ = false; // the DX11 renderer side is up (ReleaseDevice / UseDevice)
    HWND hwnd_ = nullptr;
    std::atomic<bool> open_{false};
    // Virtual cursor fed by DirectInput deltas when no WM_MOUSEMOVE arrives.
    std::atomic<long> virtualX_{0}, virtualY_{0};
    std::atomic<bool> diButtons_[3] = {};
    std::atomic<long> diWheel_{0};
    std::atomic<unsigned long long> lastWmMouseTick_{0};
    std::atomic<unsigned long long> lastDiMouseTick_{0};
    bool prevDiButtons_[3] = {};
    POINT lastOsCursor_{-1, -1};
    float dpiMultiplier_ = 0.0f; // Init's dpiScale: an extra factor on the panel scale (tools/panel_preview)
    float appliedScale_ = 0.0f;  // the panel scale the current style was built for
};

} // namespace rr::ui
