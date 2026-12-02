#include "hooks/d3d11_hooks.h"

#include <d3d11_4.h>
#include <wrl/client.h>

#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

#include "hooks/hook_manager.h"
#include "hooks/shader_hooks.h"
#include "utils/log.h"

namespace rr::hooks {
namespace {

// ---- which functions a context runs
//
// A Direct3D 11 context keeps its methods in a table of its own, and Direct3D rewrites the entries while the context lives.
// Measured on Windows 10.0.26300 (tools/hook_probe and a script over d3d11.dll, 2026-11-10):
//   - a flush (Present flushes) puts other functions in for the draws, the copies, the clears, Dispatch, UpdateSubresource
//     and ResolveSubresource; the first such call puts the usual ones back. The hooks used to go on the functions the table
//     held when the plugin first saw a Present - those of the one call after a flush - and the plugin then saw one draw a
//     frame: no scene depth, no projection, no water (a player's log, 2026-11-10: "0 draws", "depth never captured"). Where
//     a graphics mod puts its own functions in the context's table (snowymoon), the table never changes and nothing showed.
//   - multithread protection (ID3D10Multithread::SetMultithreadProtected - a mod, an overlay or a video decoder may switch
//     it on at any time) changes every entry, and the first call of each method changes its entry once more.
// So a method is hooked in every function the table ever holds for it: variant 0 is the entry found when the hooks go in,
// the others are hooked the moment the table shows them (SyncFunctions, from any hooked call that finds the table changed
// and at every Present).
constexpr int kVariants = 8;

enum Method : int {
    mPSSetShaderResources,
    mDrawIndexed,
    mDraw,
    mMap,
    mUnmap,
    mDrawIndexedInstanced,
    mDrawInstanced,
    mPSSetShader,
    mOMSetRenderTargets,
    mOMSetBlendState,
    mOMSetDepthStencilState,
    mOMSetRTUAV,
    mDrawIndexedInstancedIndirect,
    mDrawInstancedIndirect,
    mDispatch,
    mCopyResource,
    mUpdateSubresource,
    mClearRTV,
    mClearDSV,
    mResolve,
    mDiscardResource, // from here: ID3D11DeviceContext1 (vtable order after ID3D11DeviceContext's 115 methods)
    mDiscardView,
    mDiscardView1,
    kMethods
};
constexpr int kVtableIndex[kMethods] = {8, 12, 13, 14, 15, 20, 21, 9, 33, 35, 36, 34, 39, 40, 41, 47, 48, 50, 53, 57, 117, 118, 133};
constexpr const char* kMethodName[kMethods] = {
    "Ctx::PSSetShaderResources", "Ctx::DrawIndexed", "Ctx::Draw", "Ctx::Map", "Ctx::Unmap", "Ctx::DrawIndexedInstanced", "Ctx::DrawInstanced",
    "Ctx::PSSetShader", "Ctx::OMSetRenderTargets", "Ctx::OMSetBlendState", "Ctx::OMSetDepthStencilState",
    "Ctx::OMSetRenderTargetsAndUnorderedAccessViews", "Ctx::DrawIndexedInstancedIndirect", "Ctx::DrawInstancedIndirect", "Ctx::Dispatch",
    "Ctx::CopyResource", "Ctx::UpdateSubresource", "Ctx::ClearRenderTargetView", "Ctx::ClearDepthStencilView", "Ctx::ResolveSubresource",
    "Ctx1::DiscardResource", "Ctx1::DiscardView", "Ctx1::DiscardView1"};

ID3D11DeviceContext* g_context = nullptr;
ID3D11DeviceContext1* g_context1 = nullptr; // the same context through ID3D11DeviceContext1 (its discard methods)
ID3D11Device* g_device = nullptr;           // its device (identity only, no reference kept)
ContextCallbacks g_cb;
std::atomic<bool> g_scanConstants{false};
thread_local int t_pluginDepth = 0;
// Inside a detour (its callbacks and the call it forwards): a hooked function reached from there is the same call going down
// (one variant running another, a mod's function calling the system's), not another call of the game's.
thread_local int t_detourDepth = 0;
struct Depth {
    Depth() { ++t_detourDepth; }
    ~Depth() { --t_detourDepth; }
};

void* g_addr[kMethods][kVariants] = {};   // the functions hooked for each method
int g_variants[kMethods] = {};            // how many of them
void* g_current[kMethods] = {};           // the table's entry at the last look
void* g_detour[kMethods][kVariants] = {}; // the detour of each (method, variant), and where its original goes
void** g_original[kMethods][kVariants] = {};
std::vector<void*> g_hooked;  // every function hooked, whatever the method (never one twice)
std::vector<void*> g_refused; // functions that could not be hooked (not tried again)
std::atomic<bool> g_syncing{false}; // (a context of another thread's may be followed while the first one's thread still calls)
bool g_follow = true; // SetTableFollowing
bool g_firstSync = true;
bool g_firstSyncOk = true;
int g_syncLogs = 0;

// Hooked calls on the game's context (hang diagnostics: the watchdog only looks whether it still moves). A plain counter: the
// context is driven by one thread, and an interlocked add on every draw and state call of the game is not free.
volatile std::uint64_t g_contextCalls = 0;
bool g_reportSrvs = false; // PSSetShaderResources reported (a frame capture)

// ---- the detours' own cost (TakeHookTiming)
bool g_timing = false;                // this frame is measured
std::uint64_t g_hookTsc = 0;          // processor-clock ticks inside detours this frame (the game's own calls left out)
std::uint32_t g_hookSpans = 0;        // timed spans this frame (each carries one clock read's own time)
std::uint32_t g_frameDraws = 0, g_frameCalls = 0;
std::uint64_t g_tscAtFrame = 0;       // the measured frame's start, on both clocks
LARGE_INTEGER g_qpcAtFrame{};
double g_spanOverheadTicks = -1.0;    // one span's own cost in ticks, measured once

// ---- whose the hooked calls are (ContextReport): counted since the last report
struct Counts {
    std::uint64_t frames = 0;
    std::uint64_t game = 0, gameDraws = 0; // on the followed context, through the function its table holds
    std::uint64_t plugin = 0;              // the plugin's own
    std::uint64_t below = 0;               // on the followed context, in a function its table does not hold (called past the table)
    std::uint64_t moves = 0;               // times the table was found changed
    std::uint64_t added = 0;               // functions hooked after the first set
} g_counts;

// Contexts other than the followed one whose calls reach the hooks: another device's, a deferred one. What they are is read
// at their first call, while the object is certainly alive.
struct OtherContext {
    std::atomic<void*> ctx{nullptr};
    std::atomic<std::uint64_t> calls{0}, draws{0};
    std::atomic<std::uint64_t> allDraws{0};   // since it was first seen (never reset)
    std::atomic<std::uint32_t> drawThread{0}; // the thread its last draw came from
    std::atomic<bool> described{false};
    bool immediate = false, otherDevice = false; // read with `described`
    char info[224] = {};
};
OtherContext g_others[8];
std::atomic<std::uint64_t> g_otherCalls{0}, g_otherDraws{0}, g_otherUnlisted{0};

// A look at the frame of a context that is not followed (ProbeOtherContext): its render-target bindings and copies,
// one log line each, for a number of lines.
std::atomic<void*> g_probeCtx{nullptr};
std::atomic<void*> g_watchCtx{nullptr}; // WatchOtherContext
std::atomic<int> g_probeLeft{0};
std::uint32_t g_probeDraws = 0; // its draws since the last line (written on its own thread)

// Where an address lies: "d3d11.dll+0x153610".
std::string Where(const void* address) {
    if (!address) return "null";
    HMODULE mod = nullptr;
    char path[MAX_PATH] = {};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(address), &mod) && mod &&
        GetModuleFileNameA(mod, path, sizeof(path))) {
        const char* name = std::strrchr(path, '\\');
        return std::format("{}+{:#x}", name ? name + 1 : path,
                           static_cast<std::uintptr_t>(reinterpret_cast<const std::uint8_t*>(address) - reinterpret_cast<const std::uint8_t*>(mod)));
    }
    return std::format("{}", address);
}

void DescribeOther(OtherContext& o, void* raw) {
    auto* c = static_cast<ID3D11DeviceContext*>(raw);
    void** table = *reinterpret_cast<void***>(c);
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    const D3D11_DEVICE_CONTEXT_TYPE type = c->GetType();
    const std::string text = std::format("{} context {} of {} (feature level {:#x}, flags {:#x}), Draw at {}, first seen on thread {}",
                                         type == D3D11_DEVICE_CONTEXT_DEFERRED ? "deferred" : "immediate", raw,
                                         dev.Get() == g_device ? std::string("the same device") : std::format("another device {}", static_cast<void*>(dev.Get())),
                                         dev ? static_cast<unsigned>(dev->GetFeatureLevel()) : 0u, dev ? dev->GetCreationFlags() : 0u, Where(table[13]),
                                         GetCurrentThreadId());
    strncpy_s(o.info, sizeof(o.info), text.c_str(), _TRUNCATE);
    o.immediate = type == D3D11_DEVICE_CONTEXT_IMMEDIATE;
    o.otherDevice = dev.Get() != g_device;
    o.described.store(true, std::memory_order_release);
}

// "3840x2160 format 87 x1 bind 0x28 misc 0x2 (0x1f2c...)" of a texture, the pointer alone of anything else.
std::string DescribeResource(ID3D11Resource* r) {
    if (!r) return "none";
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (FAILED(r->QueryInterface(IID_PPV_ARGS(&tex)))) return std::format("{}", static_cast<void*>(r));
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    return std::format("{}x{} format {} x{} bind {:#x} misc {:#x} ({})", d.Width, d.Height, static_cast<int>(d.Format), d.SampleDesc.Count, d.BindFlags, d.MiscFlags,
                       static_cast<void*>(r));
}

inline bool Probed(void* c) { return c == g_probeCtx.load(std::memory_order_relaxed) && t_detourDepth == 1 && t_pluginDepth == 0; }

__declspec(noinline) void ProbeLine(const std::string& text) {
    if (g_probeLeft.fetch_sub(1, std::memory_order_relaxed) <= 0) {
        g_probeCtx.store(nullptr, std::memory_order_relaxed);
        return;
    }
    LogInfo("Other context: {} after {} draws", text, g_probeDraws);
    g_probeDraws = 0;
}

__declspec(noinline) void ProbeTargets(UINT n, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv) {
    Microsoft::WRL::ComPtr<ID3D11Resource> r;
    if (n && rtvs && rtvs[0]) rtvs[0]->GetResource(&r);
    ProbeLine(std::format("{} render targets, the first {}, depth {}", n, DescribeResource(r.Get()), dsv ? "bound" : "none"));
}

__declspec(noinline) void NoteOther(void* c, bool draw) {
    g_otherCalls.fetch_add(1, std::memory_order_relaxed);
    if (draw) g_otherDraws.fetch_add(1, std::memory_order_relaxed);
    for (OtherContext& o : g_others) {
        void* seen = o.ctx.load(std::memory_order_relaxed);
        if (!seen) {
            void* expected = nullptr;
            if (o.ctx.compare_exchange_strong(expected, c, std::memory_order_acq_rel)) {
                DescribeOther(o, c);
                seen = c;
            } else {
                seen = expected;
            }
        }
        if (seen == c) {
            o.calls.fetch_add(1, std::memory_order_relaxed);
            if (draw) {
                o.draws.fetch_add(1, std::memory_order_relaxed);
                o.allDraws.fetch_add(1, std::memory_order_relaxed);
                o.drawThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
                if (c == g_probeCtx.load(std::memory_order_relaxed)) ++g_probeDraws;
            }
            return;
        }
    }
    g_otherUnlisted.fetch_add(1, std::memory_order_relaxed);
}

inline void** TableOf(void* object) { return *reinterpret_cast<void***>(object); }
// The table of the followed context that holds `method`.
inline void** TableFor(int method) {
    void* object = method >= mDiscardResource ? static_cast<void*>(g_context1) : static_cast<void*>(g_context);
    return object ? TableOf(object) : nullptr;
}
// Whether the followed context's table shows other functions than at the last look: a draw (they change with every flush),
// a map and a state call (all of them change with multithread protection).
inline bool TableMoved(void** table) {
    return table[13] != g_current[mDraw] || table[14] != g_current[mMap] || table[9] != g_current[mPSSetShader];
}

bool Contains(const std::vector<void*>& list, const void* a) {
    for (const void* x : list)
        if (x == a) return true;
    return false;
}

// Looks at every hooked method's entry of the followed context's table and hooks the functions not hooked yet.
__declspec(noinline) void SyncFunctions() {
    if (!g_context || (!g_follow && !g_firstSync) || g_syncing.exchange(true, std::memory_order_acquire)) return;
    int moved = 0, added = 0, example = -1;
    void* exampleWas = nullptr;
    BeginBatch();
    for (int m = 0; m < kMethods; ++m) {
        void** table = TableFor(m);
        if (!table) continue;
        void* entry = table[kVtableIndex[m]];
        if (entry == g_current[m]) continue;
        if (example < 0 || m == mDraw) {
            example = m;
            exampleWas = g_current[m];
        }
        g_current[m] = entry;
        ++moved;
        bool known = false;
        for (int v = 0; v < g_variants[m]; ++v) known = known || g_addr[m][v] == entry;
        if (known || !entry || Contains(g_refused, entry)) continue;
        if (Contains(g_hooked, entry)) {
            // Some methods share an implementation in certain runtimes; never hook the same address twice.
            if (g_firstSync) LogWarn("{} shares its implementation with another hooked method; skipped", kMethodName[m]);
            g_refused.push_back(entry);
            continue;
        }
        const int v = g_variants[m];
        if (v >= kVariants) {
            LogWarn("{}: the context's table shows a {}th function for it ({}); not hooked, its calls through that one are not seen", kMethodName[m],
                    kVariants + 1, Where(entry));
            g_refused.push_back(entry);
            continue;
        }
        g_addr[m][v] = entry; // before the hook is on: its detour may run at once
        const std::string name = v == 0 ? std::string(kMethodName[m]) : std::format("{} (variant {})", kMethodName[m], v + 1);
        if (Install(entry, g_detour[m][v], g_original[m][v], name.c_str())) {
            g_variants[m] = v + 1;
            g_hooked.push_back(entry);
            ++added;
        } else {
            g_addr[m][v] = nullptr;
            g_refused.push_back(entry);
            if (g_firstSync) {
                if (m >= mDiscardResource) LogWarn("{} not hooked: a discarded scene depth is not seen", kMethodName[m]);
                else g_firstSyncOk = false;
            }
        }
    }
    EndBatch();
    if (!g_firstSync && moved) {
        ++g_counts.moves;
        g_counts.added += static_cast<std::uint64_t>(added);
        if (added && g_syncLogs < 12) {
            ++g_syncLogs;
            LogInfo("The game's context runs other functions for {} of its methods now ({}: {}, was {}): {} more hooked, its calls stay followed", moved,
                    kMethodName[example], Where(g_current[example]), Where(exampleWas), added);
        }
    }
    g_firstSync = false;
    g_syncing.store(false, std::memory_order_release);
}

// Whether a hooked call is the game's own on the followed context, to be reported. `M` and `V`: the method and the variant of
// the detour it arrived in. Called once in a detour, after its Depth.
template <int M, int V>
inline bool Mine(void* c, bool draw = false) {
    if (t_detourDepth > 1) return false;
    g_contextCalls = g_contextCalls + 1;
    ++g_frameCalls;
    if (c != static_cast<void*>(g_context) && c != static_cast<void*>(g_context1)) {
        if (t_pluginDepth == 0) NoteOther(c, draw); // (the plugin's own panel, drawn on the presenting device, is not another's)
        return false;
    }
    void** table = TableOf(c);
    if (c == static_cast<void*>(g_context) && TableMoved(table)) SyncFunctions();
    if (t_pluginDepth != 0) {
        ++g_counts.plugin;
        return false;
    }
    // A function hooked after the first set is the game's call only while the table holds it: reached any other way, it is
    // someone below the table calling the system's function (a graphics mod drawing for itself), which was never reported.
    if (V != 0 && table[kVtableIndex[M]] != g_addr[M][V]) {
        ++g_counts.below;
        --g_frameCalls;
        return false;
    }
    ++g_counts.game;
    return true;
}

// One detour's time: from its entry to its exit, paused over the game's own call.
struct HookClock {
    std::uint64_t t0 = 0;
    HookClock() {
        if (g_timing) t0 = __rdtsc();
    }
    void Pause() {
        if (g_timing) g_hookTsc += __rdtsc() - t0, ++g_hookSpans;
    }
    void Resume() {
        if (g_timing) t0 = __rdtsc();
    }
    ~HookClock() { Pause(); }
};

// ---- original function pointers (vtable order of ID3D11DeviceContext), one for each variant hooked
using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
using UnmapFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT);
using DrawIndexedInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using OMSetRenderTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using OMSetRTUAVFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT,
                                              UINT, ID3D11UnorderedAccessView* const*, const UINT*);
using DrawIndirectFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
using DispatchFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT);
using CopyResourceFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*);
using UpdateSubresourceFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
using ClearRTVFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]);
using ClearDSVFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8);
using ResolveFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, ID3D11Resource*, UINT, DXGI_FORMAT);
using DiscardResourceFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11Resource*);
using DiscardViewFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11View*);
using DiscardView1Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11View*, const D3D11_RECT*, UINT);
using PSSetShaderFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT);
using OMSetBlendStateFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11BlendState*, const FLOAT[4], UINT);
using OMSetDepthStencilStateFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11DepthStencilState*, UINT);
using PSSetSRVFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);

DrawIndexedFn o_DrawIndexed[kVariants];
DrawFn o_Draw[kVariants];
MapFn o_Map[kVariants];
UnmapFn o_Unmap[kVariants];
DrawIndexedInstancedFn o_DrawIndexedInstanced[kVariants];
DrawInstancedFn o_DrawInstanced[kVariants];
OMSetRenderTargetsFn o_OMSetRenderTargets[kVariants];
OMSetRTUAVFn o_OMSetRTUAV[kVariants];
DrawIndirectFn o_DrawIndexedInstancedIndirect[kVariants];
DrawIndirectFn o_DrawInstancedIndirect[kVariants];
DispatchFn o_Dispatch[kVariants];
CopyResourceFn o_CopyResource[kVariants];
UpdateSubresourceFn o_UpdateSubresource[kVariants];
ClearRTVFn o_ClearRTV[kVariants];
ClearDSVFn o_ClearDSV[kVariants];
ResolveFn o_Resolve[kVariants];
DiscardResourceFn o_DiscardResource[kVariants];
DiscardViewFn o_DiscardView[kVariants];
DiscardView1Fn o_DiscardView1[kVariants];
PSSetShaderFn o_PSSetShader[kVariants];
OMSetBlendStateFn o_OMSetBlendState[kVariants];
OMSetDepthStencilStateFn o_OMSetDepthStencilState[kVariants];
PSSetSRVFn o_PSSetShaderResources[kVariants];

// ---- the shadow of the game's big constant buffers (SetConstantShadow, d3d11_hooks.h)
// One block of ordinary memory per buffer, kept while the buffer is mapped from frame to frame (the game fills a ring of 2 MB
// buffers, one map each a frame), with Windows' write watch on it: at the Unmap only the pages the game wrote are copied to the
// buffer's own memory. Pages it did not write hold what the shadow held before - as the buffer's own memory holds the constants
// of some frames ago where this frame's end (the plugin's searches already take such old constants into account).
struct Shadow {
    void* base = nullptr;
    SIZE_T alloc = 0;         // bytes reserved (the buffer's size rounded up to 64 KB)
    UINT size = 0;            // the buffer's ByteWidth
    std::vector<void*> pages; // GetWriteWatch's answer (room for every page)
};
std::unordered_map<ID3D11Resource*, Shadow> g_shadows;
constexpr std::size_t kMaxShadows = 32;       // 64 MB at 2 MB each; buffers beyond them are read in place, as before
constexpr UINT kShadowMinBytes = 256u * 1024u; // the game's constant uploads (2 MB); a mod's or an overlay's small buffers are left alone
std::atomic<bool> g_shadowOn{false};
bool g_shadowBroken = false;           // a shadowed map whose Unmap was never seen: off for the session
thread_local bool t_ordinaryData = false; // what onConstantData is handed lies in ordinary memory
std::atomic<std::uint64_t> g_shadowMaps{0}, g_shadowBytes{0}, g_shadowNs{0}, g_shadowFull{0};

// Map pointers of constant buffers currently mapped for writing (only while scanning). `data` is the buffer's own memory;
// `shadow`, when not null, the block the game was given instead (copied to `data` at the Unmap).
struct MappedCb {
    void* data;
    UINT size;
    Shadow* shadow = nullptr;
    std::uint64_t frame = 0; // g_counts.frames at the map
};
std::unordered_map<ID3D11Resource*, MappedCb> g_mapped;

// Whether the context's table holds, for Unmap, a function hooked now: a map is shadowed only when its Unmap will be seen.
bool UnmapHooked(void* c) {
    void* entry = TableOf(c)[kVtableIndex[mUnmap]];
    for (int v = 0; v < g_variants[mUnmap]; ++v)
        if (g_addr[mUnmap][v] == entry) return true;
    return false;
}

__declspec(noinline) void* ShadowFor(ID3D11Resource* r, UINT size) {
    auto it = g_shadows.find(r);
    if (it != g_shadows.end() && it->second.size != size) { // another buffer at a freed one's address
        VirtualFree(it->second.base, 0, MEM_RELEASE);
        g_shadows.erase(it);
        it = g_shadows.end();
    }
    if (it == g_shadows.end()) {
        if (g_shadows.size() >= kMaxShadows) return nullptr;
        Shadow s;
        s.size = size;
        s.alloc = (static_cast<SIZE_T>(size) + 65535) & ~static_cast<SIZE_T>(65535);
        s.base = VirtualAlloc(nullptr, s.alloc, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
        if (!s.base) return nullptr;
        s.pages.resize(s.alloc / 4096 + 1);
        it = g_shadows.emplace(r, std::move(s)).first;
    }
    ResetWriteWatch(it->second.base, it->second.alloc); // (nothing should have written since the last Unmap's reset)
    return it->second.base;
}

// The pages the game wrote into the shadow, to the buffer's own memory (before the real Unmap).
__declspec(noinline) void FlushShadow(const MappedCb& m) {
    Shadow& s = *m.shadow;
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    std::uint64_t bytes = 0;
    ULONG_PTR count = s.pages.size();
    DWORD granularity = 0;
    auto* base = static_cast<std::uint8_t*>(s.base);
    auto* dst = static_cast<std::uint8_t*>(m.data);
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, s.base, s.alloc, s.pages.data(), &count, &granularity) == 0 && granularity != 0) {
        for (ULONG_PTR i = 0; i < count;) {
            // (a run of pages one after the other in one copy)
            auto* first = static_cast<std::uint8_t*>(s.pages[i]);
            auto* end = first + granularity;
            for (++i; i < count && static_cast<std::uint8_t*>(s.pages[i]) == end; ++i) end += granularity;
            const std::size_t offset = static_cast<std::size_t>(first - base);
            if (offset >= m.size) continue;
            const std::size_t length = std::min<std::size_t>(static_cast<std::size_t>(end - first), m.size - offset);
            std::memcpy(dst + offset, first, length);
            bytes += length;
        }
    } else {
        std::memcpy(dst, base, m.size); // (the watch failed: all of it)
        bytes = m.size;
        ResetWriteWatch(s.base, s.alloc);
        g_shadowFull.fetch_add(1, std::memory_order_relaxed);
    }
    QueryPerformanceCounter(&t1);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_shadowBytes.fetch_add(bytes, std::memory_order_relaxed);
    g_shadowNs.fetch_add(static_cast<std::uint64_t>(static_cast<double>(t1.QuadPart - t0.QuadPart) * 1e9 / static_cast<double>(f.QuadPart)),
                         std::memory_order_relaxed);
}

// A shadowed map whose Unmap never came through the hooks: what the game wrote there never reached its buffer. Nothing can be
// done for that frame; the shadow is off from here.
__declspec(noinline) void ShadowUnmapMissed(const char* when) {
    if (!g_shadowBroken)
        LogWarn("Constants shadow: a constant buffer of the game's was unmapped without the hooks seeing it ({}); the shadow is off for this "
                "session and the constants are read in place again",
                when);
    g_shadowBroken = true;
}

// A draw of the game's: the callback before it (true drops the draw), the game's own call, the callback after it. This runs
// thousands of times a frame: one in-flight scope for the whole detour, one callback on each side, nothing interlocked but
// that scope. The plugin's own draws (PluginD3DScope) and other contexts go straight through.
template <int M, int V, class Original>
inline void DrawDetourBody(ID3D11DeviceContext* c, const DrawArgs& a, Original&& original) {
    if (!Mine<M, V>(c, true)) {
        original();
        return;
    }
    ++g_frameDraws;
    ++g_counts.gameDraws;
    InFlight guard;
    HookClock clock;
    if (g_cb.onBeforeDraw && g_cb.onBeforeDraw(a.kind, a.count, a.instances)) return;
    clock.Pause();
    original();
    clock.Resume();
    if (g_cb.onAfterDrawArgs) g_cb.onAfterDrawArgs(a);
    else if (g_cb.onAfterDraw) g_cb.onAfterDraw(a.kind, a.count, a.instances);
}

template <int V>
void STDMETHODCALLTYPE DrawIndexedDetour(ID3D11DeviceContext* c, UINT count, UINT start, INT base) {
    Depth depth;
    DrawDetourBody<mDrawIndexed, V>(c, {DrawKind::DrawIndexed, count, 1, start, base, 0}, [&] { o_DrawIndexed[V](c, count, start, base); });
}
template <int V>
void STDMETHODCALLTYPE DrawDetour(ID3D11DeviceContext* c, UINT count, UINT start) {
    Depth depth;
    DrawDetourBody<mDraw, V>(c, {DrawKind::Draw, count, 1, start, 0, 0}, [&] { o_Draw[V](c, count, start); });
}
template <int V>
void STDMETHODCALLTYPE DrawIndexedInstancedDetour(ID3D11DeviceContext* c, UINT idx, UINT inst, UINT si, INT bv, UINT sinst) {
    Depth depth;
    DrawDetourBody<mDrawIndexedInstanced, V>(c, {DrawKind::DrawIndexedInstanced, idx, inst, si, bv, sinst},
                                             [&] { o_DrawIndexedInstanced[V](c, idx, inst, si, bv, sinst); });
}
template <int V>
void STDMETHODCALLTYPE DrawInstancedDetour(ID3D11DeviceContext* c, UINT vtx, UINT inst, UINT sv, UINT sinst) {
    Depth depth;
    DrawDetourBody<mDrawInstanced, V>(c, {DrawKind::DrawInstanced, vtx, inst, sv, 0, sinst}, [&] { o_DrawInstanced[V](c, vtx, inst, sv, sinst); });
}

GameStateIds g_state;

// A shader known by its content to be the game's (hooks/shader_hooks.h) bound on a context that is not the followed one, by a
// call that is neither a detour's own nor the plugin's: the game draws there. Kept when that context is an immediate one (a
// deferred context only records for its device's immediate one).
std::atomic<void*> g_gameShaderCtx{nullptr};
std::atomic<std::uint64_t> g_gameShaderBinds{0};
__declspec(noinline) void NoteGameShaderOn(void* c) {
    if (t_detourDepth != 1 || t_pluginDepth != 0 || c == static_cast<void*>(g_context) || c == static_cast<void*>(g_context1)) return;
    g_gameShaderBinds.fetch_add(1, std::memory_order_relaxed);
    if (g_gameShaderCtx.load(std::memory_order_relaxed) == c) return;
    if (static_cast<ID3D11DeviceContext*>(c)->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
    g_gameShaderCtx.store(c, std::memory_order_release);
}

// The game's own raindrop shader bound on the followed context since the count was last taken (TakeRaindropBinds, once a
// frame): the game is drawing its raindrops on the cab's glass - the cabin's scene is being drawn, whatever the plugin made
// of the frame. Written and read on the thread that draws the frame.
std::uint32_t g_raindropBinds = 0;

template <int V>
void STDMETHODCALLTYPE PSSetShaderDetour(ID3D11DeviceContext* c, ID3D11PixelShader* ps, ID3D11ClassInstance* const* ci, UINT n) {
    Depth depth;
    if (Mine<mPSSetShader, V>(c)) {
        g_state.pixelShader = ps;
        if (IsRaindropObject(ps)) ++g_raindropBinds; // (a load and nothing more while no such shader is known)
    } else if (IsRaindropObject(ps)) {
        NoteGameShaderOn(c);
    }
    o_PSSetShader[V](c, ps, ci, n);
}
template <int V>
void STDMETHODCALLTYPE OMSetBlendStateDetour(ID3D11DeviceContext* c, ID3D11BlendState* bs, const FLOAT factor[4], UINT mask) {
    Depth depth;
    if (Mine<mOMSetBlendState, V>(c)) g_state.blend = bs;
    o_OMSetBlendState[V](c, bs, factor, mask);
}
template <int V>
void STDMETHODCALLTYPE OMSetDepthStencilStateDetour(ID3D11DeviceContext* c, ID3D11DepthStencilState* ds, UINT ref) {
    Depth depth;
    if (Mine<mOMSetDepthStencilState, V>(c)) g_state.depthStencil = ds;
    o_OMSetDepthStencilState[V](c, ds, ref);
}

template <int V>
void STDMETHODCALLTYPE PSSetShaderResourcesDetour(ID3D11DeviceContext* c, UINT start, UINT n, ID3D11ShaderResourceView* const* srvs) {
    Depth depth;
    // Only a frame capture wants these (SetShaderResourceReporting): the game makes this call for most of its draws.
    if (g_reportSrvs && Mine<mPSSetShaderResources, V>(c) && g_cb.onSetShaderResources && start < 4) {
        InFlight guard;
        g_cb.onSetShaderResources(start, n, srvs);
    }
    o_PSSetShaderResources[V](c, start, n, srvs);
}
template <int V>
void STDMETHODCALLTYPE DrawIndexedInstancedIndirectDetour(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT off) {
    Depth depth;
    o_DrawIndexedInstancedIndirect[V](c, b, off);
    if (Mine<mDrawIndexedInstancedIndirect, V>(c, true) && g_cb.onAfterDraw) {
        InFlight guard;
        g_cb.onAfterDraw(DrawKind::DrawIndirect, 0, 0);
    }
}
template <int V>
void STDMETHODCALLTYPE DrawInstancedIndirectDetour(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT off) {
    Depth depth;
    o_DrawInstancedIndirect[V](c, b, off);
    if (Mine<mDrawInstancedIndirect, V>(c, true) && g_cb.onAfterDraw) {
        InFlight guard;
        g_cb.onAfterDraw(DrawKind::DrawIndirect, 0, 0);
    }
}
template <int V>
void STDMETHODCALLTYPE DispatchDetour(ID3D11DeviceContext* c, UINT x, UINT y, UINT z) {
    Depth depth;
    o_Dispatch[V](c, x, y, z);
    if (Mine<mDispatch, V>(c) && g_cb.onAfterDraw) {
        InFlight guard;
        g_cb.onAfterDraw(DrawKind::Dispatch, x * y * z, 1);
    }
}
template <int V>
void STDMETHODCALLTYPE OMSetRenderTargetsDetour(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv) {
    Depth depth;
    if (Mine<mOMSetRenderTargets, V>(c)) {
        if (g_cb.onSetRenderTargets) {
            InFlight guard;
            HookClock clock;
            g_cb.onSetRenderTargets(n, rtvs, dsv);
        }
    } else if (Probed(c)) {
        ProbeTargets(n, rtvs, dsv);
    }
    o_OMSetRenderTargets[V](c, n, rtvs, dsv);
}
template <int V>
void STDMETHODCALLTYPE OMSetRTUAVDetour(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv,
                                        UINT uavStart, UINT nUav, ID3D11UnorderedAccessView* const* uavs, const UINT* counts) {
    Depth depth;
    if (Mine<mOMSetRTUAV, V>(c) && g_cb.onSetRenderTargets && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
        InFlight guard;
        g_cb.onSetRenderTargets(n, rtvs, dsv);
    }
    o_OMSetRTUAV[V](c, n, rtvs, dsv, uavStart, nUav, uavs, counts);
}
template <int V>
void STDMETHODCALLTYPE CopyResourceDetour(ID3D11DeviceContext* c, ID3D11Resource* dst, ID3D11Resource* src) {
    Depth depth;
    const bool mine = Mine<mCopyResource, V>(c);
    if (mine) {
        if (g_cb.onBeforeCopy) {
            InFlight guard;
            g_cb.onBeforeCopy(dst, src);
        }
    } else if (g_cb.onWatchedCopy && c == g_watchCtx.load(std::memory_order_relaxed) && t_detourDepth == 1 && t_pluginDepth == 0) {
        InFlight guard;
        g_cb.onWatchedCopy(c, dst, src);
    }
    o_CopyResource[V](c, dst, src);
    if (mine) {
        if (g_cb.onAfterCopy) {
            InFlight guard;
            g_cb.onAfterCopy(dst, src);
        }
    } else if (Probed(c)) {
        ProbeLine(std::format("CopyResource to {} from {}, called through {}", DescribeResource(dst), DescribeResource(src), CallerModules()));
    }
}
template <int V>
void STDMETHODCALLTYPE ResolveDetour(ID3D11DeviceContext* c, ID3D11Resource* dst, UINT ds, ID3D11Resource* src, UINT ss, DXGI_FORMAT f) {
    Depth depth;
    o_Resolve[V](c, dst, ds, src, ss, f);
    if (Mine<mResolve, V>(c)) {
        if (g_cb.onAfterCopy) {
            InFlight guard;
            g_cb.onAfterCopy(dst, src);
        }
    } else if (Probed(c)) {
        ProbeLine(std::format("ResolveSubresource to {} from {}, called through {}", DescribeResource(dst), DescribeResource(src), CallerModules()));
    }
}
template <int V>
void STDMETHODCALLTYPE ClearRTVDetour(ID3D11DeviceContext* c, ID3D11RenderTargetView* rtv, const FLOAT color[4]) {
    Depth depth;
    if (Mine<mClearRTV, V>(c) && g_cb.onClearRenderTarget) {
        InFlight guard;
        g_cb.onClearRenderTarget(rtv, color);
    }
    o_ClearRTV[V](c, rtv, color);
}
void NotifyDiscard(ID3D11View* view) {
    if (!view || !g_cb.onBeforeDiscard) return;
    Microsoft::WRL::ComPtr<ID3D11Resource> r;
    view->GetResource(&r);
    InFlight guard;
    g_cb.onBeforeDiscard(r.Get());
}
template <int V>
void STDMETHODCALLTYPE DiscardResourceDetour(ID3D11DeviceContext1* c, ID3D11Resource* r) {
    Depth depth;
    if (Mine<mDiscardResource, V>(c) && g_cb.onBeforeDiscard && r) {
        InFlight guard;
        g_cb.onBeforeDiscard(r);
    }
    o_DiscardResource[V](c, r);
}
template <int V>
void STDMETHODCALLTYPE DiscardViewDetour(ID3D11DeviceContext1* c, ID3D11View* view) {
    Depth depth;
    if (Mine<mDiscardView, V>(c)) NotifyDiscard(view);
    o_DiscardView[V](c, view);
}
template <int V>
void STDMETHODCALLTYPE DiscardView1Detour(ID3D11DeviceContext1* c, ID3D11View* view, const D3D11_RECT* rects, UINT n) {
    Depth depth;
    if (Mine<mDiscardView1, V>(c)) NotifyDiscard(view);
    o_DiscardView1[V](c, view, rects, n);
}
template <int V>
void STDMETHODCALLTYPE ClearDSVDetour(ID3D11DeviceContext* c, ID3D11DepthStencilView* dsv, UINT flags, FLOAT depthValue, UINT8 stencil) {
    Depth depth;
    if (Mine<mClearDSV, V>(c) && g_cb.onClearDepth) {
        InFlight guard;
        g_cb.onClearDepth(dsv, flags, depthValue, stencil);
    }
    o_ClearDSV[V](c, dsv, flags, depthValue, stencil);
}

bool IsConstantBuffer(ID3D11Resource* r, UINT* byteWidth) {
    D3D11_RESOURCE_DIMENSION dim;
    r->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return false;
    D3D11_BUFFER_DESC d;
    static_cast<ID3D11Buffer*>(r)->GetDesc(&d);
    *byteWidth = d.ByteWidth;
    return (d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0;
}

std::atomic<std::uint64_t> g_cbDiscard{0}, g_cbNoOverwrite{0}, g_cbOtherType{0}, g_cbUpdates{0}, g_cbOtherContext{0};
std::atomic<std::uint32_t> g_cbMaxDiscard{0}, g_cbMaxNoOverwrite{0};

void CountConstantMap(ID3D11DeviceContext* c, ID3D11Resource* r, D3D11_MAP type) {
    UINT size = 0;
    if (!IsConstantBuffer(r, &size)) return;
    if (c != g_context) {
        g_cbOtherContext.fetch_add(1, std::memory_order_relaxed);
    } else if (type == D3D11_MAP_WRITE_DISCARD) {
        g_cbDiscard.fetch_add(1, std::memory_order_relaxed);
        if (size > g_cbMaxDiscard.load(std::memory_order_relaxed)) g_cbMaxDiscard.store(size, std::memory_order_relaxed);
    } else if (type == D3D11_MAP_WRITE_NO_OVERWRITE) {
        g_cbNoOverwrite.fetch_add(1, std::memory_order_relaxed);
        if (size > g_cbMaxNoOverwrite.load(std::memory_order_relaxed)) g_cbMaxNoOverwrite.store(size, std::memory_order_relaxed);
    } else {
        g_cbOtherType.fetch_add(1, std::memory_order_relaxed);
    }
}

template <int V>
HRESULT STDMETHODCALLTYPE MapDetour(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* out) {
    Depth depth;
    const HRESULT hr = o_Map[V](c, r, sub, type, flags, out);
    const bool outer = t_detourDepth == 1; // not the same call going down through another hooked function
    if (SUCCEEDED(hr) && outer && g_scanConstants.load(std::memory_order_relaxed) && t_pluginDepth == 0) CountConstantMap(c, r, type);
    if (SUCCEEDED(hr) && out && g_scanConstants.load(std::memory_order_relaxed) && Mine<mMap, V>(c) && type == D3D11_MAP_WRITE_DISCARD) {
        UINT size = 0;
        if (IsConstantBuffer(r, &size)) {
            MappedCb m{out->pData, size, nullptr, g_counts.frames};
            auto old = g_mapped.find(r);
            if (old != g_mapped.end() && old->second.shadow) ShadowUnmapMissed("mapped again"); // its last Unmap went unseen
            // (and any other shadowed map still open two frames on, on this thread, the one the maps come from)
            if (g_shadowOn.load(std::memory_order_relaxed))
                for (auto it = g_mapped.begin(); it != g_mapped.end();) {
                    if (it->second.shadow && it->first != r && it->second.frame + 2 <= g_counts.frames) {
                        ShadowUnmapMissed("still mapped two frames later");
                        it = g_mapped.erase(it);
                    } else {
                        ++it;
                    }
                }
            // (the table's Unmap may be one not hooked yet: Direct3D changes a method's entry at its first call in a mode, and the
            // table is looked at again only when a draw's, a map's or a state call's entry moves - looked at here, then)
            bool unmapSeen = false;
            if (g_shadowOn.load(std::memory_order_relaxed) && !g_shadowBroken && size >= kShadowMinBytes && sub == 0) {
                unmapSeen = UnmapHooked(c);
                if (!unmapSeen && g_follow && c == static_cast<void*>(g_context)) {
                    g_current[mUnmap] = nullptr; // (SyncFunctions only hooks entries that moved since its last look)
                    SyncFunctions();
                    unmapSeen = UnmapHooked(c);
                }
            }
            if (unmapSeen) {
                if (void* block = ShadowFor(r, size)) {
                    m.shadow = &g_shadows.find(r)->second;
                    out->pData = block;
                    g_shadowMaps.fetch_add(1, std::memory_order_relaxed);
                }
            }
            g_mapped[r] = m;
        }
    }
    return hr;
}
template <int V>
void STDMETHODCALLTYPE UnmapDetour(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub) {
    Depth depth;
    if (!g_mapped.empty()) {
        const bool mine = Mine<mUnmap, V>(c);
        auto it = g_mapped.find(r);
        // A shadowed map's Unmap is the game's buffer's in any case (also one that comes past the context's table): what was
        // written into the shadow must reach the buffer before the real Unmap.
        const bool shadowed = it != g_mapped.end() && it->second.shadow && t_detourDepth == 1 &&
                              (c == static_cast<void*>(g_context) || c == static_cast<void*>(g_context1));
        if (it != g_mapped.end() && (mine || shadowed)) {
            if (it->second.shadow) FlushShadow(it->second);
            if (g_cb.onConstantData && g_scanConstants.load(std::memory_order_relaxed)) {
                InFlight guard;
                t_ordinaryData = it->second.shadow != nullptr;
                g_cb.onConstantData(static_cast<ID3D11Buffer*>(r), it->second.shadow ? it->second.shadow->base : it->second.data, it->second.size);
                t_ordinaryData = false;
            }
            g_mapped.erase(it);
        }
    }
    o_Unmap[V](c, r, sub);
}
template <int V>
void STDMETHODCALLTYPE UpdateSubresourceDetour(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* data,
                                               UINT rowPitch, UINT depthPitch) {
    Depth depth;
    const bool outer = t_detourDepth == 1;
    if (outer && g_scanConstants.load(std::memory_order_relaxed) && t_pluginDepth == 0) g_cbUpdates.fetch_add(1, std::memory_order_relaxed);
    if (data && !box && g_scanConstants.load(std::memory_order_relaxed) && Mine<mUpdateSubresource, V>(c) && g_cb.onConstantData) {
        UINT size = 0;
        if (IsConstantBuffer(r, &size)) {
            InFlight guard;
            t_ordinaryData = true; // (the game's own memory)
            g_cb.onConstantData(static_cast<ID3D11Buffer*>(r), data, size);
            t_ordinaryData = false;
        }
    }
    o_UpdateSubresource[V](c, r, sub, box, data, rowPitch, depthPitch);
}

// The detours of variant `V` and where their originals go.
template <int V>
void RegisterVariant() {
    auto set = [](int m, void* detour, void* original) {
        g_detour[m][V] = detour;
        g_original[m][V] = static_cast<void**>(original);
    };
    set(mPSSetShaderResources, reinterpret_cast<void*>(&PSSetShaderResourcesDetour<V>), &o_PSSetShaderResources[V]);
    set(mDrawIndexed, reinterpret_cast<void*>(&DrawIndexedDetour<V>), &o_DrawIndexed[V]);
    set(mDraw, reinterpret_cast<void*>(&DrawDetour<V>), &o_Draw[V]);
    set(mMap, reinterpret_cast<void*>(&MapDetour<V>), &o_Map[V]);
    set(mUnmap, reinterpret_cast<void*>(&UnmapDetour<V>), &o_Unmap[V]);
    set(mDrawIndexedInstanced, reinterpret_cast<void*>(&DrawIndexedInstancedDetour<V>), &o_DrawIndexedInstanced[V]);
    set(mDrawInstanced, reinterpret_cast<void*>(&DrawInstancedDetour<V>), &o_DrawInstanced[V]);
    set(mPSSetShader, reinterpret_cast<void*>(&PSSetShaderDetour<V>), &o_PSSetShader[V]);
    set(mOMSetRenderTargets, reinterpret_cast<void*>(&OMSetRenderTargetsDetour<V>), &o_OMSetRenderTargets[V]);
    set(mOMSetBlendState, reinterpret_cast<void*>(&OMSetBlendStateDetour<V>), &o_OMSetBlendState[V]);
    set(mOMSetDepthStencilState, reinterpret_cast<void*>(&OMSetDepthStencilStateDetour<V>), &o_OMSetDepthStencilState[V]);
    set(mOMSetRTUAV, reinterpret_cast<void*>(&OMSetRTUAVDetour<V>), &o_OMSetRTUAV[V]);
    set(mDrawIndexedInstancedIndirect, reinterpret_cast<void*>(&DrawIndexedInstancedIndirectDetour<V>), &o_DrawIndexedInstancedIndirect[V]);
    set(mDrawInstancedIndirect, reinterpret_cast<void*>(&DrawInstancedIndirectDetour<V>), &o_DrawInstancedIndirect[V]);
    set(mDispatch, reinterpret_cast<void*>(&DispatchDetour<V>), &o_Dispatch[V]);
    set(mCopyResource, reinterpret_cast<void*>(&CopyResourceDetour<V>), &o_CopyResource[V]);
    set(mUpdateSubresource, reinterpret_cast<void*>(&UpdateSubresourceDetour<V>), &o_UpdateSubresource[V]);
    set(mClearRTV, reinterpret_cast<void*>(&ClearRTVDetour<V>), &o_ClearRTV[V]);
    set(mClearDSV, reinterpret_cast<void*>(&ClearDSVDetour<V>), &o_ClearDSV[V]);
    set(mResolve, reinterpret_cast<void*>(&ResolveDetour<V>), &o_Resolve[V]);
    set(mDiscardResource, reinterpret_cast<void*>(&DiscardResourceDetour<V>), &o_DiscardResource[V]);
    set(mDiscardView, reinterpret_cast<void*>(&DiscardViewDetour<V>), &o_DiscardView[V]);
    set(mDiscardView1, reinterpret_cast<void*>(&DiscardView1Detour<V>), &o_DiscardView1[V]);
}
static_assert(kVariants == 8, "RegisterVariants lists the variants one by one");
void RegisterVariants() {
    RegisterVariant<0>();
    RegisterVariant<1>();
    RegisterVariant<2>();
    RegisterVariant<3>();
    RegisterVariant<4>();
    RegisterVariant<5>();
    RegisterVariant<6>();
    RegisterVariant<7>();
}

// The variant hooked on the function the followed context's table holds for `method` now (0 when it is not hooked).
int CurrentVariant(int method, void* context) {
    void* entry = TableOf(context)[kVtableIndex[method]];
    for (int v = 0; v < g_variants[method]; ++v)
        if (g_addr[method][v] == entry) return v;
    return 0;
}

} // namespace

PluginD3DScope::PluginD3DScope() { ++t_pluginDepth; }
PluginD3DScope::~PluginD3DScope() { --t_pluginDepth; }

void SetConstantScanning(bool enabled) { g_scanConstants.store(enabled, std::memory_order_relaxed); }
void SetConstantShadow(bool enabled) { g_shadowOn.store(enabled, std::memory_order_relaxed); }
bool ConstantShadowEnabled() { return g_shadowOn.load(std::memory_order_relaxed) && !g_shadowBroken; }
bool ConstantDataInOrdinaryMemory() { return t_ordinaryData; }
ShadowStats TakeShadowStats() {
    ShadowStats s;
    s.maps = g_shadowMaps.exchange(0, std::memory_order_relaxed);
    s.bytes = g_shadowBytes.exchange(0, std::memory_order_relaxed);
    s.ns = g_shadowNs.exchange(0, std::memory_order_relaxed);
    s.fullCopies = g_shadowFull.exchange(0, std::memory_order_relaxed);
    s.broken = g_shadowBroken;
    return s;
}
std::uint64_t ContextCallCount() { return g_contextCalls; }
void SetShaderResourceReporting(bool enabled) { g_reportSrvs = enabled; }

HookTiming TakeHookTiming(bool measureNext) {
    HookTiming t;
    t.draws = g_frameDraws;
    t.calls = g_frameCalls;
    ++g_counts.frames;
    // The table as the frame ends (a context no hooked call reaches any more is looked at here).
    if (g_context && !g_firstSync && TableMoved(TableOf(g_context))) SyncFunctions();
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const std::uint64_t tsc = __rdtsc();
    if (g_timing && now.QuadPart > g_qpcAtFrame.QuadPart && tsc > g_tscAtFrame) {
        if (g_spanOverheadTicks < 0.0) {
            // What one span costs by itself: two clock reads back to back, of which about one falls inside the span.
            // (a pair that comes out backwards or far apart - the thread moved between cores - is left out)
            std::int64_t sum = 0;
            int pairs = 0;
            for (int i = 0; i < 2048; ++i) {
                const std::uint64_t a = __rdtsc();
                const std::int64_t d = static_cast<std::int64_t>(__rdtsc() - a);
                if (d > 0 && d < 5000) {
                    sum += d;
                    ++pairs;
                }
            }
            g_spanOverheadTicks = pairs > 0 ? static_cast<double>(sum) / pairs : 0.0;
        }
        // The processor clock's rate from this frame's two readings of both clocks.
        const double seconds = static_cast<double>(now.QuadPart - g_qpcAtFrame.QuadPart) / static_cast<double>(freq.QuadPart);
        const double ticksPerMs = static_cast<double>(tsc - g_tscAtFrame) / (seconds * 1000.0);
        // Not subtracted: the callbacks of a draw take about as long as a clock read (session 142m: the difference came out
        // at zero), so the reading is given whole, as an upper bound, with the clock's own share beside it.
        if (ticksPerMs > 0.0) {
            t.measured = true;
            t.ms = static_cast<double>(g_hookTsc) / ticksPerMs;
            t.clockMs = g_spanOverheadTicks * g_hookSpans / ticksPerMs;
        }
    }
    g_frameDraws = g_frameCalls = 0;
    g_hookTsc = 0;
    g_hookSpans = 0;
    g_timing = measureNext;
    g_qpcAtFrame = now;
    g_tscAtFrame = tsc;
    return t;
}

ConstantUploadStats TakeConstantUploadStats() {
    ConstantUploadStats s;
    s.discard = g_cbDiscard.exchange(0);
    s.noOverwrite = g_cbNoOverwrite.exchange(0);
    s.otherType = g_cbOtherType.exchange(0);
    s.updates = g_cbUpdates.exchange(0);
    s.otherContext = g_cbOtherContext.exchange(0);
    s.maxDiscard = g_cbMaxDiscard.exchange(0);
    s.maxNoOverwrite = g_cbMaxNoOverwrite.exchange(0);
    return s;
}
const GameStateIds& CurrentGameState() { return g_state; }

void ReplayDraw(ID3D11DeviceContext* c, const DrawArgs& a) {
    // Through the function the context's table holds now, past its detour.
    switch (a.kind) {
    case DrawKind::Draw:
        if (auto f = o_Draw[CurrentVariant(mDraw, c)]) f(c, a.count, a.start);
        break;
    case DrawKind::DrawIndexed:
        if (auto f = o_DrawIndexed[CurrentVariant(mDrawIndexed, c)]) f(c, a.count, a.start, a.baseVertex);
        break;
    case DrawKind::DrawInstanced:
        if (auto f = o_DrawInstanced[CurrentVariant(mDrawInstanced, c)]) f(c, a.count, a.instances, a.start, a.startInstance);
        break;
    case DrawKind::DrawIndexedInstanced:
        if (auto f = o_DrawIndexedInstanced[CurrentVariant(mDrawIndexedInstanced, c)]) f(c, a.count, a.instances, a.start, a.baseVertex, a.startInstance);
        break;
    default: break;
    }
}
bool ConstantScanningEnabled() { return g_scanConstants.load(std::memory_order_relaxed); }
void SetTableFollowing(bool on) { g_follow = on; }

std::string CallerModules() {
    void* frames[32];
    const USHORT n = CaptureStackBackTrace(1, 32, frames, nullptr);
    std::string text, last;
    for (USHORT i = 0; i < n; ++i) {
        HMODULE mod = nullptr;
        char path[MAX_PATH] = {};
        std::string name = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(frames[i]), &mod) && mod &&
            GetModuleFileNameA(mod, path, sizeof(path))) {
            const char* slash = std::strrchr(path, '\\');
            name = slash ? slash + 1 : path;
        }
        if (name == last) continue;
        if (!text.empty()) text += " < ";
        text += name;
        last = name;
    }
    return text.empty() ? std::string("unknown") : text;
}

OtherDrawing BusiestOtherContext() {
    OtherDrawing best;
    for (OtherContext& o : g_others) {
        void* c = o.ctx.load(std::memory_order_relaxed);
        if (!c || c == static_cast<void*>(g_context) || !o.described.load(std::memory_order_acquire)) continue;
        const std::uint64_t draws = o.allDraws.load(std::memory_order_relaxed);
        if (draws <= best.draws) continue;
        best.context = c;
        best.draws = draws;
        best.immediate = o.immediate;
        best.otherDevice = o.otherDevice;
    }
    return best;
}

void WatchOtherContext(void* context) { g_watchCtx.store(context, std::memory_order_relaxed); }

void* GameShaderContext(std::uint64_t* binds) {
    if (binds) *binds = g_gameShaderBinds.load(std::memory_order_relaxed);
    return g_gameShaderCtx.load(std::memory_order_acquire);
}

std::uint32_t TakeRaindropBinds() {
    const std::uint32_t n = g_raindropBinds;
    g_raindropBinds = 0;
    return n;
}

bool FollowContext(ID3D11DeviceContext* context) {
    if (!context || context == g_context) return false;
    g_watchCtx.store(nullptr, std::memory_order_relaxed);
    g_gameShaderCtx.store(nullptr, std::memory_order_relaxed); // (the one followed from now on, or one left behind)
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    context->GetDevice(&dev);
    g_context = context;
    g_device = dev.Get(); // identity only
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> c1;
    g_context1 = SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&c1))) ? c1.Get() : nullptr; // the context outlives the hooks
    for (const auto& [resource, m] : g_mapped)
        if (m.shadow) ShadowUnmapMissed("the context changed");
    g_mapped.clear();
    g_state = GameStateIds{};
    // Its table may hold other functions than the first context's (a graphics mod's own): they are hooked as they show.
    for (void*& entry : g_current) entry = nullptr;
    SyncFunctions();
    LogInfo("Context followed now: immediate of device {} (feature level {:#x}, creation flags {:#x}), Draw at {}", static_cast<void*>(g_device),
            g_device ? static_cast<unsigned>(g_device->GetFeatureLevel()) : 0u, g_device ? g_device->GetCreationFlags() : 0u,
            Where(TableOf(context)[kVtableIndex[mDraw]]));
    return true;
}

void ProbeOtherContext(void* context, int lines) {
    g_probeLeft.store(lines, std::memory_order_relaxed);
    g_probeCtx.store(context, std::memory_order_relaxed);
}

std::string ContextReport() {
    if (!g_context) return "no context followed";
    const Counts c = g_counts;
    g_counts = Counts{};
    const std::uint64_t other = g_otherCalls.exchange(0), otherDraws = g_otherDraws.exchange(0), unlisted = g_otherUnlisted.exchange(0);
    std::string text = std::format("in {} frames: the game's {} (draws {}), the plugin's own {}, on other contexts {} (draws {}), past the context's table {}; "
                                   "the table changed {} times, {} functions hooked after the first set",
                                   c.frames, c.game, c.gameDraws, c.plugin, other, otherDraws, c.below, c.moves, c.added);
    // The functions of a draw and of a map: every one hooked, the table's present one marked.
    for (int m : {static_cast<int>(mDraw), static_cast<int>(mMap), static_cast<int>(mOMSetRenderTargets)}) {
        void* now = TableOf(g_context)[kVtableIndex[m]];
        text += std::format("; {}:", kMethodName[m] + 5);
        bool listed = false;
        for (int v = 0; v < g_variants[m]; ++v) {
            text += std::format(" {}{}", Where(g_addr[m][v]), g_addr[m][v] == now ? " (now)" : "");
            listed = listed || g_addr[m][v] == now;
        }
        if (!listed) text += std::format(" {} (now, NOT hooked)", Where(now));
    }
    Microsoft::WRL::ComPtr<ID3D11Multithread> mt;
    if (SUCCEEDED(g_context->QueryInterface(IID_PPV_ARGS(&mt)))) text += std::format("; multithread protection {}", mt->GetMultithreadProtected() ? "ON" : "off");
    for (OtherContext& o : g_others) {
        if (!o.ctx.load(std::memory_order_relaxed) || !o.described.load(std::memory_order_acquire)) continue;
        const std::uint64_t calls = o.calls.exchange(0), draws = o.draws.exchange(0);
        text += std::format("; other: {}: {} calls, {} draws, the last draw on thread {}", o.info, calls, draws, o.drawThread.load(std::memory_order_relaxed));
    }
    if (unlisted) text += std::format("; {} calls on further contexts", unlisted);
    return text;
}

bool InstallContextHooks(ID3D11DeviceContext* context, const ContextCallbacks& callbacks) {
    g_context = context;
    g_cb = callbacks;
    RegisterVariants();
    {
        Microsoft::WRL::ComPtr<ID3D11Device> dev;
        context->GetDevice(&dev);
        g_device = dev.Get(); // identity only
    }
    void** v = TableOf(context);
    char mod[MAX_PATH];
    LogInfo("ID3D11DeviceContext vtable belongs to {}", ModuleNameOf(v[13], mod, sizeof(mod)));
    // The discard methods of ID3D11DeviceContext1: the game can throw a buffer's contents away once it is done with it, the
    // scene depth included (2026-11-04: the depth read after the game's drop pass was garbage over most of the screen).
    // Optional: without them only the capture point is later.
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> c1;
    if (SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&c1)))) {
        g_context1 = c1.Get(); // the context outlives the hooks; no reference kept
    } else {
        LogInfo("The game's context has no ID3D11DeviceContext1: its discards are not hooked");
    }
    g_firstSync = true;
    g_firstSyncOk = true;
    SyncFunctions();
    Microsoft::WRL::ComPtr<ID3D11Multithread> mt;
    const bool hasMt = SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&mt)));
    LogInfo("Context followed: {} of device {} (feature level {:#x}, creation flags {:#x}), multithread protection {}; its functions are hooked as its "
            "table shows them: Direct3D puts others in after a flush and with multithread protection",
            context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED ? "deferred" : "immediate", static_cast<void*>(g_device),
            g_device ? static_cast<unsigned>(g_device->GetFeatureLevel()) : 0u, g_device ? g_device->GetCreationFlags() : 0u,
            hasMt ? (mt->GetMultithreadProtected() ? "ON" : "off") : "unknown");
    return g_firstSyncOk;
}

} // namespace rr::hooks
