#pragma once
// Hooks on the game's immediate ID3D11DeviceContext. They let the plugin follow the structure of each frame
// (render-target bindings, depth clears, the first draw onto the back buffer) and inject its composite
// before the game draws the HUD. Calls made by the plugin itself are excluded with a thread-local guard.

#include <d3d11.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace rr::hooks {

enum class DrawKind : unsigned { Draw, DrawIndexed, DrawInstanced, DrawIndexedInstanced, DrawIndirect, Dispatch };

// Complete arguments of a draw call, so the plugin can replay the game's geometry with its own shaders.
struct DrawArgs {
    DrawKind kind = DrawKind::Draw;
    UINT count = 0;          // vertices or indices per instance
    UINT instances = 1;
    UINT start = 0;          // first vertex / first index
    INT baseVertex = 0;      // indexed draws
    UINT startInstance = 0;
};

struct ContextCallbacks {
    void (*onSetRenderTargets)(UINT numViews, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv) = nullptr;
    void (*onSetShaderResources)(UINT startSlot, UINT numViews, ID3D11ShaderResourceView* const* srvs) = nullptr;
    // Before every direct draw; true drops the game's draw (no after-draw callbacks follow).
    bool (*onBeforeDraw)(DrawKind kind, UINT vertexOrIndexCount, UINT instanceCount) = nullptr;
    void (*onAfterDraw)(DrawKind kind, UINT vertexOrIndexCount, UINT instanceCount) = nullptr;
    // After every direct (non-indirect) draw, with its complete arguments; the game's pipeline state is still bound.
    void (*onAfterDrawArgs)(const DrawArgs& args) = nullptr;
    void (*onClearDepth)(ID3D11DepthStencilView* dsv, UINT flags, float depth, UINT8 stencil) = nullptr;
    void (*onClearRenderTarget)(ID3D11RenderTargetView* rtv, const FLOAT color[4]) = nullptr;
    void (*onAfterCopy)(ID3D11Resource* dst, ID3D11Resource* src) = nullptr;
    // Before a CopyResource on the followed context, the plugin's own left out.
    void (*onBeforeCopy)(ID3D11Resource* dst, ID3D11Resource* src) = nullptr;
    // Before a CopyResource on the watched context (WatchOtherContext), on the thread that makes the call.
    void (*onWatchedCopy)(ID3D11DeviceContext* context, ID3D11Resource* dst, ID3D11Resource* src) = nullptr;
    // Before the game discards a resource or a view of one (ID3D11DeviceContext1 DiscardResource / DiscardView / DiscardView1):
    // its contents are undefined afterwards.
    void (*onBeforeDiscard)(ID3D11Resource* resource) = nullptr;
    // Constant-buffer contents written by the game (only called while scanning is enabled). ConstantDataInOrdinaryMemory tells
    // whether `data` may be read as it is (a shadow) or lies in the mapped memory, which may be write-combined.
    void (*onConstantData)(ID3D11Buffer* buffer, const void* data, std::size_t size) = nullptr;
};

// Installs the hooks on the methods of `context` (the game's immediate context). Only calls made on this exact
// context object are reported. Direct3D rewrites a context's table of methods as it goes (after a flush, with multithread
// protection): every function the table comes to hold for a hooked method is hooked when it shows (d3d11_hooks.cpp).
bool InstallContextHooks(ID3D11DeviceContext* context, const ContextCallbacks& callbacks);
// Diagnostics, for the log: whose the hooked calls were since the last report (the game's on the followed context, the
// plugin's own, other contexts' with what those are, calls past the context's table), how often the table changed, the
// functions hooked for a draw and a map with the table's present one marked, multithread protection. Resets the counts.
std::string ContextReport();
// For the developer's tests only: with `on` false the hooks stay on the functions the table held when they went in, as before
// 2026-11-10 (the fault to reproduce). Called before InstallContextHooks.
void SetTableFollowing(bool on);
// The modules the current call came through, nearest first, each once in a row: "NvPresent64.dll < dxgi.dll < eurotrucks2.exe".
std::string CallerModules();
// Follows another immediate context from now on (the callbacks stay): the game draws on another device than the one its frames
// are presented through, which was the one found at the first Present. Called from inside a call of that context's (its
// onWatchedCopy), on the thread that owns it.
bool FollowContext(ID3D11DeviceContext* context);
// A context that is not followed whose CopyResource calls are reported (onWatchedCopy); null: none.
void WatchOtherContext(void* context);
// Among the contexts that are not followed and whose calls reach the hooks, the one with most draws since it was first seen.
struct OtherDrawing {
    void* context = nullptr; // identity only
    std::uint64_t draws = 0;
    bool immediate = false;   // an immediate context
    bool otherDevice = false; // of another device than the followed context's
};
OtherDrawing BusiestOtherContext();
// An immediate context, not the followed one, on which a pixel shader known by its content to be the game's was bound
// (hooks/shader_hooks.h: IsRaindropObject): the game draws there, whatever each context's draw counts say. Identity only;
// null: none seen. `binds`: how many such calls there were on contexts that are not the followed one.
void* GameShaderContext(std::uint64_t* binds = nullptr);
// How many times the game bound its own raindrop shader (known by its content) on the followed context since the last call:
// called once a frame, on the thread that draws it. Above zero: the game drew its raindrops on the cab's glass in that frame.
std::uint32_t TakeRaindropBinds();
// Diagnostics: logs the next `lines` render-target bindings and copies of that context, with its draws in between.
void ProbeOtherContext(void* context, int lines);
// Enables reporting of constant buffer writes (Map/Unmap with WRITE_DISCARD and UpdateSubresource).
void SetConstantScanning(bool enabled);
// Diagnostics: hooked calls seen so far (any context), and whether constant scanning is on.
std::uint64_t ContextCallCount();
// How the game writes its constant buffers (diagnostics, counted since the last call, which resets them): maps of a constant
// buffer on its immediate context by type, the largest of each, UpdateSubresource calls, and maps on any other context.
struct ConstantUploadStats {
    std::uint64_t discard = 0, noOverwrite = 0, otherType = 0, updates = 0, otherContext = 0;
    std::uint32_t maxDiscard = 0, maxNoOverwrite = 0;
};
ConstantUploadStats TakeConstantUploadStats();
bool ConstantScanningEnabled();

// The shadow of the game's big constant buffers (2026-11-12). Where reading the memory the game maps for its constants is slow
// (a player's RX 6700 XT and Ryzen 5 1600X: 15 MB/s, 3 to 15 ms a frame and a ~66 ms frame at every scan), the game's
// WRITE_DISCARD maps of its constant buffers of 256 KB and over are given a copy in ordinary memory instead, while the plugin
// reads them (SetConstantScanning): the game writes there, and at its Unmap the pages it wrote (Windows' write watch) go to the
// buffer's own memory before the real Unmap. The plugin reads the copy at the speed of ordinary memory, the same frame, the same
// data. A shadowed map whose Unmap was never seen (a function of the context's that is not hooked) turns it off for the session.
void SetConstantShadow(bool enabled);
bool ConstantShadowEnabled();
// Inside onConstantData: the data lies in ordinary memory (a shadow, or the game's own memory of an UpdateSubresource).
bool ConstantDataInOrdinaryMemory();
struct ShadowStats {
    std::uint64_t maps = 0;       // maps given a shadow
    std::uint64_t bytes = 0;      // written pages copied to the game's buffers
    std::uint64_t ns = 0;         // time of those copies
    std::uint64_t fullCopies = 0; // copies of a whole buffer (the write watch failed)
    bool broken = false;          // turned off for the session (an Unmap not seen)
};
ShadowStats TakeShadowStats(); // counted since the last call

// The game's current pixel shader / blend state / depth-stencil state on its context (identities, updated by hooks;
// the plugin's own state changes are not recorded). Valid while bound, i.e. inside the game's draw callbacks.
struct GameStateIds {
    ID3D11PixelShader* pixelShader = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* depthStencil = nullptr;
};

// The game's PSSetShaderResources calls are reported (onSetShaderResources) only while this is on: a frame capture wants them,
// nothing else does, and the game makes that call for most of its draws.
void SetShaderResourceReporting(bool enabled);

// What the detours themselves cost the game's render thread. Draws and state calls are counted every frame; the time spent in
// the detours and their callbacks (not in the game's own calls they forward) is measured on the frames asked for - a
// processor-clock read at each end of a detour, so a measured frame is itself a little slower. Called once a frame, at
// Present: returns the frame just ended and says whether the next one is measured.
struct HookTiming {
    bool measured = false;     // ms is this frame's
    double ms = 0.0;           // inside the detours and their callbacks, as the clock read it: an upper bound...
    double clockMs = 0.0;      // ...that holds about this much of the clock's own reads (one per timed span)
    std::uint32_t draws = 0;   // the game's draw calls
    std::uint32_t calls = 0;   // every hooked call of the game's (draws included)
};
HookTiming TakeHookTiming(bool measureNext);
const GameStateIds& CurrentGameState();

// Issues `args` again with the current pipeline state through the original (unhooked) entry points.
void ReplayDraw(ID3D11DeviceContext* context, const DrawArgs& args);

// RAII guard: D3D calls issued by the plugin inside this scope bypass every callback.
struct PluginD3DScope {
    PluginD3DScope();
    ~PluginD3DScope();
    PluginD3DScope(const PluginD3DScope&) = delete;
    PluginD3DScope& operator=(const PluginD3DScope&) = delete;
};

} // namespace rr::hooks
