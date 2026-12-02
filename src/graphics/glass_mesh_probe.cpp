#include "graphics/glass_mesh_probe.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>

#include "graphics/d3d_util.h"
#include "utils/log.h"
#include "utils/seh.h"

namespace rr::gfx {

namespace {

constexpr std::uint64_t kCbCapacity = 48ull << 20;    // constants kept for one frame
constexpr std::uint64_t kBlobBudget = 512ull << 20;   // geometry buffers kept for one frame
constexpr UINT kMaxRecords = 12000;

std::string Ptr(const void* p) { return std::format("\"{:x}\"", reinterpret_cast<std::uintptr_t>(p)); }

template <class T>
bool Peek(std::uintptr_t address, T& out) {
    if (address < 0x10000 || address > 0x7FFFFFFEFFFFull) return false;
    return GuardedInvoke([&] { std::memcpy(&out, reinterpret_cast<const void*>(address), sizeof(T)); });
}

std::string Floats(std::uintptr_t address, int n) {
    std::string s = "[";
    for (int i = 0; i < n; ++i) {
        float f = 0.0f;
        if (!Peek(address + 4ull * i, f)) return "null";
        if (!std::isfinite(f)) s += i ? ",null" : "null"; // (a word that is no float: JSON has no nan)
        else s += std::format("{}{:.9g}", i ? "," : "", f);
    }
    return s + "]";
}

std::string Hex(std::uintptr_t address, int bytes) {
    std::string s = "\"";
    for (int i = 0; i < bytes; ++i) {
        std::uint8_t b = 0;
        if (!Peek(address + i, b)) return "null";
        s += std::format("{:02x}", b);
    }
    return s + "\"";
}

} // namespace

void GlassMeshProbe::Request(const std::filesystem::path& folder, const std::string& name, bool everyDraw) {
    folder_ = folder;
    name_ = name;
    everyDraw_ = everyDraw;
    recs_.clear();
    blobs_.clear();
    blobOf_.clear();
    cbUsed_ = 0;
    blobBytes_ = 0;
    skipped_ = 0;
    state_ = State::Armed;
}

int GlassMeshProbe::CopyWhole(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Buffer* source, UINT bytes) {
    if (!source || !bytes) return -1;
    if (auto it = blobOf_.find(source); it != blobOf_.end()) return it->second;
    if (blobBytes_ + bytes > kBlobBudget) return -1;
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = bytes;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Blob b;
    if (FAILED(dev->CreateBuffer(&d, nullptr, &b.staging))) return -1;
    ctx->CopyResource(b.staging.Get(), source);
    b.bytes = bytes;
    blobBytes_ += bytes;
    blobs_.push_back(std::move(b));
    const int index = static_cast<int>(blobs_.size()) - 1;
    blobOf_.emplace(source, index);
    return index;
}

void GlassMeshProbe::OnDraw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const hooks::DrawArgs& a, std::uint64_t frame, UINT pass, UINT draw,
                            bool transparentPass, bool glass) {
    if (state_ == State::Idle || !dev || !ctx) return;
    if (state_ == State::Armed) {
        // (a request is made at a Present, between two frames: the first draw seen is the first of its frame)
        frame_ = frame;
        state_ = State::Capturing;
    }
    if (frame != frame_) return;
    hooks::PluginD3DScope scope;
    UINT nvp = 1;
    D3D11_VIEWPORT vp{};
    ctx->RSGetViewports(&nvp, &vp);
    const bool cabin = nvp && vp.MinDepth >= 0.5f;
    if (!cabin && !everyDraw_) return;
    glass = glass && cabin; // the cabin's own glass: the nearest part of the viewport's depth range
    if (recs_.size() >= kMaxRecords) {
        ++skipped_;
        return;
    }
    if (!cbStaging_) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = static_cast<UINT>(kCbCapacity);
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateBuffer(&d, nullptr, &cbStaging_))) {
            LogWarn("Glass probe: no staging buffer for the constants");
            state_ = State::Idle;
            return;
        }
        cbCapacity_ = kCbCapacity;
    }
    Rec r;
    r.pass = pass;
    r.draw = draw;
    r.transparent = transparentPass;
    r.glass = glass;
    r.args = a;
    r.vp = vp;
    {
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        ComPtr<ID3D11InputLayout> il;
        ctx->VSGetShader(&vs, nullptr, nullptr);
        ctx->PSGetShader(&ps, nullptr, nullptr);
        ctx->IAGetInputLayout(&il);
        D3D11_PRIMITIVE_TOPOLOGY topo{};
        ctx->IAGetPrimitiveTopology(&topo);
        r.vs = vs.Get();
        r.ps = ps.Get();
        r.layout = il.Get();
        r.topology = static_cast<UINT>(topo);
        const hooks::GameStateIds& s = hooks::CurrentGameState();
        r.blend = s.blend;
        r.depthStencil = s.depthStencil;
    }
    // The vertex shader's constants: the bound range of each of the first four slots, copied on the GPU (the game rewrites its
    // ring within the frame). A glass draw's whole range (a skinned mesh's bones), 256 constants of the others' first slot.
    {
        CbRange cb[4];
        GetConstantBuffers(ctx, Stage::VS, 0, 4, cb);
        for (int i = 0; i < 4; ++i) {
            if (!cb[i].buffer) continue;
            D3D11_BUFFER_DESC bd{};
            cb[i].buffer->GetDesc(&bd);
            Cb& o = r.vscb[i];
            o.buffer = cb[i].buffer;
            o.first = cb[i].first;
            o.count = cb[i].count;
            o.total = bd.ByteWidth / 16;
            UINT first = cb[i].first, num = cb[i].count;
            if (num == 0 || first >= o.total) first = 0, num = o.total;
            const UINT limit = glass ? 4096u : (i == 0 ? 256u : 64u);
            const UINT n = std::min({num, o.total - first, limit});
            if (n && cbUsed_ + 16ull * n <= cbCapacity_) {
                const D3D11_BOX box{first * 16, 0, 0, (first + n) * 16, 1, 1};
                ctx->CopySubresourceRegion(cbStaging_.Get(), 0, static_cast<UINT>(cbUsed_), 0, 0, cb[i].buffer, 0, &box);
                o.copied = n;
                o.at = cbUsed_;
                cbUsed_ += 16ull * n;
            }
        }
        ReleaseConstantBuffers(4, cb);
    }
    // Geometry: where the draw's vertices and indices come from; a glass draw's buffers are copied whole (each once a frame).
    {
        ID3D11Buffer* vb[4] = {};
        UINT stride[4] = {}, offset[4] = {};
        ctx->IAGetVertexBuffers(0, 4, vb, stride, offset);
        for (int i = 0; i < 4; ++i) {
            if (!vb[i]) continue;
            D3D11_BUFFER_DESC bd{};
            vb[i]->GetDesc(&bd);
            r.vb[i].buffer = vb[i];
            r.vb[i].stride = stride[i];
            r.vb[i].offset = offset[i];
            r.vb[i].bytes = bd.ByteWidth;
            if (glass) r.vb[i].blob = CopyWhole(dev, ctx, vb[i], bd.ByteWidth);
            vb[i]->Release();
        }
        ID3D11Buffer* ib = nullptr;
        DXGI_FORMAT fmt{};
        UINT ibOffset = 0;
        ctx->IAGetIndexBuffer(&ib, &fmt, &ibOffset);
        if (ib) {
            D3D11_BUFFER_DESC bd{};
            ib->GetDesc(&bd);
            r.ib = ib;
            r.ibFormat = static_cast<UINT>(fmt);
            r.ibOffset = ibOffset;
            r.ibBytes = bd.ByteWidth;
            if (glass) r.ibBlob = CopyWhole(dev, ctx, ib, bd.ByteWidth);
            ib->Release();
        }
    }
    recs_.push_back(r);
}

void GlassMeshProbe::Finish(ID3D11DeviceContext* ctx, std::uint64_t frame, const std::string& context) {
    if (state_ != State::Capturing || frame != frame_ || !ctx) return;
    state_ = State::Idle;
    std::error_code ec;
    std::filesystem::create_directories(folder_, ec);
    const auto path = [&](const std::string& tail) { return folder_ / (name_ + tail); };
    // The constants.
    if (cbStaging_ && cbUsed_) {
        D3D11_MAPPED_SUBRESOURCE map{};
        if (SUCCEEDED(ctx->Map(cbStaging_.Get(), 0, D3D11_MAP_READ, 0, &map))) {
            std::ofstream f(path("_cb.bin"), std::ios::binary | std::ios::trunc);
            f.write(static_cast<const char*>(map.pData), static_cast<std::streamsize>(cbUsed_));
            ctx->Unmap(cbStaging_.Get(), 0);
        }
    }
    // The geometry buffers.
    for (size_t i = 0; i < blobs_.size(); ++i) {
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(blobs_[i].staging.Get(), 0, D3D11_MAP_READ, 0, &map))) continue;
        std::ofstream f(path(std::format("_buf_{}.bin", i)), std::ios::binary | std::ios::trunc);
        f.write(static_cast<const char*>(map.pData), blobs_[i].bytes);
        ctx->Unmap(blobs_[i].staging.Get(), 0);
    }
    // The index.
    std::ofstream out(path("_index.json"), std::ios::trunc);
    out << "{\n" << context << ",\n\"engine\": {" << EnginePanesJson() << "},\n";
    out << std::format("\"frame\": {}, \"skipped\": {}, \"cbBytes\": {}, \"blobs\": {},\n\"draws\": [\n", frame_, skipped_, cbUsed_, blobs_.size());
    for (size_t i = 0; i < recs_.size(); ++i) {
        const Rec& r = recs_[i];
        out << std::format("{{\"pass\":{},\"draw\":{},\"transparent\":{},\"glass\":{},\"kind\":{},\"count\":{},\"instances\":{},\"start\":{},\"baseVertex\":{},"
                           "\"vp\":[{},{},{},{},{},{}],\"vs\":{},\"ps\":{},\"layout\":{},\"blend\":{},\"ds\":{},\"topology\":{},",
                           r.pass, r.draw, r.transparent ? 1 : 0, r.glass ? 1 : 0, static_cast<unsigned>(r.args.kind), r.args.count, r.args.instances,
                           r.args.start, r.args.baseVertex, r.vp.TopLeftX, r.vp.TopLeftY, r.vp.Width, r.vp.Height, r.vp.MinDepth, r.vp.MaxDepth, Ptr(r.vs),
                           Ptr(r.ps), Ptr(r.layout), Ptr(r.blend), Ptr(r.depthStencil), r.topology);
        out << "\"vb\":[";
        for (int k = 0; k < 4; ++k)
            out << std::format("{}{{\"buf\":{},\"stride\":{},\"offset\":{},\"bytes\":{},\"blob\":{}}}", k ? "," : "", Ptr(r.vb[k].buffer), r.vb[k].stride,
                               r.vb[k].offset, r.vb[k].bytes, r.vb[k].blob);
        out << std::format("],\"ib\":{{\"buf\":{},\"format\":{},\"offset\":{},\"bytes\":{},\"blob\":{}}},\"vscb\":[", Ptr(r.ib), r.ibFormat, r.ibOffset, r.ibBytes,
                           r.ibBlob);
        for (int k = 0; k < 4; ++k)
            out << std::format("{}{{\"buf\":{},\"first\":{},\"count\":{},\"total\":{},\"copied\":{},\"at\":{}}}", k ? "," : "", Ptr(r.vscb[k].buffer),
                               r.vscb[k].first, r.vscb[k].count, r.vscb[k].total, r.vscb[k].copied, r.vscb[k].at);
        out << "]}" << (i + 1 < recs_.size() ? ",\n" : "\n");
    }
    out << "]\n}\n";
    LogInfo("Glass probe '{}': {} draws ({} of them glass), {} geometry buffers ({:.1f} MB), {:.1f} MB of constants, {} draws left out -> {}", name_,
            recs_.size(), std::count_if(recs_.begin(), recs_.end(), [](const Rec& r) { return r.glass; }), blobs_.size(), blobBytes_ / 1048576.0,
            cbUsed_ / 1048576.0, skipped_, path("_index.json").string());
    recs_.clear();
    blobs_.clear();
    blobOf_.clear();
    cbStaging_.Reset();
    cbCapacity_ = 0;
}

// The engine's own glass panes (reverse-engineered on eurotrucks2.exe 1.62.3.3, prism/eurotrucks/game/actors/interior_glass.cpp):
//   G = *(exe + 0x3714fb0)  the game object;   R = *(G + 0x31b0)  the player's interior renderer;   O = *(R + 0x20)  its owner
//   O + 0x98  array of interior_glass_u* (data +0xa0, count +0xa8);   R + 0x1dd8  the cabin's placement
//   pane P: +0x110 half size (x, y), +0x118 edge angle, +0x120 wipers (data +0x128, count +0x130, 0x40 bytes each: p0 at +0,
//   p1 at +0x10, moving at +0x20, length at +0x34), +0x15cc local placement (position 3 floats, 1 word, quaternion 4 floats)
std::string EnginePanesJson() {
    const auto exe = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::string s = std::format("\"exe\": \"{:x}\"", exe);
    std::uintptr_t g = 0, r = 0, o = 0, data = 0;
    std::uint64_t count = 0;
    if (!Peek(exe + 0x3714fb0, g) || !g) return s + ", \"error\": \"no game object\"";
    if (!Peek(g + 0x31b0, r) || !r) return s + ", \"error\": \"no interior renderer\"";
    if (!Peek(r + 0x20, o) || !o) return s + ", \"error\": \"no owner\"";
    if (!Peek(o + 0xa0, data) || !Peek(o + 0xa8, count)) return s + ", \"error\": \"no pane array\"";
    s += std::format(", \"g\": \"{:x}\", \"r\": \"{:x}\", \"o\": \"{:x}\", \"count\": {}", g, r, o, count);
    s += ", \"cabinPlacement\": " + Floats(r + 0x1dd8, 16) + ", \"cabinPlacementHex\": " + Hex(r + 0x1dd8, 64);
    if (count > 64) return s + ", \"error\": \"implausible pane count\"";
    s += ", \"panes\": [";
    for (std::uint64_t i = 0; i < count; ++i) {
        std::uintptr_t p = 0;
        if (!Peek(data + 8 * i, p) || !p) {
            s += std::format("{}null", i ? "," : "");
            continue;
        }
        std::uintptr_t wipers = 0;
        std::uint64_t wiperCount = 0;
        Peek(p + 0x128, wipers);
        Peek(p + 0x130, wiperCount);
        std::uint32_t live = 0, capacity = 0;
        Peek(p + 0x1e8c, live);
        Peek(p + 0x1e88, capacity);
        std::uintptr_t block = 0;
        Peek(p + 0x1e80, block);
        s += std::format("{}{{\"p\": \"{:x}\", \"half\": {}, \"edge\": {}, \"placement\": {}, \"placementHex\": {}, \"offsets\": {}, \"rainSnow\": {}, "
                         "\"live\": {}, \"capacity\": {}, \"block\": {}, \"wipers\": [",
                         i ? "," : "", p, Floats(p + 0x110, 2), Floats(p + 0x118, 1), Floats(p + 0x15cc, 8), Hex(p + 0x15cc, 32), Floats(p + 0x1e30, 2),
                         Floats(p + 0x10, 2), live, capacity, block ? Floats(block + 0xb8, 16) : std::string("null"));
        for (std::uint64_t w = 0; w < std::min<std::uint64_t>(wiperCount, 4); ++w) {
            const std::uintptr_t e = wipers + 0x40 * w;
            std::uint8_t moving = 0;
            std::int32_t bone = -1;
            Peek(e + 0x20, moving);
            Peek(e + 0x30, bone);
            s += std::format("{}{{\"p0\": {}, \"p1\": {}, \"moving\": {}, \"bone\": {}, \"length\": {}, \"raw\": {}}}", w ? "," : "", Floats(e, 4),
                             Floats(e + 0x10, 4), static_cast<int>(moving), bone, Floats(e + 0x34, 1), Hex(e, 0x40));
        }
        s += "]}";
    }
    return s + "]";
}

} // namespace rr::gfx
