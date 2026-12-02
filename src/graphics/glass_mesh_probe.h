#pragma once
// Developer probe (test harness `dump_glass <name>`): for one frame, the vertex-shader constants of every draw in the cabin's
// depth range and the geometry buffers of the cabin's glass draws, written raw for offline study (tools/glass_probe.py). It
// answers what the game itself draws its glass with: the mesh in model space and the matrices of the frame. Nothing here runs
// unless the harness asks.

#include <d3d11_1.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "hooks/d3d11_hooks.h"

namespace rr::gfx {

class GlassMeshProbe {
public:
    // The next frame whose draws arrive is written into `folder` (created) as `<name>_index.json`, `<name>_cb.bin` and one
    // `<name>_buf_<n>.bin` per geometry buffer. `everyDraw`: the constants of every draw of the frame, not only the cabin's.
    void Request(const std::filesystem::path& folder, const std::string& name, bool everyDraw);
    bool Armed() const { return state_ != State::Idle; }
    // Inside a game draw, the game's state still bound, on its render thread. `glass`: a glass draw the plugin replays.
    void OnDraw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const hooks::DrawArgs& a, std::uint64_t frame, UINT pass, UINT draw, bool transparentPass,
                bool glass);
    // At the end of that frame: maps what was copied and writes the files. `context`: JSON members for the index (no braces).
    void Finish(ID3D11DeviceContext* ctx, std::uint64_t frame, const std::string& context);

private:
    enum class State { Idle, Armed, Capturing };
    struct Cb {
        const void* buffer = nullptr;
        UINT first = 0, count = 0, total = 0; // the bound range and the buffer's size, in 16-byte constants
        UINT copied = 0;                      // constants copied
        std::uint64_t at = 0;                 // their byte offset in the constants file
    };
    struct Rec {
        UINT pass = 0, draw = 0;
        bool transparent = false, glass = false;
        hooks::DrawArgs args;
        D3D11_VIEWPORT vp{};
        const void* vs = nullptr;
        const void* ps = nullptr;
        const void* layout = nullptr;
        const void* blend = nullptr;
        const void* depthStencil = nullptr;
        UINT topology = 0;
        struct Vb {
            const void* buffer = nullptr;
            UINT stride = 0, offset = 0, bytes = 0;
            int blob = -1;
        } vb[4];
        const void* ib = nullptr;
        UINT ibFormat = 0, ibOffset = 0, ibBytes = 0;
        int ibBlob = -1;
        Cb vscb[4];
    };
    struct Blob {
        Microsoft::WRL::ComPtr<ID3D11Buffer> staging;
        UINT bytes = 0;
    };
    int CopyWhole(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Buffer* source, UINT bytes);

    State state_ = State::Idle;
    bool everyDraw_ = false;
    std::filesystem::path folder_;
    std::string name_;
    std::uint64_t frame_ = 0;
    std::vector<Rec> recs_;
    std::vector<Blob> blobs_;
    std::unordered_map<const void*, int> blobOf_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbStaging_;
    std::uint64_t cbUsed_ = 0, cbCapacity_ = 0, blobBytes_ = 0;
    UINT skipped_ = 0;
};

// What the game's own glass panes are, read from its memory (the engine's interior_glass objects of the player's vehicle): JSON
// members for the probe's index. Offsets of Euro Truck Simulator 2 1.62.3.3 only; every read is guarded and checked.
std::string EnginePanesJson();

} // namespace rr::gfx
