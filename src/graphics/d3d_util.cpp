#include "graphics/d3d_util.h"

#include <algorithm>
#include <cstring>

namespace rr::gfx {
namespace {
template <class T, size_t N>
void ReleaseAll(std::array<T*, N>& a) {
    for (auto*& p : a)
        if (p) { p->Release(); p = nullptr; }
}
template <class T>
void ReleaseOne(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}
// The context's D3D11.1 interface when it has one (Windows 8 and later), without keeping a reference.
ID3D11DeviceContext1* Context1(ID3D11DeviceContext* c) {
    ID3D11DeviceContext1* c1 = nullptr;
    if (FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) || !c1) return nullptr;
    c1->Release(); // the context itself keeps the object alive
    return c1;
}
constexpr UINT kWholeBuffer = D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT; // what *GetConstantBuffers1 reports for a plain binding
} // namespace

void GetConstantBuffers(ID3D11DeviceContext* c, Stage stage, UINT slot, UINT n, CbRange* out) {
    ID3D11Buffer* b[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    UINT first[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {}, count[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    if (ID3D11DeviceContext1* c1 = Context1(c)) {
        switch (stage) {
        case Stage::VS: c1->VSGetConstantBuffers1(slot, n, b, first, count); break;
        case Stage::PS: c1->PSGetConstantBuffers1(slot, n, b, first, count); break;
        case Stage::CS: c1->CSGetConstantBuffers1(slot, n, b, first, count); break;
        }
    } else {
        switch (stage) {
        case Stage::VS: c->VSGetConstantBuffers(slot, n, b); break;
        case Stage::PS: c->PSGetConstantBuffers(slot, n, b); break;
        case Stage::CS: c->CSGetConstantBuffers(slot, n, b); break;
        }
    }
    for (UINT i = 0; i < n; ++i) {
        const bool whole = first[i] == 0 && (count[i] == 0 || count[i] == kWholeBuffer);
        out[i] = {b[i], whole ? 0u : first[i], whole ? 0u : count[i]};
    }
}

void SetConstantBuffers(ID3D11DeviceContext* c, Stage stage, UINT slot, UINT n, const CbRange* in) {
    ID3D11Buffer* b[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    UINT first[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {}, count[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    bool ranged = false;
    for (UINT i = 0; i < n; ++i) {
        b[i] = in[i].buffer;
        first[i] = in[i].first;
        count[i] = in[i].count ? in[i].count : kWholeBuffer;
        ranged |= in[i].count != 0;
    }
    ID3D11DeviceContext1* c1 = ranged ? Context1(c) : nullptr;
    if (c1) {
        switch (stage) {
        case Stage::VS: c1->VSSetConstantBuffers1(slot, n, b, first, count); break;
        case Stage::PS: c1->PSSetConstantBuffers1(slot, n, b, first, count); break;
        case Stage::CS: c1->CSSetConstantBuffers1(slot, n, b, first, count); break;
        }
        return;
    }
    switch (stage) {
    case Stage::VS: c->VSSetConstantBuffers(slot, n, b); break;
    case Stage::PS: c->PSSetConstantBuffers(slot, n, b); break;
    case Stage::CS: c->CSSetConstantBuffers(slot, n, b); break;
    }
}

void ReleaseConstantBuffers(UINT n, CbRange* cbs) {
    for (UINT i = 0; i < n; ++i) ReleaseOne(cbs[i].buffer);
}

StateBackup::StateBackup(ID3D11DeviceContext* c) : ctx_(c) {
    c->IAGetInputLayout(&layout_);
    c->IAGetPrimitiveTopology(&topology_);
    c->IAGetVertexBuffers(0, 1, &vb_, &vbStride_, &vbOffset_);
    c->IAGetIndexBuffer(&ib_, &ibFormat_, &ibOffset_);
    c->VSGetShader(&vs_, nullptr, nullptr);
    c->PSGetShader(&ps_, nullptr, nullptr);
    c->GSGetShader(&gs_, nullptr, nullptr);
    c->HSGetShader(&hs_, nullptr, nullptr);
    c->DSGetShader(&ds_, nullptr, nullptr);
    c->CSGetShader(&cs_, nullptr, nullptr);
    GetConstantBuffers(c, Stage::VS, 0, 2, vsCb_.data());
    GetConstantBuffers(c, Stage::PS, 0, 2, psCb_.data());
    GetConstantBuffers(c, Stage::CS, 0, kCsCbSlots, csCb_.data());
    c->VSGetShaderResources(0, kSrvSlots, vsSrv_.data());
    c->PSGetShaderResources(0, kPsSrvSlots, psSrv_.data());
    c->CSGetShaderResources(0, kSrvSlots, csSrv_.data());
    c->VSGetSamplers(0, 2, vsSamp_.data());
    c->PSGetSamplers(0, 2, psSamp_.data());
    c->CSGetSamplers(0, 2, csSamp_.data());
    c->CSGetUnorderedAccessViews(0, kSlots, csUav_.data());
    c->RSGetState(&rs_);
    numViewports_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&numViewports_, viewports_);
    numScissors_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetScissorRects(&numScissors_, scissors_);
    c->OMGetRenderTargetsAndUnorderedAccessViews(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv_.data(), &dsv_, 0, 0, nullptr);
    c->OMGetBlendState(&blend_, blendFactor_, &sampleMask_);
    c->OMGetDepthStencilState(&depthState_, &stencilRef_);
}

StateBackup::~StateBackup() {
    ID3D11DeviceContext* c = ctx_;
    // Unbind our outputs first so restoring inputs never collides with a resource still bound for writing.
    ID3D11UnorderedAccessView* nullUav[kSlots] = {};
    UINT keep[kSlots];
    for (auto& k : keep) k = static_cast<UINT>(-1);
    c->CSSetUnorderedAccessViews(0, kSlots, nullUav, keep);
    BindTargets(c, 0, nullptr, nullptr);

    c->IASetInputLayout(layout_);
    c->IASetPrimitiveTopology(topology_);
    c->IASetVertexBuffers(0, 1, &vb_, &vbStride_, &vbOffset_);
    c->IASetIndexBuffer(ib_, ibFormat_, ibOffset_);
    c->VSSetShader(vs_, nullptr, 0);
    c->PSSetShader(ps_, nullptr, 0);
    c->GSSetShader(gs_, nullptr, 0);
    c->HSSetShader(hs_, nullptr, 0);
    c->DSSetShader(ds_, nullptr, 0);
    c->CSSetShader(cs_, nullptr, 0);
    SetConstantBuffers(c, Stage::VS, 0, 2, vsCb_.data());
    SetConstantBuffers(c, Stage::PS, 0, 2, psCb_.data());
    SetConstantBuffers(c, Stage::CS, 0, kCsCbSlots, csCb_.data());
    c->VSSetShaderResources(0, kSrvSlots, vsSrv_.data());
    c->PSSetShaderResources(0, kPsSrvSlots, psSrv_.data());
    c->CSSetShaderResources(0, kSrvSlots, csSrv_.data());
    c->VSSetSamplers(0, 2, vsSamp_.data());
    c->PSSetSamplers(0, 2, psSamp_.data());
    c->CSSetSamplers(0, 2, csSamp_.data());
    c->CSSetUnorderedAccessViews(0, kSlots, csUav_.data(), keep);
    c->RSSetState(rs_);
    c->RSSetViewports(numViewports_, viewports_);
    c->RSSetScissorRects(numScissors_, scissors_);
    BindTargets(c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv_.data(), dsv_);
    c->OMSetBlendState(blend_, blendFactor_, sampleMask_);
    c->OMSetDepthStencilState(depthState_, stencilRef_);

    ReleaseOne(layout_);
    ReleaseOne(vb_);
    ReleaseOne(ib_);
    ReleaseOne(vs_);
    ReleaseOne(ps_);
    ReleaseOne(gs_);
    ReleaseOne(hs_);
    ReleaseOne(ds_);
    ReleaseOne(cs_);
    ReleaseConstantBuffers(2, vsCb_.data());
    ReleaseConstantBuffers(2, psCb_.data());
    ReleaseConstantBuffers(kCsCbSlots, csCb_.data());
    ReleaseAll(vsSrv_);
    ReleaseAll(psSrv_);
    ReleaseAll(csSrv_);
    ReleaseAll(vsSamp_);
    ReleaseAll(psSamp_);
    ReleaseAll(csSamp_);
    ReleaseAll(csUav_);
    ReleaseOne(rs_);
    ReleaseAll(rtv_);
    ReleaseOne(dsv_);
    ReleaseAll(omUav_);
    ReleaseOne(blend_);
    ReleaseOne(depthState_);
}

void BindTargets(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv, bool keepUavs) {
    if (keepUavs) {
        c->OMSetRenderTargetsAndUnorderedAccessViews(n, rtvs, dsv, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr, nullptr);
        return;
    }
    // No views after the targets: the start slot only has to be a valid one. Feature level 11_0 has 8 slots, so with all 8
    // targets bound a start of n (8) was out of range and the runtime dropped the whole call - the game's own targets were
    // not restored after the water (GeForce 600/700, Radeon HD 5000/6000 and the like).
    c->OMSetRenderTargetsAndUnorderedAccessViews(n, rtvs, dsv, std::min<UINT>(n, D3D11_PS_CS_UAV_REGISTER_COUNT - 1), 0, nullptr, nullptr);
}

void UnbindAll(ID3D11DeviceContext* c) {
    ID3D11ShaderResourceView* srv[8] = {};
    ID3D11UnorderedAccessView* uav[8] = {};
    UINT keep[8];
    for (auto& k : keep) k = static_cast<UINT>(-1);
    c->CSSetShaderResources(0, 8, srv);
    c->CSSetUnorderedAccessViews(0, 8, uav, keep);
    c->VSSetShaderResources(0, 8, srv);
    c->PSSetShaderResources(0, 8, srv);
    BindTargets(c, 0, nullptr, nullptr);
}

ComPtr<ID3D11Buffer> CreateStructuredBuffer(ID3D11Device* dev, UINT stride, UINT count, bool uav, bool srv, bool dynamic) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = stride * count;
    d.StructureByteStride = stride;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    d.BindFlags = (uav ? D3D11_BIND_UNORDERED_ACCESS : 0) | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
    d.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    d.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
    ComPtr<ID3D11Buffer> b;
    dev->CreateBuffer(&d, nullptr, &b);
    return b;
}

ComPtr<ID3D11Buffer> CreateTypedBuffer(ID3D11Device* dev, DXGI_FORMAT, UINT elementSize, UINT count) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = elementSize * count;
    d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    d.Usage = D3D11_USAGE_DEFAULT;
    ComPtr<ID3D11Buffer> b;
    dev->CreateBuffer(&d, nullptr, &b);
    return b;
}

ComPtr<ID3D11Buffer> CreateConstantBuffer(ID3D11Device* dev, UINT size, bool dynamic) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = (size + 15u) & ~15u;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    d.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
    ComPtr<ID3D11Buffer> b;
    dev->CreateBuffer(&d, nullptr, &b);
    return b;
}

bool Upload(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, data, size);
    ctx->Unmap(buffer, 0);
    return true;
}

bool GpuProfiler::Init(ID3D11Device* dev) {
    for (auto& f : frames_) {
        D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        if (FAILED(dev->CreateQuery(&qd, &f.disjoint))) return false;
        qd.Query = D3D11_QUERY_TIMESTAMP;
        for (auto& s : f.stamps)
            if (FAILED(dev->CreateQuery(&qd, &s))) return false;
    }
    valid_ = true;
    return true;
}

void GpuProfiler::BeginFrame(ID3D11DeviceContext* ctx) {
    if (!valid_) return;
    Collect(ctx);
    Frame& f = frames_[current_];
    if (f.pending) return; // still in flight (GPU far behind): skip profiling this frame
    f.used.fill(false);
    ctx->Begin(f.disjoint.Get());
}

void GpuProfiler::Mark(ID3D11DeviceContext* ctx, int index) {
    if (!valid_ || index < 0 || index >= kMaxMarks) return;
    Frame& f = frames_[current_];
    if (f.pending) return;
    ctx->End(f.stamps[index].Get());
    f.used[index] = true;
}

void GpuProfiler::EndFrame(ID3D11DeviceContext* ctx) {
    if (!valid_) return;
    Frame& f = frames_[current_];
    if (!f.pending) {
        ctx->End(f.disjoint.Get());
        f.pending = true;
    }
    current_ = (current_ + 1) % kFrames;
}

void GpuProfiler::Collect(ID3D11DeviceContext* ctx) {
    for (auto& f : frames_) {
        if (!f.pending) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        if (ctx->GetData(f.disjoint.Get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
        UINT64 t[kMaxMarks]{};
        bool ok = true;
        for (int i = 0; i < kMaxMarks; ++i)
            if (f.used[i] && ctx->GetData(f.stamps[i].Get(), &t[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) ok = false;
        if (!ok) continue;
        f.pending = false;
        if (dj.Disjoint || dj.Frequency == 0) continue;
        for (int a = 0; a < kMaxMarks; ++a)
            for (int b = a + 1; b < kMaxMarks; ++b)
                if (f.used[a] && f.used[b] && t[b] >= t[a]) {
                    const double ms = static_cast<double>(t[b] - t[a]) * 1000.0 / static_cast<double>(dj.Frequency);
                    smoothed_[a][b] = smoothed_[a][b] * 0.9 + ms * 0.1;
                }
    }
}

} // namespace rr::gfx
