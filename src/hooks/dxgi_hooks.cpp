#include "hooks/dxgi_hooks.h"

#include <d3d11.h>
#include <intrin.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>

#include <reshade.hpp>

#include "hooks/hook_manager.h"
#include "hooks/remote_probe.h"
#include "utils/log.h"
#include "utils/seh.h"

using Microsoft::WRL::ComPtr;

namespace rr::hooks {
namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);

PresentFn g_present = nullptr;
Present1Fn g_present1 = nullptr;
ResizeBuffersFn g_resize = nullptr;
ResizeBuffers1Fn g_resize1 = nullptr;
DxgiCallbacks g_cb;
const void* g_presentTarget = nullptr; // the Present function the hook was put on (DescribePresentEntry)
void** g_presentTable = nullptr;       // the swap chain's method table the hooks were put in, when they were (DescribePresentPath)

// A proxy swapchain may implement Present1 by calling Present (or the reverse); the plugin must run once per frame.
thread_local bool t_inPresent = false;
thread_local bool t_inResize = false;

// ---- The game's own swap chain (2026-11-18). A player's log (ReShade 6.8 with a "DLSS 5 Bridge" add-on, OptiScaler with
// FSR/XeSS frame generation, SnowyMoon): "No Present has reached the plugin in 600 game frames" - the game presented to a layer
// that shows the picture through a swap chain of its own, and the DXGI one hooked here never ran: no water, no menu. The
// factory's swap chain creation is hooked too, and the swap chain the game gets back (the outermost wrapper) has its Present,
// ResizeBuffers and their -1 variants hooked as well. They pass straight through while the game's frames reach the DXGI hooks
// (so a ReShade there still draws its effects before the plugin's menu, as before); after kTopAfterMisses frames in a row that
// did not, the plugin's work runs at the game's own swap chain instead ("top mode"), and back after kTopBackAfter that did.
struct TopTable {
    void** vt = nullptr;
    PresentFn present = nullptr;
    Present1Fn present1 = nullptr;
    ResizeBuffersFn resize = nullptr;
    ResizeBuffers1Fn resize1 = nullptr;
};
constexpr int kTopTables = 4;
TopTable g_top[kTopTables];
std::atomic<int> g_topCount{0};
std::atomic<bool> g_topMode{false};
bool g_topForced = false;                        // RR_TOP_PRESENT=1 (tests): top mode from the first frame
constexpr int kTopAfterMisses = 120, kTopBackAfter = 600;
int g_topMisses = 0, g_topHits = 0;              // (the game's render thread only)
thread_local bool t_bottomReached = false;       // the DXGI hook ran within the top Present on this thread
std::atomic<std::uint64_t> g_bottomCalls{0};    // the DXGI hooks' Presents, every thread (the ReShade path's decision)
bool g_reshadeAddon = false;                     // registered with a ReShade in the process: its events are the top path
thread_local bool t_inTop = false;               // a wrapper's Present1 calling its Present: decided once

const TopTable* TopOf(void* sc) {
    void** vt = *static_cast<void***>(sc);
    const int n = g_topCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_top[i].vt == vt) return &g_top[i];
    return nullptr;
}

// The factory's swap chain creation, per method table of factory (the system's, a proxy's).
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using CreateForCompositionFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
struct FactoryTable {
    void** vt = nullptr;
    CreateSwapChainFn create = nullptr;
    CreateForHwndFn forHwnd = nullptr;
    CreateForCompositionFn forComposition = nullptr;
};
constexpr int kFactoryTables = 4;
FactoryTable g_factories[kFactoryTables];
std::atomic<int> g_factoryCount{0};
thread_local int t_createDepth = 0; // a layer's creation calling another's: only the outermost is noted

const FactoryTable* FactoryOf(void* f) {
    void** vt = *static_cast<void***>(f);
    const int n = g_factoryCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_factories[i].vt == vt) return &g_factories[i];
    return nullptr;
}

bool PatchSlot(void** table, int slot, void* detour, void** original) {
    DWORD old = 0;
    if (!VirtualProtect(&table[slot], sizeof(void*), PAGE_READWRITE, &old)) return false;
    *original = table[slot];
    table[slot] = detour;
    VirtualProtect(&table[slot], sizeof(void*), old, &old);
    return true;
}

LogThrottle g_faultLog(10.0);

void SafeBeforePresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!g_cb.beforePresent) return;
    unsigned long code = 0;
    if (!GuardedInvoke([&] { g_cb.beforePresent(sc, sync, flags); }, &code) && g_faultLog.Allow())
        LogError("Exception {:#010x} in Present handler (caught; the failing subsystem will disable itself)", code);
}

void SafeAfterPresent(IDXGISwapChain* sc, HRESULT hr) {
    if (!g_cb.afterPresent) return;
    unsigned long code = 0;
    if (!GuardedInvoke([&] { g_cb.afterPresent(sc, hr); }, &code) && g_faultLog.Allow())
        LogError("Exception {:#010x} in post-Present handler", code);
}

HRESULT STDMETHODCALLTYPE PresentDetour(IDXGISwapChain* sc, UINT sync, UINT flags) {
    InFlight guard;
    t_bottomReached = true;
    g_bottomCalls.fetch_add(1, std::memory_order_relaxed);
    if (t_inPresent || (flags & DXGI_PRESENT_TEST) || g_topMode.load(std::memory_order_relaxed)) return g_present(sc, sync, flags);
    t_inPresent = true;
    SafeBeforePresent(sc, sync, flags);
    const HRESULT hr = g_present(sc, sync, flags);
    SafeAfterPresent(sc, hr);
    t_inPresent = false;
    return hr;
}

HRESULT STDMETHODCALLTYPE Present1Detour(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    InFlight guard;
    t_bottomReached = true;
    g_bottomCalls.fetch_add(1, std::memory_order_relaxed);
    if (t_inPresent || (flags & DXGI_PRESENT_TEST) || g_topMode.load(std::memory_order_relaxed)) return g_present1(sc, sync, flags, params);
    t_inPresent = true;
    SafeBeforePresent(sc, sync, flags);
    const HRESULT hr = g_present1(sc, sync, flags, params);
    SafeAfterPresent(sc, hr);
    t_inPresent = false;
    return hr;
}

void SafeResize(IDXGISwapChain* sc, bool before, HRESULT hr) {
    unsigned long code = 0;
    const bool ok = GuardedInvoke([&] {
        if (before && g_cb.beforeResize) g_cb.beforeResize(sc);
        if (!before && g_cb.afterResize) g_cb.afterResize(sc, hr);
    }, &code);
    if (!ok) LogError("Exception {:#010x} in ResizeBuffers handler", code);
}

HRESULT STDMETHODCALLTYPE ResizeBuffersDetour(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    InFlight guard;
    if (t_inResize || g_topMode.load(std::memory_order_relaxed)) return g_resize(sc, count, w, h, fmt, flags);
    t_inResize = true;
    SafeResize(sc, true, S_OK);
    const HRESULT hr = g_resize(sc, count, w, h, fmt, flags);
    SafeResize(sc, false, hr);
    t_inResize = false;
    return hr;
}

HRESULT STDMETHODCALLTYPE ResizeBuffers1Detour(IDXGISwapChain3* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags,
                                               const UINT* nodeMask, IUnknown* const* queues) {
    InFlight guard;
    if (t_inResize || g_topMode.load(std::memory_order_relaxed)) return g_resize1(sc, count, w, h, fmt, flags, nodeMask, queues);
    t_inResize = true;
    SafeResize(sc, true, S_OK);
    const HRESULT hr = g_resize1(sc, count, w, h, fmt, flags, nodeMask, queues);
    SafeResize(sc, false, hr);
    t_inResize = false;
    return hr;
}

// The top hooks. Not in top mode: straight through, noting whether the frame reached the DXGI hook below.
void TopDecide(IDXGISwapChain* sc) {
    if (g_topForced) return;
    if (!g_topMode.load(std::memory_order_relaxed)) {
        g_topMisses = t_bottomReached ? 0 : g_topMisses + 1;
        if (g_topMisses >= kTopAfterMisses) {
            g_topMode.store(true);
            g_topHits = 0;
            char mod[MAX_PATH];
            LogWarn("Present: {} frames in a row did not reach the DXGI swap chain hooked - another layer shows them through a swap chain of its "
                    "own (frame generation, a DLSS bridge). The water and the menu are drawn at the game's own swap chain from now on (its "
                    "method table in {}); a ReShade there draws its effects over the menu", kTopAfterMisses, ModuleNameOf(*reinterpret_cast<void***>(sc), mod, sizeof(mod)));
        }
    } else {
        g_topHits = t_bottomReached ? g_topHits + 1 : 0;
        if (g_topHits >= kTopBackAfter) {
            g_topMode.store(false);
            g_topMisses = 0;
            LogInfo("Present: the game's frames reach the DXGI swap chain hooked again ({} in a row): drawn there again", kTopBackAfter);
        }
    }
}

HRESULT STDMETHODCALLTYPE TopPresentDetour(IDXGISwapChain* sc, UINT sync, UINT flags) {
    InFlight guard;
    const TopTable* e = TopOf(sc);
    if (!e || !e->present) return DXGI_ERROR_INVALID_CALL; // (never: the detour is only in tables it knows)
    if (t_inPresent || t_inTop || g_reshadeAddon || (flags & DXGI_PRESENT_TEST)) return e->present(sc, sync, flags);
    t_bottomReached = false;
    t_inTop = true;
    const bool here = g_topMode.load(std::memory_order_relaxed);
    if (!here) {
        const HRESULT hr = e->present(sc, sync, flags);
        t_inTop = false;
        TopDecide(sc);
        return hr;
    }
    t_inPresent = true;
    SafeBeforePresent(sc, sync, flags);
    const HRESULT hr = e->present(sc, sync, flags);
    SafeAfterPresent(sc, hr);
    t_inPresent = false;
    t_inTop = false;
    TopDecide(sc);
    return hr;
}

HRESULT STDMETHODCALLTYPE TopPresent1Detour(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    InFlight guard;
    const TopTable* e = TopOf(sc);
    if (!e || !e->present1) return DXGI_ERROR_INVALID_CALL;
    if (t_inPresent || t_inTop || g_reshadeAddon || (flags & DXGI_PRESENT_TEST)) return e->present1(sc, sync, flags, params);
    t_bottomReached = false;
    t_inTop = true;
    const bool here = g_topMode.load(std::memory_order_relaxed);
    if (!here) {
        const HRESULT hr = e->present1(sc, sync, flags, params);
        t_inTop = false;
        TopDecide(sc);
        return hr;
    }
    t_inPresent = true;
    SafeBeforePresent(sc, sync, flags);
    const HRESULT hr = e->present1(sc, sync, flags, params);
    SafeAfterPresent(sc, hr);
    t_inPresent = false;
    t_inTop = false;
    TopDecide(sc);
    return hr;
}

HRESULT STDMETHODCALLTYPE TopResizeDetour(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    InFlight guard;
    const TopTable* e = TopOf(sc);
    if (!e || !e->resize) return DXGI_ERROR_INVALID_CALL;
    if (t_inResize || g_reshadeAddon || !g_topMode.load(std::memory_order_relaxed)) return e->resize(sc, count, w, h, fmt, flags);
    t_inResize = true;
    SafeResize(sc, true, S_OK);
    const HRESULT hr = e->resize(sc, count, w, h, fmt, flags);
    SafeResize(sc, false, hr);
    t_inResize = false;
    return hr;
}

HRESULT STDMETHODCALLTYPE TopResize1Detour(IDXGISwapChain3* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags, const UINT* nodeMask,
                                           IUnknown* const* queues) {
    InFlight guard;
    const TopTable* e = TopOf(sc);
    if (!e || !e->resize1) return DXGI_ERROR_INVALID_CALL;
    if (t_inResize || g_reshadeAddon || !g_topMode.load(std::memory_order_relaxed)) return e->resize1(sc, count, w, h, fmt, flags, nodeMask, queues);
    t_inResize = true;
    SafeResize(sc, true, S_OK);
    const HRESULT hr = e->resize1(sc, count, w, h, fmt, flags, nodeMask, queues);
    SafeResize(sc, false, hr);
    t_inResize = false;
    return hr;
}

// ---- ReShade's events (2026-11-18): with a ReShade in the process the plugin registers as one of its add-ons. ReShade sees the
// game's Present before any layer under it (frame generation, a DLSS bridge), and calls its add-ons whatever swap chain lies
// below - one made before the plugin was loaded too (the ETS2 swap chain is: the factory hooks above never see it made). The
// same decision as the wrapper's hooks: through while the game's frames reach the DXGI hooks; after kTopAfterMisses ReShade
// Presents in a row with none of them, the plugin's work runs in ReShade's events - the water and the menu drawn after
// ReShade's effects and overlay (reshade_present), as at the DXGI Present below, and the frame closed after the presentation
// (finish_present); a resize goes through destroy/init_swapchain.
thread_local IDXGISwapChain* t_rsSwapChain = nullptr; // this frame's, from the present event
thread_local bool t_rsDrawn = false;                  // the plugin's work ran for it (finish_present closes it)
bool g_rsEffectsSeen = false;                         // reshade_present fires here (effects or overlay on): drawn there
std::uint64_t g_rsLastBottom = 0;

IDXGISwapChain* NativeD3D11(reshade::api::swapchain* swapchain) {
    if (!swapchain || swapchain->get_device()->get_api() != reshade::api::device_api::d3d11) return nullptr;
    return reinterpret_cast<IDXGISwapChain*>(swapchain->get_native());
}

void RsDecide() {
    if (g_topForced) {
        g_topMode.store(true);
        return;
    }
    const std::uint64_t bottom = g_bottomCalls.load(std::memory_order_relaxed);
    const bool reached = bottom != g_rsLastBottom;
    g_rsLastBottom = bottom;
    if (!g_topMode.load(std::memory_order_relaxed)) {
        g_topMisses = reached ? 0 : g_topMisses + 1;
        if (g_topMisses >= kTopAfterMisses) {
            g_topMode.store(true);
            g_topHits = 0;
            LogWarn("Present: {} of ReShade's Presents in a row did not reach the DXGI swap chain hooked - a layer under ReShade shows the frames "
                    "through a swap chain of its own (frame generation, a DLSS bridge). The water and the menu are drawn in ReShade's events from "
                    "now on, after its effects", kTopAfterMisses);
        }
    } else {
        g_topHits = reached ? g_topHits + 1 : 0;
        if (g_topHits >= kTopBackAfter) {
            g_topMode.store(false);
            g_topMisses = 0;
            LogInfo("Present: the game's frames reach the DXGI swap chain hooked again ({} in a row): drawn there again", kTopBackAfter);
        }
    }
}

void RsDraw() {
    if (t_rsDrawn || !t_rsSwapChain) return;
    t_rsDrawn = true;
    t_inPresent = true; // (the DXGI hook, if the frame reaches it after all, passes straight through)
    SafeBeforePresent(t_rsSwapChain, 0, 0);
}

void OnRsPresent(reshade::api::command_queue*, reshade::api::swapchain* swapchain, const reshade::api::rect*, const reshade::api::rect*, uint32_t,
                 const reshade::api::rect*) {
    InFlight guard;
    IDXGISwapChain* sc = NativeD3D11(swapchain);
    if (!sc || t_inPresent) return;
    RsDecide();
    t_rsSwapChain = g_topMode.load(std::memory_order_relaxed) ? sc : nullptr;
    t_rsDrawn = false;
    if (t_rsSwapChain && !g_rsEffectsSeen) RsDraw(); // (no effects nor overlay: reshade_present will not come)
}

void OnRsEffectsDone(reshade::api::effect_runtime*) {
    InFlight guard;
    g_rsEffectsSeen = true;
    RsDraw();
}

void OnRsFinishPresent(reshade::api::command_queue*, reshade::api::swapchain*) {
    InFlight guard;
    if (!t_rsSwapChain) return;
    if (t_rsDrawn) {
        SafeAfterPresent(t_rsSwapChain, S_OK);
        t_inPresent = false;
    }
    t_rsSwapChain = nullptr;
    t_rsDrawn = false;
}

void OnRsDestroySwapChain(reshade::api::swapchain* swapchain, bool resize) {
    InFlight guard;
    IDXGISwapChain* sc = NativeD3D11(swapchain);
    if (!sc || !resize || t_inResize || !g_topMode.load(std::memory_order_relaxed)) return;
    t_inResize = true;
    SafeResize(sc, true, S_OK);
}

void OnRsInitSwapChain(reshade::api::swapchain* swapchain, bool resize) {
    InFlight guard;
    IDXGISwapChain* sc = NativeD3D11(swapchain);
    if (!sc || !resize || !t_inResize || !g_topMode.load(std::memory_order_relaxed)) return;
    SafeResize(sc, false, S_OK);
    t_inResize = false;
}

void InstallReShadeAddon() {
    HMODULE rs = nullptr;
    HMODULE mods[1024];
    DWORD bytes = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes))
        for (DWORD i = 0; i < bytes / sizeof(HMODULE) && !rs; ++i)
            if (GetProcAddress(mods[i], "ReShadeRegisterAddon") && GetProcAddress(mods[i], "ReShadeRegisterEvent")) rs = mods[i];
    if (!rs) return;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&InstallReShadeAddon),
                       &self);
    char rsName[MAX_PATH];
    ModuleNameOf(reinterpret_cast<void*>(GetProcAddress(rs, "ReShadeRegisterAddon")), rsName, sizeof(rsName));
    if (!self || !reshade::register_addon(self, rs)) {
        LogInfo("ReShade ({}) did not take the plugin as an add-on (a build without add-on support, or an older API): the frames are drawn at the "
                "DXGI hooks only", rsName);
        return;
    }
    reshade::register_event<reshade::addon_event::present>(&OnRsPresent);
    reshade::register_event<reshade::addon_event::reshade_present>(&OnRsEffectsDone);
    reshade::register_event<reshade::addon_event::finish_present>(&OnRsFinishPresent);
    reshade::register_event<reshade::addon_event::destroy_swapchain>(&OnRsDestroySwapChain);
    reshade::register_event<reshade::addon_event::init_swapchain>(&OnRsInitSwapChain);
    g_reshadeAddon = true;
    LogInfo("Registered as a ReShade add-on ({}, API {}): its Presents are used when the game's frames stop reaching the DXGI hooks{}", rsName,
            RESHADE_API_VERSION, g_topForced ? " (RealisticRainTopPresent.flag: used from the first frame)" : "");
}

// A swap chain made through a hooked factory, by the outermost call: in the log (who made it, for which device, where its method
// table lies), and its methods hooked when it is not the DXGI one already hooked - the swap chain the game holds.
void NoteSwapChain(IDXGISwapChain* sc, IUnknown* device, const char* how, void* caller) {
    char callerMod[MAX_PATH], tableMod[MAX_PATH];
    ModuleNameOf(caller, callerMod, sizeof(callerMod));
    void** vt = *reinterpret_cast<void***>(sc);
    ModuleNameOf(vt, tableMod, sizeof(tableMod));
    DXGI_SWAP_CHAIN_DESC d{};
    sc->GetDesc(&d);
    ComPtr<ID3D11Device> d3d11;
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&d3d11)))) {
        LogInfo("Swap chain made by {} ({}, {}x{}) for a device that is not Direct3D 11 (a frame generation or upscaling layer's own, Direct3D 12): "
                "left alone, its method table in {}", callerMod, how, d.BufferDesc.Width, d.BufferDesc.Height, tableMod);
        return;
    }
    const bool dxgiOne = vt == g_presentTable || vt[8] == reinterpret_cast<void*>(&PresentDetour) || vt[8] == g_presentTarget;
    if (dxgiOne || TopOf(sc)) {
        LogInfo("Swap chain made by {} ({}, {}x{}): {} (its method table in {})", callerMod, how, d.BufferDesc.Width, d.BufferDesc.Height,
                dxgiOne ? "the DXGI one hooked - nothing more to do" : "its methods hooked already", tableMod);
        return;
    }
    const int n = g_topCount.load(std::memory_order_acquire);
    if (n >= kTopTables) return;
    TopTable& e = g_top[n];
    e.vt = vt;
    bool ok = PatchSlot(vt, 8, reinterpret_cast<void*>(&TopPresentDetour), reinterpret_cast<void**>(&e.present));
    ok = PatchSlot(vt, 13, reinterpret_cast<void*>(&TopResizeDetour), reinterpret_cast<void**>(&e.resize)) && ok;
    ComPtr<IDXGISwapChain1> sc1;
    if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc1))) && static_cast<void*>(sc1.Get()) == static_cast<void*>(sc))
        PatchSlot(vt, 22, reinterpret_cast<void*>(&TopPresent1Detour), reinterpret_cast<void**>(&e.present1));
    ComPtr<IDXGISwapChain3> sc3;
    if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3))) && static_cast<void*>(sc3.Get()) == static_cast<void*>(sc))
        PatchSlot(vt, 39, reinterpret_cast<void*>(&TopResize1Detour), reinterpret_cast<void**>(&e.resize1));
    g_topCount.store(n + 1, std::memory_order_release);
    if (g_topForced && ok && !g_reshadeAddon) g_topMode.store(true);
    LogInfo("Swap chain made by {} ({}, {}x{}): the game's own, a layer's wrapper (its method table in {}); its Present {} - used only when the "
            "game's frames stop reaching the DXGI hooks{}", callerMod, how, d.BufferDesc.Width, d.BufferDesc.Height, tableMod,
            ok ? "hooked as well" : "could not be hooked", g_topForced ? " (RR_TOP_PRESENT: used from the first frame)" : "");
}

HRESULT STDMETHODCALLTYPE CreateSwapChainDetour(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out) {
    const FactoryTable* e = FactoryOf(f);
    if (!e || !e->create) return DXGI_ERROR_INVALID_CALL;
    if (t_createDepth) return e->create(f, dev, desc, out);
    ++t_createDepth;
    const HRESULT hr = e->create(f, dev, desc, out);
    --t_createDepth;
    if (SUCCEEDED(hr) && out && *out) GuardedInvoke([&] { NoteSwapChain(*out, dev, "CreateSwapChain", _ReturnAddress()); });
    return hr;
}

HRESULT STDMETHODCALLTYPE CreateForHwndDetour(IDXGIFactory2* f, IUnknown* dev, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
                                              const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* output, IDXGISwapChain1** out) {
    const FactoryTable* e = FactoryOf(f);
    if (!e || !e->forHwnd) return DXGI_ERROR_INVALID_CALL;
    if (t_createDepth) return e->forHwnd(f, dev, hwnd, desc, fs, output, out);
    ++t_createDepth;
    const HRESULT hr = e->forHwnd(f, dev, hwnd, desc, fs, output, out);
    --t_createDepth;
    if (SUCCEEDED(hr) && out && *out) GuardedInvoke([&] { NoteSwapChain(*out, dev, "CreateSwapChainForHwnd", _ReturnAddress()); });
    return hr;
}

HRESULT STDMETHODCALLTYPE CreateForCompositionDetour(IDXGIFactory2* f, IUnknown* dev, const DXGI_SWAP_CHAIN_DESC1* desc, IDXGIOutput* output,
                                                     IDXGISwapChain1** out) {
    const FactoryTable* e = FactoryOf(f);
    if (!e || !e->forComposition) return DXGI_ERROR_INVALID_CALL;
    if (t_createDepth) return e->forComposition(f, dev, desc, output, out);
    ++t_createDepth;
    const HRESULT hr = e->forComposition(f, dev, desc, output, out);
    --t_createDepth;
    if (SUCCEEDED(hr) && out && *out) GuardedInvoke([&] { NoteSwapChain(*out, dev, "CreateSwapChainForComposition", _ReturnAddress()); });
    return hr;
}

// The factories the game's swap chain can come from: the one of the dxgi.dll in the game's folder when there is one (a proxy:
// ReShade, SnowyMoon - the module the game's own DXGI calls resolve to) and the system's. Only factories are made (no device:
// the remote probe's reason to stay away from devices does not apply); a table already hooked is not hooked twice.
void InstallFactoryHooks() {
    // (tests: RR_TOP_PRESENT=1, or a file RealisticRainTopPresent.flag beside the plugin - the game is started through Steam,
    // which does not pass the environment on)
    g_topForced = [] {
        char v[8] = {};
        if (GetEnvironmentVariableA("RR_TOP_PRESENT", v, sizeof(v)) > 0 && v[0] == '1') return true;
        HMODULE self = nullptr;
        wchar_t path[MAX_PATH] = {};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&InstallFactoryHooks), &self) ||
            !GetModuleFileNameW(self, path, MAX_PATH))
            return false;
        std::wstring flag(path);
        flag = flag.substr(0, flag.find_last_of(L"\\/") + 1) + L"RealisticRainTopPresent.flag";
        return GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES;
    }();
    InstallReShadeAddon();
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring local(exe);
    local = local.substr(0, local.find_last_of(L"\\/") + 1) + L"dxgi.dll";
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring system = std::wstring(sys) + L"\\dxgi.dll";
    for (const std::wstring& path : {local, system}) {
        HMODULE mod = GetModuleHandleW(path.c_str());
        if (!mod) continue;
        using CreateFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
        auto createFactory1 = reinterpret_cast<CreateFactory1Fn>(GetProcAddress(mod, "CreateDXGIFactory1"));
        ComPtr<IDXGIFactory1> factory;
        if (!createFactory1 || FAILED(createFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf())))) continue;
        if (FactoryOf(factory.Get())) continue;
        const int n = g_factoryCount.load(std::memory_order_acquire);
        if (n >= kFactoryTables) break;
        FactoryTable& e = g_factories[n];
        e.vt = *reinterpret_cast<void***>(factory.Get());
        bool ok = PatchSlot(e.vt, 10, reinterpret_cast<void*>(&CreateSwapChainDetour), reinterpret_cast<void**>(&e.create));
        ComPtr<IDXGIFactory2> f2;
        if (SUCCEEDED(factory.As(&f2)) && static_cast<void*>(f2.Get()) == static_cast<void*>(factory.Get())) {
            PatchSlot(e.vt, 15, reinterpret_cast<void*>(&CreateForHwndDetour), reinterpret_cast<void**>(&e.forHwnd));
            PatchSlot(e.vt, 24, reinterpret_cast<void*>(&CreateForCompositionDetour), reinterpret_cast<void**>(&e.forComposition));
        }
        g_factoryCount.store(n + 1, std::memory_order_release);
        char tm[MAX_PATH];
        std::string p8(path.size() * 3 + 1, '\0');
        p8.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, p8.data(), static_cast<int>(p8.size()), nullptr, nullptr)));
        if (!p8.empty() && p8.back() == '\0') p8.pop_back();
        LogInfo("Swap chain creation {} in the factory of {} (its method table in {}): the game's own swap chain is told in the log",
                ok ? "hooked" : "could not be hooked", p8, ModuleNameOf(e.vt, tm, sizeof(tm)));
    }
}

LRESULT CALLBACK DummyWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

void* VtableEntry(void* object, int index) { return (*static_cast<void***>(object))[index]; }

const wchar_t* sysDir0() {
    static wchar_t dir[MAX_PATH] = {};
    if (!dir[0]) GetSystemDirectoryW(dir, MAX_PATH);
    return dir;
}

} // namespace

bool InstallDxgiHooks(const DxgiCallbacks& callbacks) {
    g_cb = callbacks;
    // A layer that breaks on a temporary device made in the game (OptiScaler: hooks/remote_probe.h): the functions are found in
    // another process and no device is made here. Without one, the probe below as always.
    if (const std::wstring layer = DeviceSensitiveLayer(); !layer.empty()) {
        std::string utf8(layer.size() * 3 + 1, '\0');
        utf8.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, layer.c_str(), -1, utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr)));
        if (!utf8.empty() && utf8.back() == '\0') utf8.pop_back();
        LogInfo("A layer that falls when a plugin makes a temporary Direct3D device is loaded ({}): the functions are found in another process", utf8);
        RemoteOffsets r;
        std::string why;
        if (!RemoteProbe(r, why)) {
            LogError("The remote probe failed ({}): no DXGI hooks, no water - the game is not put at risk", why);
            return false;
        }
        void* present = SystemFunctionAt(L"dxgi.dll", r.present);
        void* resize = SystemFunctionAt(L"dxgi.dll", r.resize);
        void* present1 = SystemFunctionAt(L"dxgi.dll", r.present1);
        void* resize1 = SystemFunctionAt(L"dxgi.dll", r.resize1);
        if (!present || !resize) {
            LogError("The remote probe's places are not code in this process's dxgi.dll: no DXGI hooks, no water");
            return false;
        }
        g_presentTarget = present;
        // In the swap chain's method table, not in the functions' code: RivaTuner writes its own jump over the start of Present a
        // few seconds in (seen 2026-11-17 with OptiScaler: "Present's first bytes ... -> RTSSHooks64.dll"), and its way back to
        // the original code passed by ours - the water stopped after one frame. OptiScaler's wrapper calls the real swap chain
        // through this table, so the plugin runs first and then goes on where the table pointed before (RivaTuner, the Steam
        // overlay, the original code): every layer keeps running.
        HMODULE dxgiMod = GetModuleHandleW((std::wstring(sysDir0()) + L"\\dxgi.dll").c_str());
        void** table = (dxgiMod && r.swapChainVtable) ? reinterpret_cast<void**>(reinterpret_cast<std::uint8_t*>(dxgiMod) + r.swapChainVtable) : nullptr;
        if (table && GuardedInvoke([&] { (void)table[39]; }) && table[8] == present) {
            auto patch = [&](int slot, void* detour, void** original, const char* name) {
                DWORD old = 0;
                if (!VirtualProtect(&table[slot], sizeof(void*), PAGE_READWRITE, &old)) {
                    LogWarn("Could not open the swap chain's method table for {} ({})", name, GetLastError());
                    return false;
                }
                *original = table[slot];
                table[slot] = detour;
                VirtualProtect(&table[slot], sizeof(void*), old, &old);
                char mod[MAX_PATH];
                LogInfo("Hooked {} in the swap chain's method table (dxgi+{:#x} slot {}; it pointed into {})", name, r.swapChainVtable, slot,
                        ModuleNameOf(*original, mod, sizeof(mod)));
                return true;
            };
            g_presentTable = table;
            bool ok = patch(8, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present), "IDXGISwapChain::Present");
            ok = patch(13, reinterpret_cast<void*>(&ResizeBuffersDetour), reinterpret_cast<void**>(&g_resize), "IDXGISwapChain::ResizeBuffers") && ok;
            patch(22, reinterpret_cast<void*>(&Present1Detour), reinterpret_cast<void**>(&g_present1), "IDXGISwapChain1::Present1");
            patch(39, reinterpret_cast<void*>(&ResizeBuffers1Detour), reinterpret_cast<void**>(&g_resize1), "IDXGISwapChain3::ResizeBuffers1");
            if (ok) InstallFactoryHooks();
            return ok;
        }
        LogWarn("The swap chain's method table was not found where the remote probe put it: hooks in the functions' code instead");
        bool ok = Install(present, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present), "IDXGISwapChain::Present");
        ok = Install(resize, reinterpret_cast<void*>(&ResizeBuffersDetour), reinterpret_cast<void**>(&g_resize), "IDXGISwapChain::ResizeBuffers") && ok;
        if (present1 && present1 != present)
            Install(present1, reinterpret_cast<void*>(&Present1Detour), reinterpret_cast<void**>(&g_present1), "IDXGISwapChain1::Present1");
        if (resize1 && resize1 != resize)
            Install(resize1, reinterpret_cast<void*>(&ResizeBuffers1Detour), reinterpret_cast<void**>(&g_resize1), "IDXGISwapChain3::ResizeBuffers1");
        if (ok) InstallFactoryHooks();
        return ok;
    }
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DummyWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RealisticRainDummyWindow";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"RealisticRain", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                                wc.hInstance, nullptr);
    if (!hwnd) {
        LogError("CreateWindowEx for the dummy swapchain failed ({})", GetLastError());
        return false;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = 64;
    desc.BufferDesc.Height = 64;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    ComPtr<IDXGISwapChain> sc;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = E_FAIL;

    // Preferred path: the factory of the *system* dxgi.dll. A dxgi.dll proxy in the game folder (snowymoon) is the
    // module every other DXGI call in the process resolves to; going around it means the hook lands on the real
    // DXGI code, which any proxy/wrapper ends up calling anyway.
    wchar_t sysDir[MAX_PATH];
    GetSystemDirectoryW(sysDir, MAX_PATH);
    const std::wstring sysDxgi = std::wstring(sysDir) + L"\\dxgi.dll";
    HMODULE realDxgi = LoadLibraryW(sysDxgi.c_str());
    using CreateFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
    auto createFactory1 = realDxgi ? reinterpret_cast<CreateFactory1Fn>(GetProcAddress(realDxgi, "CreateDXGIFactory1")) : nullptr;
    ComPtr<IDXGIFactory1> factory;
    if (createFactory1 && SUCCEEDED(createFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf())))) {
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory4> factory4;
        // WARP adapter: the temporary device never touches the GPU driver (or DLSS/overlay layers attached to it).
        if (SUCCEEDED(factory.As(&factory4))) factory4->EnumWarpAdapter(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(adapter.GetAddressOf()));
        if (!adapter) factory->EnumAdapters(0, &adapter);
        if (adapter &&
            SUCCEEDED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
            hr = factory->CreateSwapChain(dev.Get(), &desc, &sc);
        }
        if (FAILED(hr)) LogWarn("Dummy swapchain through the system DXGI factory failed ({:#x})", static_cast<unsigned>(hr));
    }
    if (FAILED(hr)) {
        // Fallback: whatever DXGI the process resolves to.
        dev.Reset();
        ctx.Reset();
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &desc, &sc, &dev, nullptr,
                                           &ctx);
    }
    if (FAILED(hr)) {
        LogError("Could not create a dummy swapchain ({:#x}); graphics features disabled", static_cast<unsigned>(hr));
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    void* present = VtableEntry(sc.Get(), 8);
    void* resize = VtableEntry(sc.Get(), 13);
    void* present1 = nullptr;
    void* resize1 = nullptr;
    ComPtr<IDXGISwapChain1> sc1;
    if (SUCCEEDED(sc.As(&sc1))) present1 = VtableEntry(sc1.Get(), 22);
    ComPtr<IDXGISwapChain3> sc3;
    if (SUCCEEDED(sc.As(&sc3))) resize1 = VtableEntry(sc3.Get(), 39);

    char mod[MAX_PATH];
    LogInfo("DXGI swapchain vtable belongs to {}", ModuleNameOf(present, mod, sizeof(mod)));

    g_presentTarget = present;
    bool ok = Install(present, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_present), "IDXGISwapChain::Present");
    ok = Install(resize, reinterpret_cast<void*>(&ResizeBuffersDetour), reinterpret_cast<void**>(&g_resize), "IDXGISwapChain::ResizeBuffers") && ok;
    if (present1 && present1 != present)
        Install(present1, reinterpret_cast<void*>(&Present1Detour), reinterpret_cast<void**>(&g_present1), "IDXGISwapChain1::Present1");
    if (resize1 && resize1 != resize)
        Install(resize1, reinterpret_cast<void*>(&ResizeBuffers1Detour), reinterpret_cast<void**>(&g_resize1), "IDXGISwapChain3::ResizeBuffers1");

    sc3.Reset();
    sc1.Reset();
    sc.Reset();
    ctx.Reset();
    dev.Reset();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (ok) InstallFactoryHooks(); // (after the dummy swap chain is gone: it is not noted)
    return ok;
}

std::string DescribePresentPath() {
    std::string out;
    if (g_presentTable) {
        void* slot = nullptr;
        if (GuardedInvoke([&] { slot = g_presentTable[8]; })) {
            char mod[MAX_PATH];
            out = slot == reinterpret_cast<void*>(&PresentDetour)
                      ? "the method table's Present slot still holds the plugin's hook"
                      : std::format("the method table's Present slot now points into {} ({:#x}): another layer wrote over the hook",
                                    ModuleNameOf(slot, mod, sizeof(mod)), reinterpret_cast<std::uintptr_t>(slot));
        } else {
            out = "the method table's Present slot is unreadable";
        }
    } else {
        out = "the hook is in Present's code";
    }
    return out + "; " + DescribePresentEntry();
}

std::string DescribePresentEntry() {
    if (!g_presentTarget) return "no Present hooked";
    const auto* p = static_cast<const unsigned char*>(g_presentTarget);
    std::string out = "Present's first bytes";
    unsigned char b[14] = {};
    if (!GuardedInvoke([&] { std::memcpy(b, p, sizeof(b)); })) return "Present's bytes unreadable";
    for (unsigned char c : b) out += std::format(" {:02x}", c);
    const unsigned char* to = nullptr;
    if (b[0] == 0xE9) to = p + 5 + *reinterpret_cast<const std::int32_t*>(b + 1);                       // jmp rel32
    else if (b[0] == 0xFF && b[1] == 0x25) {                                                                // jmp [rip+d32]
        const unsigned char* slot = p + 6 + *reinterpret_cast<const std::int32_t*>(b + 2);
        GuardedInvoke([&] { to = *reinterpret_cast<const unsigned char* const*>(slot); });
    } else if (b[0] == 0x48 && b[1] == 0xB8 && b[10] == 0xFF && b[11] == 0xE0) to = *reinterpret_cast<const unsigned char* const*>(b + 2); // mov rax; jmp rax
    if (to) {
        char mod[MAX_PATH];
        out += std::format(" -> jumps to {} ({:#x})", ModuleNameOf(to, mod, sizeof(mod)), reinterpret_cast<std::uintptr_t>(to));
        // A relay page (no module): follow its jump once more to the module whose code it serves.
        unsigned char r[14] = {};
        if (GuardedInvoke([&] { std::memcpy(r, to, sizeof(r)); })) {
            const unsigned char* next = nullptr;
            if (r[0] == 0xFF && r[1] == 0x25) {
                const unsigned char* slot = to + 6 + *reinterpret_cast<const std::int32_t*>(r + 2);
                GuardedInvoke([&] { next = *reinterpret_cast<const unsigned char* const*>(slot); });
            } else if (r[0] == 0xE9) next = to + 5 + *reinterpret_cast<const std::int32_t*>(r + 1);
            else if (r[0] == 0x48 && r[1] == 0xB8 && r[10] == 0xFF && r[11] == 0xE0) next = *reinterpret_cast<const unsigned char* const*>(r + 2);
            if (next) out += std::format(" -> {} ({:#x})", ModuleNameOf(next, mod, sizeof(mod)), reinterpret_cast<std::uintptr_t>(next));
            else out += std::format(" [relay bytes {:02x} {:02x} {:02x} {:02x}]", r[0], r[1], r[2], r[3]);
        }
    } else {
        out += " (no jump: the function's own code - the hook is not in place)";
    }
    return out;
}

} // namespace rr::hooks
