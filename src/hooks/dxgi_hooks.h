#pragma once
// IDXGISwapChain::Present / Present1 / ResizeBuffers / ResizeBuffers1 hooks.
// The function addresses are taken from a temporary WARP swapchain on a hidden window, so the plugin never has
// to create anything on the game's own device or replace any DLL.

#include <dxgi1_4.h>

#include <string>

namespace rr::hooks {

struct DxgiCallbacks {
    void (*beforePresent)(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags) = nullptr;
    void (*afterPresent)(IDXGISwapChain* swapChain, HRESULT result) = nullptr;
    void (*beforeResize)(IDXGISwapChain* swapChain) = nullptr;
    void (*afterResize)(IDXGISwapChain* swapChain, HRESULT result) = nullptr;
};

bool InstallDxgiHooks(const DxgiCallbacks& callbacks);

// What the hooked Present's first bytes are now and where a jump there leads (module+offset): for the log when the game stops
// presenting through the hook (another layer that patched the function after it, or put its bytes back).
std::string DescribePresentEntry();
// The same, and where the swap chain's method table's Present slot points now (when the hooks are in that table): for the log
// when no Present at all reaches the plugin while the game draws.
std::string DescribePresentPath();

} // namespace rr::hooks
