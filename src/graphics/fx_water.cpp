#include "graphics/fx_water.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/fxw_rules.hlsli"
#include "common/fxw_wear.hlsli"
#include "common/fxw_micro.hlsli"
#include "utils/log.h"

#include "shaders/fxw_emit.h"
#include "shaders/fxw_fade_ps.h"
#include "shaders/fxw_finalize_ps.h"
#include "shaders/fxw_fog_ps.h"
#include "shaders/fxw_hash_clear.h"
#include "shaders/fxw_hash_insert.h"
#include "shaders/fxw_merge_apply.h"
#include "shaders/fxw_merge_find.h"
#include "shaders/fxw_merge_resolve.h"
#include "shaders/fxw_micro_remap.h"
#include "shaders/fxw_micro_step.h"
#include "shaders/fxw_remap_drops.h"
#include "shaders/fxw_remap_ps.h"
#include "shaders/fxw_full_vs.h"
#include "shaders/fxw_mip_ps.h"
#include "shaders/fxw_sim.h"
#include "shaders/fxw_splat_ps.h"
#include "shaders/fxw_splat_vs.h"
#include "shaders/fxw_strokes.h"
#include "shaders/fxw_traces_ps.h"
#include "shaders/fxw_wipers_ps.h"

namespace rr::gfx {

namespace {

// The shaders' constant buffers (shaders/fxw_sim.hlsl FxCB, fxw_water.hlsl FxWaterCB, fxw_wipers.hlsl FxWipersCB).
struct SimCb {
    float step[4];
    float pane[4];
    float force[4];
    float air[4];
    float gain[4];
    float rain[4];
    float born[4];
    std::uint32_t count[4];
    float merge[4];
    float shape[4];
    float rainDir[4];
    float tune[4];
    float tune2[4];
    float tune3[4];
    float tune4[4];
    float tune5[4];
    float sizes[16]; // (round 11: g_fxSizes, the birth sizes' table)
    float spray[16]; // (2026-11-17: g_fxSpray0..3, the vehicle ahead's spray)
};
static_assert(sizeof(SimCb) == 24 * 16, "FxCB: 24 rows");
static_assert(hlsl::kFxSizeEntries == 16u, "FxCB g_fxSizes: four rows");
struct WaterCb {
    float pane[4];
    float dry[4];
    float size[4];
    float fog[4];
    float air[4];
    float micro0[4]; // (round 11: the micro map's rates - shaders/fxw_water.hlsl g_fwMicro0..3)
    float micro1[4];
    float micro2[4];
    float micro3[4]; // (the droplets a runner leaves: their size, the pane's gate)
    float spray0[4]; // (2026-11-17: the vehicle ahead's spray on the micro map - g_fwSpray0..2)
    float spray1[4];
    float spray2[4];
};
static_assert(sizeof(WaterCb) == 12 * 16, "FxWaterCB: 12 rows");
constexpr UINT kAccumBytes = 20; // shaders/fxw_sim.hlsl FxMergeAccum
struct RemapCb { // shaders/fxw_water.hlsl FxRemapCB
    float a[4];
    float b[4];
    float old[4];
};
struct WipersCb {
    float pane[4];
    float blade[4];
    float wear0[4];
    float wear1[4];
    float tip[4];
    float wear2[4]; // (y, z: uints as their bits - the shader reads them with asuint)
    float wear3[4]; // (the wear's share of the smear, the glass the rain wets: FxSmearLaid)
};
static_assert(sizeof(WipersCb) == 7 * 16, "FxWipersCB: 7 rows");
constexpr UINT kStrokeEntries = 8; // shaders/fxw_wipers.hlsl CSFxStrokes: per arm two float4
constexpr UINT kDropBytes = 56; // shaders/fxw_sim.hlsl FxDrop: 14 floats
constexpr int kLoadPlaces = 256;
constexpr float kRubberHalf = 0.012f; // m: the strip a rubber wipes around its line
constexpr float kRubberEdge = 0.02f;  // m: the edge beside it

int MipCount(int w, int h, int most) {
    int n = 1;
    for (int s = std::max(w, h); s > 1; s >>= 1) ++n;
    return std::min(n, most);
}

} // namespace

bool FxShared::Create(ID3D11Device* dev) {
    ok = false;
    bool good = true;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_emit, sizeof(fxw_emit), nullptr, &csEmit)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_sim, sizeof(fxw_sim), nullptr, &csSim)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_hash_clear, sizeof(fxw_hash_clear), nullptr, &csHashClear)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_hash_insert, sizeof(fxw_hash_insert), nullptr, &csHashInsert)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_merge_find, sizeof(fxw_merge_find), nullptr, &csMergeFind)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_merge_apply, sizeof(fxw_merge_apply), nullptr, &csMergeApply)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_merge_resolve, sizeof(fxw_merge_resolve), nullptr, &csMergeResolve)) && good;
    good = SUCCEEDED(dev->CreateVertexShader(fxw_full_vs, sizeof(fxw_full_vs), nullptr, &vsFull)) && good;
    good = SUCCEEDED(dev->CreateVertexShader(fxw_splat_vs, sizeof(fxw_splat_vs), nullptr, &vsSplat)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_fade_ps, sizeof(fxw_fade_ps), nullptr, &psFade)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_splat_ps, sizeof(fxw_splat_ps), nullptr, &psSplat)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_mip_ps, sizeof(fxw_mip_ps), nullptr, &psMip)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_finalize_ps, sizeof(fxw_finalize_ps), nullptr, &psFinalize)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_fog_ps, sizeof(fxw_fog_ps), nullptr, &psFog)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_wipers_ps, sizeof(fxw_wipers_ps), nullptr, &psWipers)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_remap_drops, sizeof(fxw_remap_drops), nullptr, &csRemapDrops)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_remap_ps, sizeof(fxw_remap_ps), nullptr, &psRemap)) && good;
    good = SUCCEEDED(dev->CreateComputeShader(fxw_strokes, sizeof(fxw_strokes), nullptr, &csStrokes)) && good;
    good = SUCCEEDED(dev->CreatePixelShader(fxw_traces_ps, sizeof(fxw_traces_ps), nullptr, &psTraces)) && good;
    // (round 11: the micro map's - without them the rest runs, and the glass material falls back to round 10's micro droplets)
    if (FAILED(dev->CreateComputeShader(fxw_micro_step, sizeof(fxw_micro_step), nullptr, &csMicro)) ||
        FAILED(dev->CreateComputeShader(fxw_micro_remap, sizeof(fxw_micro_remap), nullptr, &csMicroRemap))) {
        csMicro.Reset();
        csMicroRemap.Reset();
        LogWarn("Reference water: the micro map's shaders could not be made - round 10's micro droplets are drawn");
    }

    D3D11_BLEND_DESC b{};
    b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    good = SUCCEEDED(dev->CreateBlendState(&b, &blendOpaque)) && good;
    // A stamp is premultiplied by its profile (the alpha) and laid over what is there.
    b.RenderTarget[0].BlendEnable = TRUE;
    b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    b.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    good = SUCCEEDED(dev->CreateBlendState(&b, &blendOver)) && good;

    D3D11_RASTERIZER_DESC r{};
    r.FillMode = D3D11_FILL_SOLID;
    r.CullMode = D3D11_CULL_NONE;
    r.DepthClipEnable = TRUE;
    good = SUCCEEDED(dev->CreateRasterizerState(&r, &raster)) && good;
    D3D11_DEPTH_STENCIL_DESC ds{};
    good = SUCCEEDED(dev->CreateDepthStencilState(&ds, &noDepth)) && good;
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    good = SUCCEEDED(dev->CreateSamplerState(&s, &linearClamp)) && good;

    simCb = CreateConstantBuffer(dev, sizeof(SimCb), true);
    waterCb = CreateConstantBuffer(dev, sizeof(WaterCb), true);
    wipersCb = CreateConstantBuffer(dev, sizeof(WipersCb), true);
    remapCb = CreateConstantBuffer(dev, sizeof(RemapCb), true);
    good = simCb && waterCb && wipersCb && remapCb && good;

    // (a pane with no outline of its own: all of its rectangle is glass)
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = 1;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const std::uint8_t one = 255;
    D3D11_SUBRESOURCE_DATA init{&one, 1, 1};
    good = SUCCEEDED(dev->CreateTexture2D(&d, &init, &white)) && SUCCEEDED(dev->CreateShaderResourceView(white.Get(), nullptr, &whiteSrv)) && good;
    ok = good;
    return good;
}

void FxWater::Release() { *this = FxWater{}; }

bool FxWater::Create(ID3D11Device* dev, int width, int height, int capacity) {
    Release();
    width_ = std::max(width, 64);
    height_ = std::max(height, 64);
    capacity_ = std::max(capacity, 1024);
    mips_ = MipCount(width_, height_, kMaxMips);
    bool good = true;

    drops_ = CreateStructuredBuffer(dev, kDropBytes, static_cast<UINT>(capacity_), true, true);
    good = drops_ && SUCCEEDED(dev->CreateUnorderedAccessView(drops_.Get(), nullptr, &dropsUav_)) &&
           SUCCEEDED(dev->CreateShaderResourceView(drops_.Get(), nullptr, &dropsSrv_));
    cellNext_ = CreateStructuredBuffer(dev, 4, static_cast<UINT>(capacity_), true, false);
    mergeTarget_ = CreateStructuredBuffer(dev, 4, static_cast<UINT>(capacity_), true, false);
    accum_ = CreateStructuredBuffer(dev, kAccumBytes, static_cast<UINT>(capacity_), true, false);
    joinInfo_ = CreateStructuredBuffer(dev, 16, static_cast<UINT>(capacity_), true, false);
    // (the drops' motion: four counters, and three staging copies read a few frames late)
    stats_ = CreateTypedBuffer(dev, DXGI_FORMAT_R32_UINT, 4, 4);
    if (stats_) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_UINT;
        sd.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        sd.Buffer.NumElements = 4;
        if (FAILED(dev->CreateUnorderedAccessView(stats_.Get(), &sd, &statsUav_))) statsUav_.Reset();
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 16;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& s : statsStaging_) dev->CreateBuffer(&bd, nullptr, &s);
    }
    good = good && cellNext_ && mergeTarget_ && accum_ && joinInfo_ && SUCCEEDED(dev->CreateUnorderedAccessView(cellNext_.Get(), nullptr, &cellNextUav_)) &&
           SUCCEEDED(dev->CreateUnorderedAccessView(mergeTarget_.Get(), nullptr, &mergeTargetUav_)) &&
           SUCCEEDED(dev->CreateUnorderedAccessView(accum_.Get(), nullptr, &accumUav_)) &&
           SUCCEEDED(dev->CreateUnorderedAccessView(joinInfo_.Get(), nullptr, &joinInfoUav_));
    // The blades' strokes (shaders/fxw_wipers.hlsl CSFxStrokes), read back a few frames late for the logs.
    strokes_ = CreateStructuredBuffer(dev, 16, kStrokeEntries, true, true);
    good = good && strokes_ && SUCCEEDED(dev->CreateUnorderedAccessView(strokes_.Get(), nullptr, &strokesUav_)) &&
           SUCCEEDED(dev->CreateShaderResourceView(strokes_.Get(), nullptr, &strokesSrv_));
    if (good) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 16 * kStrokeEntries;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& s : strokesStaging_) dev->CreateBuffer(&bd, nullptr, &s);
    }

    D3D11_TEXTURE2D_DESC d{};
    d.ArraySize = 1;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    // The water map: xy the drops' flow, z the trail, w the drops' bodies; signed, 8 bits a channel - only z outlives a frame.
    d.Width = static_cast<UINT>(width_);
    d.Height = static_cast<UINT>(height_);
    d.MipLevels = static_cast<UINT>(mips_);
    d.Format = DXGI_FORMAT_R8G8B8A8_SNORM;
    for (int i = 0; i < 2 && good; ++i) {
        good = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &water_[i])) && SUCCEEDED(dev->CreateShaderResourceView(water_[i].Get(), nullptr, &waterSrv_[i]));
        for (int m = 0; m < mips_ && good; ++m) {
            D3D11_RENDER_TARGET_VIEW_DESC rd{};
            rd.Format = d.Format;
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            rd.Texture2D.MipSlice = static_cast<UINT>(m);
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = d.Format;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MostDetailedMip = static_cast<UINT>(m);
            sd.Texture2D.MipLevels = 1;
            good = SUCCEEDED(dev->CreateRenderTargetView(water_[i].Get(), &rd, &waterMipRtv_[i][m])) &&
                   SUCCEEDED(dev->CreateShaderResourceView(water_[i].Get(), &sd, &waterMipSrv_[i][m]));
        }
    }
    if (good) {
        // What the material reads, with mips for its wide reads.
        d.MipLevels = 0;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        D3D11_RENDER_TARGET_VIEW_DESC rd{};
        rd.Format = d.Format;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        good = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &final_)) && SUCCEEDED(dev->CreateShaderResourceView(final_.Get(), nullptr, &finalSrv_)) &&
               SUCCEEDED(dev->CreateRenderTargetView(final_.Get(), &rd, &finalRtv_));
        // The blades' map, at the water map's size (a worn rubber's lines are a millimetre wide); floats: xy is the blade's velocity
        // as it is (8 bits clipped a fast stroke's).
        d.Width = static_cast<UINT>(width_);
        d.Height = static_cast<UINT>(height_);
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        // (performance, 2026-11-17: four levels, as the quality record's - every read of it is at LOD 0 or 2.5, levels 0 to 3, and the full
        // chain made eight more levels at every GenerateMips that nothing read; levels 1-3 come out of the same filter, unchanged)
        d.MipLevels = 4;
        rd.Format = d.Format;
        good = good && SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &wipers_)) && SUCCEEDED(dev->CreateShaderResourceView(wipers_.Get(), nullptr, &wipersSrv_)) &&
               SUCCEEDED(dev->CreateRenderTargetView(wipers_.Get(), &rd, &wipersRtv_));
        // (its second target, the quality record, is made with the pane's first blades: MakeQuality)
        d.MipLevels = 1;
        d.MiscFlags = 0;
    }
    if (good) {
        D3D11_TEXTURE2D_DESC made{};
        final_->GetDesc(&made);
        meanMip_ = made.MipLevels - 1;
        D3D11_TEXTURE2D_DESC one{};
        one.Width = std::max<UINT>(made.Width >> meanMip_, 1u);
        one.Height = std::max<UINT>(made.Height >> meanMip_, 1u);
        one.MipLevels = one.ArraySize = 1;
        one.Format = made.Format;
        one.SampleDesc.Count = 1;
        one.Usage = D3D11_USAGE_STAGING;
        one.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& s : meanStaging_) good = SUCCEEDED(dev->CreateTexture2D(&one, nullptr, &s)) && good;
    }
    if (good) {
        // The thick-water scalar: low resolution, with its memory.
        d.Width = static_cast<UINT>(std::max(width_ / 8, 16));
        d.Height = static_cast<UINT>(std::max(height_ / 8, 16));
        d.MipLevels = 1;
        d.MiscFlags = 0;
        // (x the scalar, y how lately a blade passed; 16 bits: in 8 a frame's decay at 80 fps and more rounded to nothing and
        // the scalar never fell - review, 2026-11-16)
        d.Format = DXGI_FORMAT_R16G16_UNORM;
        for (int i = 0; i < 2 && good; ++i)
            good = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &fog_[i])) && SUCCEEDED(dev->CreateShaderResourceView(fog_[i].Get(), nullptr, &fogSrv_[i])) &&
                   SUCCEEDED(dev->CreateRenderTargetView(fog_[i].Get(), nullptr, &fogRtv_[i]));
    }
    if (good) {
        // The water a blade carries, by the place along its rubber.
        d.Width = kLoadPlaces;
        d.Height = 1;
        d.Format = DXGI_FORMAT_R32_FLOAT;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        good = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &load_)) && SUCCEEDED(dev->CreateUnorderedAccessView(load_.Get(), nullptr, &loadUav_));
    }
    if (!good) {
        Release();
        return false;
    }
    {
        // (round 11) The micro map: half the water map's size (the classic look's own field resolution), one 32-bit texel each, updated in
        // place by CSFxMicro; and its sums for the logs. Not made: the rest runs, and the glass material draws round 10's micro droplets.
        D3D11_TEXTURE2D_DESC md{};
        md.Width = static_cast<UINT>(std::max(width_ / 2, 32));
        md.Height = static_cast<UINT>(std::max(height_ / 2, 32));
        md.MipLevels = md.ArraySize = 1;
        md.Format = DXGI_FORMAT_R32_UINT;
        md.SampleDesc.Count = 1;
        md.Usage = D3D11_USAGE_DEFAULT;
        md.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bool made = SUCCEEDED(dev->CreateTexture2D(&md, nullptr, &micro_)) && SUCCEEDED(dev->CreateUnorderedAccessView(micro_.Get(), nullptr, &microUav_)) &&
                    SUCCEEDED(dev->CreateShaderResourceView(micro_.Get(), nullptr, &microSrv_));
        microStats_ = made ? CreateTypedBuffer(dev, DXGI_FORMAT_R32_UINT, 4, 4) : nullptr;
        if (microStats_) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_UINT;
            sd.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            sd.Buffer.NumElements = 4;
            if (FAILED(dev->CreateUnorderedAccessView(microStats_.Get(), &sd, &microStatsUav_))) microStatsUav_.Reset();
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = 16;
            bd.Usage = D3D11_USAGE_STAGING;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for (auto& s : microStatsStaging_) dev->CreateBuffer(&bd, nullptr, &s);
        }
        made = made && microStatsUav_;
        if (made) {
            microW_ = static_cast<int>(md.Width);
            microH_ = static_cast<int>(md.Height);
        } else {
            micro_.Reset();
            microUav_.Reset();
            microSrv_.Reset();
            microStats_.Reset();
            microStatsUav_.Reset();
            LogWarn("Reference water: the micro map could not be made - round 10's micro droplets are drawn");
        }
    }
    ready_ = true;
    reset_ = true;
    return true;
}

void FxWater::Remap(ID3D11DeviceContext* c, const FxShared& s, const double a[4], double bx, double by, double oldW, double oldH, double newW,
                    double newH, double unit, unsigned parts) {
    // (a glass about to start dry has nothing to move; nor a rectangle of no size)
    if (!ready_ || !s.ok || reset_ || !s.csRemapDrops || !s.psRemap || !s.remapCb || oldW < 0.01 || oldH < 0.01 || newW < 0.01 || newH < 0.01) return;
    if (std::fabs(a[0] * a[3] - a[1] * a[2]) < 1e-6) return;
    RemapCb k{};
    for (int i = 0; i < 4; ++i) k.a[i] = static_cast<float>(a[i]);
    k.b[0] = static_cast<float>(bx);
    k.b[1] = static_cast<float>(by);
    k.b[2] = static_cast<float>(newW);
    k.b[3] = static_cast<float>(newH);
    k.old[0] = static_cast<float>(oldW);
    k.old[1] = static_cast<float>(oldH);
    k.old[2] = static_cast<float>(std::max(unit, 0.05));
    k.old[3] = static_cast<float>(capacity_);
    Upload(c, s.remapCb.Get(), &k, sizeof(k));
    ID3D11Buffer* cb = s.remapCb.Get();
    const bool rest = (parts & kRemapRest) != 0u;
    const UINT keep = static_cast<UINT>(-1);
    // The drops.
    if (rest) {
        c->CSSetConstantBuffers(1, 1, &cb);
        c->CSSetShader(s.csRemapDrops.Get(), nullptr, 0);
        ID3D11UnorderedAccessView* u = dropsUav_.Get();
        c->CSSetUnorderedAccessViews(0, 1, &u, &keep);
        c->Dispatch((static_cast<UINT>(capacity_) + 63) / 64, 1, 1);
        UnbindAll(c);
    }
    // The trail (the water map's level 0, the only part that outlives a frame) and the thick water, each into its other texture.
    const float zero[4] = {0, 0, 0, 0};
    ID3D11SamplerState* samp = s.linearClamp.Get();
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->RSSetState(s.raster.Get());
    c->OMSetDepthStencilState(s.noDepth.Get(), 0);
    c->OMSetBlendState(s.blendOpaque.Get(), zero, 0xFFFFFFFF);
    c->GSSetShader(nullptr, nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->VSSetShader(s.vsFull.Get(), nullptr, 0);
    c->PSSetShader(s.psRemap.Get(), nullptr, 0);
    auto pass = [&](ID3D11RenderTargetView* rtv, ID3D11ShaderResourceView* from, int w, int h) {
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        c->RSSetViewports(1, &vp);
        BindTargets(c, 1, &rtv, nullptr);
        c->PSSetConstantBuffers(1, 1, &cb);
        c->PSSetSamplers(0, 1, &samp);
        c->PSSetShaderResources(1, 1, &from);
        c->Draw(3, 0);
        UnbindAll(c);
        c->VSSetShader(s.vsFull.Get(), nullptr, 0);
        c->PSSetShader(s.psRemap.Get(), nullptr, 0);
    };
    if (rest) {
        const int waterTo = 1 - waterIndex_;
        pass(waterMipRtv_[waterTo][0].Get(), waterSrv_[waterIndex_].Get(), width_, height_);
        waterIndex_ = waterTo;
        // Its levels too: the drops' rules read LOD 2 to 4.5 of this map (the map of the step before), and Step builds the levels only of
        // the texture it writes - a door window's glass moved on every frame kept the levels of its first frame through the whole travel
        // (the round 13 review, 2026-11-17). Each level a cubic B-spline of the one above, as Step's.
        if (s.psMip && s.waterCb) {
            WaterCb mw{};
            ID3D11Buffer* wcb = s.waterCb.Get();
            for (int m = 1; m < mips_; ++m) {
                mw.size[0] = static_cast<float>(std::max(width_ >> (m - 1), 1));
                mw.size[1] = static_cast<float>(std::max(height_ >> (m - 1), 1));
                Upload(c, wcb, &mw, sizeof(mw));
                D3D11_VIEWPORT vp{0, 0, static_cast<float>(std::max(width_ >> m, 1)), static_cast<float>(std::max(height_ >> m, 1)), 0, 1};
                c->RSSetViewports(1, &vp);
                ID3D11RenderTargetView* rtv = waterMipRtv_[waterTo][m].Get();
                BindTargets(c, 1, &rtv, nullptr);
                c->VSSetShader(s.vsFull.Get(), nullptr, 0);
                c->PSSetShader(s.psMip.Get(), nullptr, 0);
                c->PSSetConstantBuffers(0, 1, &wcb);
                c->PSSetSamplers(0, 1, &samp);
                ID3D11ShaderResourceView* above = waterMipSrv_[waterTo][m - 1].Get();
                c->PSSetShaderResources(1, 1, &above);
                c->Draw(3, 0);
                UnbindAll(c);
            }
            c->VSSetShader(s.vsFull.Get(), nullptr, 0);
            c->PSSetShader(s.psRemap.Get(), nullptr, 0);
        }
    }
    if ((parts & kRemapThick) != 0u) {
        const int fogTo = 1 - fogIndex_;
        pass(fogRtv_[fogTo].Get(), fogSrv_[fogIndex_].Get(), std::max(width_ / 8, 16), ThickHeight());
        fogIndex_ = fogTo;
    }
    if (!rest) return;
    // What worn blades left, where a pane's blades have made it (C5: every map that outlives a frame moves with the glass).
    if (tracesW_ > 0) {
        const int tracesTo = 1 - tracesIndex_;
        pass(tracesRtv_[tracesTo].Get(), tracesSrv_[tracesIndex_].Get(), tracesW_, tracesH_);
        tracesIndex_ = tracesTo;
    }
    // The micro map (round 11): read in a copy of itself at the same point of the glass (packed texels: the nearest, never filtered).
    if (micro_ && s.csMicroRemap && !microEmpty_) {
        if (!microOld_) {
            ComPtr<ID3D11Device> dev;
            c->GetDevice(&dev);
            D3D11_TEXTURE2D_DESC d{};
            micro_->GetDesc(&d);
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (!dev || FAILED(dev->CreateTexture2D(&d, nullptr, &microOld_)) || FAILED(dev->CreateShaderResourceView(microOld_.Get(), nullptr, &microOldSrv_))) {
                microOld_.Reset();
                microOldSrv_.Reset();
            }
        }
        if (microOld_) {
            c->CopyResource(microOld_.Get(), micro_.Get());
            c->CSSetConstantBuffers(1, 1, &cb);
            ID3D11ShaderResourceView* old = microOldSrv_.Get();
            c->CSSetShaderResources(7, 1, &old);
            ID3D11UnorderedAccessView* mu = microUav_.Get();
            c->CSSetUnorderedAccessViews(1, 1, &mu, &keep);
            c->CSSetShader(s.csMicroRemap.Get(), nullptr, 0);
            c->Dispatch((static_cast<UINT>(microW_) + 7u) / 8u, (static_cast<UINT>(microH_) + 7u) / 8u, 1);
            UnbindAll(c);
        }
        // (the copy is only this remap's scratch: kept for the next remap while they come close together - a glass measured anew every few
        // seconds without the engine's memory - and let go 10 s after the last one (Step); a texture of the map's size made and freed at
        // each remap was a driver allocation on those frames - performance, 2026-11-17. Its contents are overwritten by the copy above.)
        microOldAt_ = lastStep_;
    }
}

void FxWater::Seal(ID3D11DeviceContext* c, const FxShared& s, const SealPass& k) {
    // (a glass about to start dry has nothing to take off)
    if (!ready_ || !s.ok || reset_ || !k.drops || !k.map || !k.cb || !s.vsFull) return;
    ID3D11Buffer* cb = k.cb;
    ID3D11SamplerState* samp = k.sampler;
    const UINT keep = static_cast<UINT>(-1);
    // The drops in the door leave the glass.
    c->CSSetConstantBuffers(0, 1, &cb);
    c->CSSetShaderResources(1, 2, k.masks);
    c->CSSetSamplers(0, 1, &samp);
    c->CSSetShader(k.drops, nullptr, 0);
    ID3D11UnorderedAccessView* u = dropsUav_.Get();
    c->CSSetUnorderedAccessViews(3, 1, &u, &keep);
    c->Dispatch((static_cast<UINT>(capacity_) + 63) / 64, 1, 1);
    UnbindAll(c);
    // The maps that outlive a frame, each into its other texture without the texels in the door.
    const float zero[4] = {0, 0, 0, 0};
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->RSSetState(s.raster.Get());
    c->OMSetDepthStencilState(s.noDepth.Get(), 0);
    c->OMSetBlendState(s.blendOpaque.Get(), zero, 0xFFFFFFFF);
    c->GSSetShader(nullptr, nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    const auto pass = [&](ID3D11RenderTargetView* rtv, ID3D11ShaderResourceView* from, int w, int h) {
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        c->RSSetViewports(1, &vp);
        BindTargets(c, 1, &rtv, nullptr);
        c->VSSetShader(s.vsFull.Get(), nullptr, 0);
        c->PSSetShader(k.map, nullptr, 0);
        c->PSSetConstantBuffers(0, 1, &cb);
        c->PSSetShaderResources(1, 2, k.masks);
        c->PSSetShaderResources(3, 1, &from);
        c->PSSetSamplers(0, 1, &samp);
        c->Draw(3, 0);
        UnbindAll(c);
    };
    const int waterTo = 1 - waterIndex_;
    pass(waterMipRtv_[waterTo][0].Get(), waterSrv_[waterIndex_].Get(), width_, height_);
    waterIndex_ = waterTo;
    const int fogTo = 1 - fogIndex_;
    pass(fogRtv_[fogTo].Get(), fogSrv_[fogIndex_].Get(), std::max(width_ / 8, 16), ThickHeight());
    fogIndex_ = fogTo;
    if (tracesW_ > 0) {
        const int tracesTo = 1 - tracesIndex_;
        pass(tracesRtv_[tracesTo].Get(), tracesSrv_[tracesIndex_].Get(), tracesW_, tracesH_);
        tracesIndex_ = tracesTo;
    }
    // The micro map, in place.
    if (micro_ && k.micro && !microEmpty_) {
        c->CSSetConstantBuffers(0, 1, &cb);
        c->CSSetShaderResources(1, 2, k.masks);
        c->CSSetSamplers(0, 1, &samp);
        c->CSSetShader(k.micro, nullptr, 0);
        ID3D11UnorderedAccessView* mu = microUav_.Get();
        c->CSSetUnorderedAccessViews(4, 1, &mu, &keep);
        c->Dispatch((static_cast<UINT>(microW_) + 7u) / 8u, (static_cast<UINT>(microH_) + 7u) / 8u, 1);
        UnbindAll(c);
    }
}

bool FxWater::ReadTraces(ID3D11DeviceContext* c, int& width, int& height, std::vector<float>& texels) const {
    if (tracesW_ <= 0 || !traces_[tracesIndex_]) return false;
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    D3D11_TEXTURE2D_DESC d{};
    traces_[tracesIndex_]->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (!dev || FAILED(dev->CreateTexture2D(&d, nullptr, &staging))) return false;
    c->CopyResource(staging.Get(), traces_[tracesIndex_].Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    // (16-bit floats: sign, 5 bits of exponent, 10 of mantissa)
    auto half = [](std::uint16_t h) {
        const int e = (h >> 10) & 31, f = h & 1023;
        const float v = e == 0 ? std::ldexp(static_cast<float>(f), -24) : (e == 31 ? 65504.0f : std::ldexp(static_cast<float>(f + 1024), e - 25));
        return (h & 0x8000u) ? -v : v;
    };
    width = static_cast<int>(d.Width);
    height = static_cast<int>(d.Height);
    texels.resize(static_cast<size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const std::uint16_t*>(static_cast<const std::uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch);
        for (int x = 0; x < width * 4; ++x) texels[static_cast<size_t>(y) * width * 4 + x] = half(row[x]);
    }
    c->Unmap(staging.Get(), 0);
    return true;
}

// The blades' map's second target: what this frame's pass of a worn rubber does (the share it removes, the film and the rivulets it
// lays, laid or not), 8 bits a channel, four mips (the thick water reads its LOD 3: 1/8 of the map, its own size). Only on a pane with
// blades (the round's review: not on every side window), a sound wipe everywhere until the blades' pass writes its own.
bool FxWater::MakeQuality(ID3D11DeviceContext* c) {
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(width_);
    d.Height = static_cast<UINT>(height_);
    d.MipLevels = 4;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rd.Format = d.Format;
    rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    const bool good = dev && SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &quality_)) &&
                      SUCCEEDED(dev->CreateShaderResourceView(quality_.Get(), nullptr, &qualitySrv_)) &&
                      SUCCEEDED(dev->CreateRenderTargetView(quality_.Get(), &rd, &qualityRtv_));
    if (!good) {
        quality_.Reset();
        qualitySrv_.Reset();
        qualityRtv_.Reset();
        return false;
    }
    const float sound[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    c->ClearRenderTargetView(qualityRtv_.Get(), sound);
    c->GenerateMips(qualitySrv_.Get());
    return true;
}

bool FxWater::ReadMicro(ID3D11DeviceContext* c, int& width, int& height, std::vector<std::uint32_t>& texels) const {
    if (!micro_) return false;
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    D3D11_TEXTURE2D_DESC d{};
    micro_->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (!dev || FAILED(dev->CreateTexture2D(&d, nullptr, &staging))) return false;
    c->CopyResource(staging.Get(), micro_.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    width = static_cast<int>(d.Width);
    height = static_cast<int>(d.Height);
    texels.resize(static_cast<size_t>(width) * height);
    for (int y = 0; y < height; ++y)
        std::memcpy(texels.data() + static_cast<size_t>(y) * width, static_cast<const std::uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch,
                    static_cast<size_t>(width) * sizeof(std::uint32_t));
    c->Unmap(staging.Get(), 0);
    return true;
}

bool FxWater::ReadDrops(ID3D11DeviceContext* c, std::vector<float>& out) const {
    if (!drops_) return false;
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    D3D11_BUFFER_DESC d{};
    drops_->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.StructureByteStride = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging;
    if (!dev || FAILED(dev->CreateBuffer(&d, nullptr, &staging))) return false;
    c->CopyResource(staging.Get(), drops_.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    out.resize(d.ByteWidth / sizeof(float));
    std::memcpy(out.data(), m.pData, out.size() * sizeof(float));
    c->Unmap(staging.Get(), 0);
    return true;
}

bool FxWater::ReadFinal(ID3D11DeviceContext* c, int& width, int& height, std::vector<std::uint8_t>& texels) const {
    if (!final_) return false;
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    D3D11_TEXTURE2D_DESC d{};
    final_->GetDesc(&d);
    d.MipLevels = 1;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (!dev || FAILED(dev->CreateTexture2D(&d, nullptr, &staging))) return false;
    c->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, final_.Get(), 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    width = static_cast<int>(d.Width);
    height = static_cast<int>(d.Height);
    texels.resize(static_cast<size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y)
        std::memcpy(texels.data() + static_cast<size_t>(y) * width * 4, static_cast<const std::uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch,
                    static_cast<size_t>(width) * 4);
    c->Unmap(staging.Get(), 0);
    return true;
}

bool FxWater::MakeTraces(ID3D11DeviceContext* c) {
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(std::max(width_ / 2, 16));
    d.Height = static_cast<UINT>(std::max(height_ / 2, 16));
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    bool good = dev != nullptr;
    for (int i = 0; i < 2 && good; ++i)
        good = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &traces_[i])) && SUCCEEDED(dev->CreateShaderResourceView(traces_[i].Get(), nullptr, &tracesSrv_[i])) &&
               SUCCEEDED(dev->CreateRenderTargetView(traces_[i].Get(), nullptr, &tracesRtv_[i]));
    if (!good) {
        for (int i = 0; i < 2; ++i) {
            traces_[i].Reset();
            tracesSrv_[i].Reset();
            tracesRtv_[i].Reset();
        }
        return false;
    }
    const float zero[4] = {0, 0, 0, 0};
    for (int i = 0; i < 2; ++i) c->ClearRenderTargetView(tracesRtv_[i].Get(), zero);
    tracesW_ = static_cast<int>(d.Width);
    tracesH_ = static_cast<int>(d.Height);
    tracesIndex_ = 0;
    tracesEmpty_ = true;
    return true;
}

void FxWater::Step(ID3D11DeviceContext* c, const FxShared& s, const FxStep& in) {
    if (!ready_ || !s.ok) return;
    const float zero[4] = {0, 0, 0, 0};
    if (reset_) {
        const UINT none[4] = {0, 0, 0, 0};
        c->ClearUnorderedAccessViewUint(dropsUav_.Get(), none);
        c->ClearUnorderedAccessViewFloat(loadUav_.Get(), zero);
        for (int i = 0; i < 2; ++i) {
            for (int m = 0; m < mips_; ++m) c->ClearRenderTargetView(waterMipRtv_[i][m].Get(), zero);
            c->ClearRenderTargetView(fogRtv_[i].Get(), zero);
        }
        const float flat[4] = {0.5f, 0.5f, 0.0f, 0.0f};
        c->ClearRenderTargetView(finalRtv_.Get(), flat);
        c->GenerateMips(finalSrv_.Get());
        c->ClearRenderTargetView(wipersRtv_.Get(), zero);
        c->GenerateMips(wipersSrv_.Get());
        // (a sound wipe everywhere until the blades' pass writes its own: the drops, the trail and the thick water obey it - the review's
        // should-fix 5)
        const float sound[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        if (qualityRtv_) {
            c->ClearRenderTargetView(qualityRtv_.Get(), sound);
            c->GenerateMips(qualitySrv_.Get());
        }
        c->ClearUnorderedAccessViewUint(strokesUav_.Get(), none);
        strokesCopies_ = 0;
        for (int& n : strokeCount_) n = -1;
        if (tracesW_ > 0) {
            for (int i = 0; i < 2; ++i) c->ClearRenderTargetView(tracesRtv_[i].Get(), zero);
            tracesEmpty_ = true;
        }
        cursor_ = 0;
        emitCarry_ = dryFast_ = drySlow_ = sprayCarry_ = 0.0;
        meanCopies_ = 0;
        dropsCover_ = trailCover_ = 0.0f;
        // (round 11: the micro map dry, its sums' copies from before not read)
        if (microUav_) c->ClearUnorderedAccessViewUint(microUav_.Get(), none);
        microEmpty_ = true;
        microStatsCopies_ = 0;
        microZeroReads_ = 0;
        microCover_ = microRadius_ = microDryCover_ = microDryShare_ = 0.0f;
        reset_ = false;
    }
    if (!(in.dt > 0.0)) return; // (paused: the map stands as it is)
    lastStep_ = in.time;
    // (the micro map's remap copy, 10 s after the last remap: Remap)
    if (microOld_ && in.time - microOldAt_ > 10.0) {
        microOld_.Reset();
        microOldSrv_.Reset();
    }
    // (the drops' motion counters and the strokes' read-back: every step for the bench and the harness, else one in eight - FxStep::everyStats)
    const bool statsStep = in.everyStats || (statsTick_++ & 7u) == 0u;
    const float dt = static_cast<float>(std::min(in.dt, 0.1));
    const float unit = static_cast<float>(std::max(in.unit, 0.05));
    const float paneX = static_cast<float>(in.width) / unit, paneY = static_cast<float>(in.height) / unit;
    if (!in.forcesCb) return;
    const bool blades = in.wiperState != nullptr;
    ID3D11SamplerState* samp = s.linearClamp.Get();
    if (blades && !quality_ && !qualityFailed_ && !MakeQuality(c)) {
        qualityFailed_ = true;
        LogWarn("Reference water: the blades' quality record could not be made - the blades wipe as sound ones");
    }
    // (what the drops, the trail and the thick water read of it: a sound wipe - white - should it be missing)
    ID3D11ShaderResourceView* const qualityRead = blades ? (qualitySrv_ ? qualitySrv_.Get() : s.whiteSrv.Get()) : nullptr;

    c->IASetInputLayout(nullptr);
    c->RSSetState(s.raster.Get());
    c->OMSetDepthStencilState(s.noDepth.Get(), 0);
    c->GSSetShader(nullptr, nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->PSSetSamplers(0, 1, &samp);
    auto target = [&](ID3D11RenderTargetView* rtv, int w, int h) {
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        c->RSSetViewports(1, &vp);
        BindTargets(c, 1, &rtv, nullptr);
    };
    auto fullPass = [&](ID3D11PixelShader* ps) {
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(s.vsFull.Get(), nullptr, 0);
        c->PSSetShader(ps, nullptr, 0);
        c->OMSetBlendState(s.blendOpaque.Get(), zero, 0xFFFFFFFF);
        c->Draw(3, 0);
    };
    // (the bench's timing: 0-1 the blades, 1-2 the drops, 2-3 the water map, 3-4 the thick water, 4-5 what worn blades leave)
    auto mark = [&](int index) {
        if (in.profiler) in.profiler->Mark(c, index);
    };
    mark(0);
    // A worn blade (common/fxw_wear.hlsli): what its passes do goes into the quality record, what they leave into the traces map. A
    // sound one - Residue 0 and wear 0 - writes a sound wipe everywhere and leaves nothing.
    const bool worn = blades && (in.bladeWear > 0.0f || in.bladeDamage > 0.0f || in.filmExcessUm > 0.0f || in.tipRestM > 0.0f || in.tipLiftM > 0.0f);
    const float tracesNow = static_cast<float>(std::fmod(std::max(in.time, 0.0), static_cast<double>(hlsl::kFxTracesPeriod)));

    // ---- The blades' map ----
    if (blades) {
        WipersCb wc{};
        const double texelM = in.width / std::max(width_, 1);
        wc.pane[0] = unit;
        wc.pane[1] = dt;
        wc.pane[2] = static_cast<float>(std::fmod(in.time, 4096.0));
        wc.pane[3] = tracesNow;
        wc.blade[0] = kRubberHalf;
        wc.blade[1] = kRubberEdge;
        wc.blade[2] = std::clamp(in.bladeWear, 0.0f, 1.0f);
        wc.blade[3] = static_cast<float>(texelM);
        wc.wear0[0] = std::clamp(in.bladeDamage, 0.0f, 1.0f);
        wc.wear0[1] = std::clamp(in.filmExcessUm, 0.0f, 20.0f);
        wc.wear0[2] = std::clamp(in.filmWetUm, 0.0f, 20.0f);
        wc.wear0[3] = std::clamp(in.chatter, 0.0f, 1.0f);
        wc.wear1[0] = std::clamp(in.setStrength, 0.0f, 1.0f);
        wc.wear1[1] = std::clamp(in.tear, 0.0f, 1.0f);
        wc.wear1[2] = std::clamp(in.clawGap, 0.0f, 0.5f);
        wc.wear1[3] = std::clamp(in.tipLiftM, 0.0f, 0.2f);
        for (int a = 0; a < 4; ++a) wc.tip[a] = std::clamp(in.tipCut[a], 0.0f, 0.5f);
        wc.wear2[0] = std::clamp(in.tipRestM, 0.0f, 0.2f);
        wc.wear2[1] = hlsl::asfloat(in.armSalt);
        wc.wear2[2] = hlsl::asfloat(in.wearModes);
        // (the edge's water read over some 15 mm whatever the quality: the review's should-fix 3)
        wc.wear2[3] = static_cast<float>(std::clamp(std::log2(0.015 / std::max(texelM, 1e-5)), 0.0, static_cast<double>(mips_ - 1)));
        wc.wear3[0] = std::clamp(in.smearBeads, 0.0f, 1.0f);
        wc.wear3[1] = std::clamp(in.glassWet, 0.0f, 1.0f);
        Upload(c, s.wipersCb.Get(), &wc, sizeof(wc));
        ID3D11Buffer* cbs[2] = {in.forcesCb, s.wipersCb.Get()};
        // The strokes first: the map's pass reads this frame's.
        {
            c->CSSetConstantBuffers(0, 2, cbs);
            c->CSSetShaderResources(0, 1, &in.wiperState);
            ID3D11UnorderedAccessView* u = strokesUav_.Get();
            const UINT keep = static_cast<UINT>(-1);
            c->CSSetUnorderedAccessViews(0, 1, &u, &keep);
            c->CSSetShader(s.csStrokes.Get(), nullptr, 0);
            c->Dispatch(1, 1, 1);
            UnbindAll(c);
            // (for the logs: this step's into the ring, the oldest out of it)
            if (statsStep && strokesStaging_[strokesRing_]) {
                c->CopyResource(strokesStaging_[strokesRing_].Get(), strokes_.Get());
                const int oldest = (strokesRing_ + 1) % 3;
                strokesRing_ = oldest;
                if (++strokesCopies_ >= 3 && strokesStaging_[oldest]) {
                    D3D11_MAPPED_SUBRESOURCE ms{};
                    if (SUCCEEDED(c->Map(strokesStaging_[oldest].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms))) {
                        const auto* f = static_cast<const float*>(ms.pData);
                        for (int a = 0; a < 4; ++a) strokeCount_[a] = static_cast<int>(f[4 * a]);
                        c->Unmap(strokesStaging_[oldest].Get(), 0);
                    }
                }
            }
        }
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
        c->RSSetViewports(1, &vp);
        ID3D11RenderTargetView* rtvs[2] = {wipersRtv_.Get(), qualityRtv_.Get()};
        BindTargets(c, 2, rtvs, nullptr);
        c->PSSetConstantBuffers(0, 2, cbs);
        c->PSSetSamplers(0, 1, &samp);
        // (t1: the water map of the frame before - what the rubber meets; t2: the strokes)
        ID3D11ShaderResourceView* t[3] = {in.wiperState, waterSrv_[waterIndex_].Get(), strokesSrv_.Get()};
        c->PSSetShaderResources(0, 3, t);
        fullPass(s.psWipers.Get());
        UnbindAll(c);
        c->GenerateMips(wipersSrv_.Get());
        if (qualitySrv_) c->GenerateMips(qualitySrv_.Get());
    }
    mark(1);

    // ---- The drops: birth, then a step ----
    emitCarry_ = std::min(emitCarry_ + static_cast<double>(in.candidates) * dt, 8192.0);
    const std::uint32_t candidateRoom = static_cast<std::uint32_t>(capacity_ / static_cast<int>(hlsl::kFxBirthTries));
    const std::uint32_t rainCandidates = static_cast<std::uint32_t>(std::min(emitCarry_, static_cast<double>(candidateRoom)));
    emitCarry_ -= rainCandidates;
    // (the vehicle ahead's spray: its coarse drops after the rain's, in the room the rain leaves - each issued candidate is born where a pick
    // falls under its share of the cloud, sprayIssue issued for one born on average)
    sprayCarry_ = in.sprayCandidates > 0.0f
                      ? std::min(sprayCarry_ + static_cast<double>(in.sprayCandidates) * std::max(in.sprayIssue, 1.0f) * dt, 8192.0)
                      : 0.0;
    const std::uint32_t sprayCandidates = static_cast<std::uint32_t>(std::min(sprayCarry_, static_cast<double>(candidateRoom - rainCandidates)));
    sprayCarry_ -= sprayCandidates;
    const std::uint32_t candidates = rainCandidates + sprayCandidates;
    // The joining's grid: cells twice the reach of the largest joined drop's stamp, made for this pane's size as needed.
    const float joinCell = std::max(0.012f, 2.0f * hlsl::kFxJoinReach * hlsl::FxDropRadius(hlsl::kFxSizeMost) * in.radiusScale * hlsl::kFxQuad);
    const UINT gridW = static_cast<UINT>(std::ceil(paneX / joinCell)) + 1u, gridH = static_cast<UINT>(std::ceil(paneY / joinCell)) + 1u;
    if (gridW * gridH > cellHeadCount_) {
        ComPtr<ID3D11Device> dev;
        c->GetDevice(&dev);
        const UINT cells = gridW * gridH + gridW * gridH / 4u;
        cellHead_ = CreateTypedBuffer(dev.Get(), DXGI_FORMAT_R32_UINT, 4, cells);
        cellHeadUav_.Reset();
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_R32_UINT;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = cells;
        cellHeadCount_ = cellHead_ && SUCCEEDED(dev->CreateUnorderedAccessView(cellHead_.Get(), &ud, &cellHeadUav_)) ? cells : 0u;
    }
    const int joinEvery = std::max(in.joinEvery, 0);
    const bool joining = joinEvery > 0 && in.frame % static_cast<std::uint64_t>(joinEvery) == 0 && cellHeadCount_ >= gridW * gridH && cellNextUav_ &&
                         mergeTargetUav_ && accumUav_ && joinInfoUav_;
    {
        SimCb k{};
        k.step[0] = dt;
        k.step[1] = dt * 60.0f;
        k.step[2] = static_cast<float>(std::fmod(in.time, 4096.0));
        k.step[3] = blades ? 1.0f : 0.0f;
        k.pane[0] = paneX;
        k.pane[1] = paneY;
        k.pane[2] = 1.0f / paneX;
        k.pane[3] = 1.0f / paneY;
        k.force[0] = in.force[0];
        k.force[1] = in.force[1];
        k.air[0] = in.airDrag;
        k.air[1] = in.airPress;
        k.air[2] = in.airNormal;
        k.air[3] = std::clamp(in.ageing, 0.1f, 10.0f);
        k.gain[0] = in.tangentGain;
        k.gain[1] = in.lateralGain;
        k.gain[2] = std::clamp(in.headwind, 0.0f, 1.0f);
        k.gain[3] = std::clamp(in.clearing, 0.0f, 1.0f);
        k.rain[0] = in.facing;
        k.rain[1] = std::clamp(in.exposure, 0.0f, 1.0f);
        k.rain[2] = in.chanceA;
        k.rain[3] = in.chanceB;
        k.born[0] = in.stickChance;
        k.born[1] = in.speedFactor;
        k.born[2] = 16.0f * paneX / static_cast<float>(width_); // (the outline read as wide as its LOD 4)
        k.born[3] = std::clamp(in.airShare, 0.0f, 1.0f);
        k.count[0] = static_cast<std::uint32_t>(capacity_);
        k.count[1] = candidates;
        k.count[2] = cursor_;
        k.count[3] = static_cast<std::uint32_t>(in.frame) * 16u + static_cast<std::uint32_t>(in.seed & 15); // (each pane its own draws)
        k.merge[0] = joinCell;
        k.merge[1] = 1.0f / joinCell;
        k.merge[2] = static_cast<float>(gridW);
        k.merge[3] = static_cast<float>(gridH);
        k.shape[0] = in.radiusScale;
        k.shape[1] = in.elongationGain;
        k.shape[2] = std::clamp(in.heldAgeing, 0.05f, 1.0f);
        k.shape[3] = static_cast<float>(std::max(joinEvery, 1));
        k.rainDir[0] = in.rainAcross;
        k.rainDir[1] = in.rainDown;
        k.rainDir[2] = std::clamp(in.rainSlant, 0.0f, 1.0f);
        k.rainDir[3] = std::clamp(in.landReach, 0.0f, 1.5f);
        k.tune[0] = std::clamp(in.joinReach, 0.0f, 1.5f);
        k.tune[1] = std::clamp(in.sizePower, 0.25f, 4.0f);
        k.tune[2] = std::clamp(in.sizeScale, 0.1f, 3.0f);
        k.tune[3] = std::max(in.heldSpeed, 0.0f);
        k.tune2[0] = std::max(in.joinLooseFrom, 0.0f);
        k.tune2[1] = std::clamp(in.joinLooseStick, -0.2f, 1.0f);
        k.tune2[2] = std::clamp(in.joinHops, 0.0f, 16.0f);
        k.tune2[3] = in.joinCapped ? 1.0f : 0.0f;
        k.tune3[0] = std::max(in.runSpeed, 0.0f);
        k.tune3[1] = std::clamp(in.fineShare, 0.0f, 0.9f);
        k.tune3[2] = std::clamp(in.fineSize, 0.0f, 1.0f);
        k.tune3[3] = std::clamp(in.drag, 0.0f, 20.0f);
        k.tune4[0] = std::max(in.releaseFrom, 0.0f);
        k.tune4[1] = std::max(in.releaseRate, 0.0f);
        k.tune4[2] = std::max(in.holdFrom, 0.0f);
        k.tune4[3] = std::max(in.holdTo, in.holdFrom + 1e-6f);
        k.tune5[0] = std::clamp(in.bigSpeed, 0.0f, 20.0f);
        k.tune5[1] = std::clamp(in.standReach, 0.0f, 1.5f);
        k.tune5[2] = std::clamp(in.pin, 0.0f, 1.0f);
        for (int e = 0; e < 16; ++e) k.sizes[e] = std::clamp(in.sizeTable[e], 0.0f, hlsl::kFxSizeMost);
        // (the vehicle ahead's spray: g_fxSpray0..3 - common/fxw_spray.hlsli FxSprayShare)
        k.spray[0] = static_cast<float>(rainCandidates);
        k.spray[1] = std::clamp(in.sprayDensity, 0.0f, 1.2f);
        k.spray[2] = std::clamp(in.sprayCrown, 0.0f, 1.0f);
        k.spray[3] = std::clamp(in.sprayFacing, 0.0f, 1.0f);
        k.spray[4] = in.sprayVel[0] / std::max(unit, 1e-3f);
        k.spray[5] = in.sprayVel[1] / std::max(unit, 1e-3f);
        k.spray[6] = std::clamp(in.spraySize, 0.02f, hlsl::kFxSizeMost);
        k.spray[7] = std::clamp(in.sprayAccept, 0.0f, 1.0f);
        for (int e = 0; e < 4; ++e) {
            k.spray[8 + e] = in.sprayBand[e];
            k.spray[12 + e] = in.sprayLateral[e];
        }
        k.spray[15] = unit;
        Upload(c, s.simCb.Get(), &k, sizeof(k));
        ID3D11Buffer* cb[2] = {s.simCb.Get(), in.forcesCb};
        c->CSSetConstantBuffers(0, 2, cb);
        c->CSSetSamplers(0, 1, &samp);
        ID3D11ShaderResourceView* t[4] = {waterSrv_[waterIndex_].Get(), blades ? wipersSrv_.Get() : nullptr, s.whiteSrv.Get(),
                                          qualityRead};
        c->CSSetShaderResources(0, 4, t);
        if (statsUav_ && statsStep) {
            const UINT zero4[4] = {0, 0, 0, 0};
            c->ClearUnorderedAccessViewUint(statsUav_.Get(), zero4);
        }
        // (u7 unbound on a step without the counters: the shader's atomics on it are dropped - FxStep::everyStats)
        ID3D11UnorderedAccessView* u[8] = {dropsUav_.Get(), loadUav_.Get(), cellHeadUav_.Get(), cellNextUav_.Get(), mergeTargetUav_.Get(), accumUav_.Get(),
                                           joinInfoUav_.Get(), statsStep ? statsUav_.Get() : nullptr};
        UINT keep[8];
        for (UINT& k7 : keep) k7 = static_cast<UINT>(-1);
        c->CSSetUnorderedAccessViews(0, 8, u, keep);
        if (candidates > 0) {
            c->CSSetShader(s.csEmit.Get(), nullptr, 0);
            c->Dispatch((candidates + 63) / 64, 1, 1);
        }
        if (joining) {
            const UINT groups = (static_cast<UINT>(capacity_) + 63) / 64;
            c->CSSetShader(s.csHashClear.Get(), nullptr, 0);
            c->Dispatch((gridW * gridH + 255) / 256, 1, 1);
            c->CSSetShader(s.csHashInsert.Get(), nullptr, 0);
            c->Dispatch(groups, 1, 1);
            c->CSSetShader(s.csMergeFind.Get(), nullptr, 0);
            c->Dispatch(groups, 1, 1);
            c->CSSetShader(s.csMergeApply.Get(), nullptr, 0);
            c->Dispatch(groups, 1, 1);
            c->CSSetShader(s.csMergeResolve.Get(), nullptr, 0);
            c->Dispatch(groups, 1, 1);
        }
        c->CSSetShader(s.csSim.Get(), nullptr, 0);
        c->Dispatch((static_cast<UINT>(capacity_) + 63) / 64, 1, 1);
        UnbindAll(c);
        cursor_ = (cursor_ + candidates * hlsl::kFxBirthTries) % static_cast<std::uint32_t>(capacity_);
    }
    mark(2);

    // ---- The water map ----
    // The trail dries in whole steps of its 8 bits: what a frame's time does not fill waits for the next.
    auto ticks = [&](double& carry, float rate) {
        carry += static_cast<double>(rate) * dt;
        const double whole = std::floor(carry * 127.0) / 127.0;
        carry -= whole;
        return static_cast<float>(whole);
    };
    WaterCb w{};
    w.pane[0] = paneX;
    w.pane[1] = paneY;
    w.pane[2] = 1.0f / paneX;
    w.pane[3] = 1.0f / paneY;
    const float dryScale = std::clamp(in.trailDry, 0.1f, 10.0f);
    w.dry[0] = ticks(dryFast_, hlsl::kFxDryFast * dryScale);
    w.dry[1] = ticks(drySlow_, hlsl::kFxDrySlow * dryScale);
    w.dry[2] = 0.0f;
    w.dry[3] = dt;
    w.size[0] = static_cast<float>(width_);
    w.size[1] = static_cast<float>(height_);
    w.size[2] = in.radiusScale;
    w.size[3] = static_cast<float>(std::fmod(in.time, 4096.0));
    w.fog[0] = blades ? 1.0f : 0.0f;
    w.fog[1] = std::clamp(in.rain, 0.0f, 1.0f);
    w.fog[2] = std::clamp(in.smearBeads, 0.0f, 1.0f); // (PSFxTraces: the share of a worn blade's film that beads - FxTracesStep)
    w.air[0] = std::max(in.airSpeed, 0.0f);
    Upload(c, s.waterCb.Get(), &w, sizeof(w));
    ID3D11Buffer* wcb = s.waterCb.Get();
    c->VSSetConstantBuffers(0, 1, &wcb);
    c->PSSetConstantBuffers(0, 1, &wcb);
    c->PSSetSamplers(0, 1, &samp);
    const int before = waterIndex_, now = 1 - waterIndex_;
    {
        // The trail of the frame before, dried and wiped; the drops' channels empty.
        target(waterMipRtv_[now][0].Get(), width_, height_);
        ID3D11ShaderResourceView* t[2] = {waterSrv_[before].Get(), blades ? wipersSrv_.Get() : nullptr};
        c->PSSetShaderResources(1, 2, t);
        ID3D11ShaderResourceView* quality = qualityRead;
        c->PSSetShaderResources(4, 1, &quality);
        fullPass(s.psFade.Get());
        // Every drop stamped anew.
        ID3D11ShaderResourceView* none[2] = {};
        c->PSSetShaderResources(1, 2, none);
        ID3D11ShaderResourceView* drops = dropsSrv_.Get();
        c->VSSetShaderResources(0, 1, &drops);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        c->VSSetShader(s.vsSplat.Get(), nullptr, 0);
        c->PSSetShader(s.psSplat.Get(), nullptr, 0);
        c->OMSetBlendState(s.blendOver.Get(), zero, 0xFFFFFFFF);
        c->DrawInstanced(4, static_cast<UINT>(capacity_), 0, 0);
        UnbindAll(c);
    }
    // (performance, 2026-11-17: the levels up to the highest any pass reads. The rules read at most LOD 4.5 - level 5: fxw_water.hlsl,
    // fxw_sim.hlsl. Only the blades' pass reads higher, a worn rubber's edge at wear2[3] (fxw_wipers.hlsl), and it reads the map of
    // the step before: a pane that can have blades (FxStep::bladePane) builds the whole chain on every step, blades or not, for blades
    // that may be there on the next one. The other panes' top level was built every step and read by nothing.)
    const int mipsRead = in.bladePane ? mips_ - 1 : std::min(mips_ - 1, 5);
    for (int m = 1; m <= mipsRead; ++m) {
        // Each level a cubic B-spline of the one above.
        w.size[0] = static_cast<float>(std::max(width_ >> (m - 1), 1));
        w.size[1] = static_cast<float>(std::max(height_ >> (m - 1), 1));
        Upload(c, s.waterCb.Get(), &w, sizeof(w));
        target(waterMipRtv_[now][m].Get(), std::max(width_ >> m, 1), std::max(height_ >> m, 1));
        ID3D11ShaderResourceView* above = waterMipSrv_[now][m - 1].Get();
        c->PSSetShaderResources(1, 1, &above);
        fullPass(s.psMip.Get());
        UnbindAll(c);
    }
    {
        target(finalRtv_.Get(), width_, height_);
        ID3D11ShaderResourceView* map = waterSrv_[now].Get();
        c->PSSetShaderResources(1, 1, &map);
        fullPass(s.psFinalize.Get());
        UnbindAll(c);
        c->GenerateMips(finalSrv_.Get());
        // The drops' motion (sampled an eighth a step): this step's counters into the ring, the oldest read.
        if (statsStep && stats_ && statsStaging_[statsRing_]) {
            c->CopyResource(statsStaging_[statsRing_].Get(), stats_.Get());
            const int oldest = (statsRing_ + 1) % 3;
            statsRing_ = oldest;
            if (++statsCopies_ >= 3 && statsStaging_[oldest]) {
                D3D11_MAPPED_SUBRESOURCE ms{};
                if (SUCCEEDED(c->Map(statsStaging_[oldest].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms))) {
                    const auto* n = static_cast<const std::uint32_t*>(ms.pData);
                    standingDrops_ = static_cast<int>(n[0]) * 8;
                    runningDrops_ = static_cast<int>(n[1]) * 8;
                    runningMean_ = n[1] > 0 ? static_cast<float>(static_cast<double>(n[2]) / n[1] / 10000.0) : 0.0f;
                    runningFastest_ = static_cast<float>(n[3] / 10000.0);
                    c->Unmap(statsStaging_[oldest].Get(), 0);
                }
            }
        }
        // The pane's mean cover, for the logs and the dry-glass rest: this step's into the ring, the oldest out of it.
        c->CopySubresourceRegion(meanStaging_[meanRing_].Get(), 0, 0, 0, 0, final_.Get(), meanMip_, nullptr);
        meanRing_ = (meanRing_ + 1) % 3;
        if (++meanCopies_ >= 3) {
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(c->Map(meanStaging_[meanRing_].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
                const auto* px = static_cast<const std::uint8_t*>(m.pData);
                trailCover_ = px[2] / 255.0f;
                dropsCover_ = px[3] / 255.0f;
                c->Unmap(meanStaging_[meanRing_].Get(), 0);
            }
        }
    }
    mark(3);
    {
        const int fogNow = 1 - fogIndex_;
        target(fogRtv_[fogNow].Get(), std::max(width_ / 8, 16), std::max(height_ / 8, 16));
        ID3D11ShaderResourceView* t[4] = {waterSrv_[now].Get(), blades ? wipersSrv_.Get() : nullptr, fogSrv_[fogIndex_].Get(),
                                          qualityRead};
        c->PSSetShaderResources(1, 4, t);
        fullPass(s.psFog.Get());
        UnbindAll(c);
        fogIndex_ = fogNow;
    }
    mark(4);
    // ---- What worn blades left (common/fxw_wear.hlsli FxTracesStep): the film, its droplets, the rivulets ----
    if (worn && tracesW_ == 0 && !tracesFailed_ && !MakeTraces(c)) {
        tracesFailed_ = true;
        LogWarn("Reference water: the worn blades' traces map could not be made - their film and rivulets are not drawn");
    }
    if (blades && tracesW_ > 0) {
        if (worn) {
            // (FxWaterCB holds the last mip's size after the mips' loop: set again - the review's should-fix 4)
            w.size[0] = static_cast<float>(tracesW_);
            w.size[1] = static_cast<float>(tracesH_);
            w.air[1] = hlsl::FxClearingRate(in.airSpeed, in.rain);
            w.air[2] = tracesNow;
            w.air[3] = hlsl::FxSmearMostMix(std::clamp(in.bladeDamage, 0.0f, 1.0f), std::clamp(in.clawGap, 0.0f, 0.5f), std::clamp(in.smearBeads, 0.0f, 1.0f));
            Upload(c, s.waterCb.Get(), &w, sizeof(w));
            c->PSSetConstantBuffers(0, 1, &wcb);
            c->PSSetSamplers(0, 1, &samp);
            const int tracesTo = 1 - tracesIndex_;
            target(tracesRtv_[tracesTo].Get(), tracesW_, tracesH_);
            ID3D11ShaderResourceView* t[5] = {waterSrv_[now].Get(), nullptr, nullptr, qualitySrv_.Get(), tracesSrv_[tracesIndex_].Get()};
            c->PSSetShaderResources(1, 5, t);
            fullPass(s.psTraces.Get());
            UnbindAll(c);
            tracesIndex_ = tracesTo;
            tracesEmpty_ = false;
        } else if (!tracesEmpty_) {
            // (the wear set to none: nothing is left)
            for (int i = 0; i < 2; ++i) c->ClearRenderTargetView(tracesRtv_[i].Get(), zero);
            tracesEmpty_ = true;
        }
    }
    mark(5);
    // ---- The micro map (round 11; common/fxw_micro.hlsli FxMicroStep): the droplets too small to be drops ----
    if (micro_ && s.csMicro) {
        const UINT none4[4] = {0, 0, 0, 0};
        // (droplets likely to land - the open glass's deposit against what takes them off, a dry-glass share of some 9 % and up - or to
        // bead from drying trails: the glass material keeps looking at the map whatever the read-backs say; MicroShows)
        const float landing = (std::max(in.microDeposit, 0.0f) + std::max(in.sprayMicroDeposit, 0.0f)) * (1.0f - std::clamp(in.microWet, 0.0f, 1.0f));
        // (the droplets a runner leaves as it runs - common/fxw_micro.hlsli FxMicroStep 3b: TrailDroplets as the drying trail's beads'
        // radius carries it (sim::ComputeMicroRain: 0.45 mm x TrailDroplets), the lamellae as the beads' gain does (0.9 x (1 - wet), 0 at
        // TrailDroplets 0), and the air over the glass - at speed it drives the runners and they leave a film: none from some 12 m/s
        // along the glass)
        const float trailDroplets = std::clamp(in.microBeadRadius / hlsl::kFxMicroBeadRadius, 0.0f, 2.0f);
        const float trailSize = in.microBeadGain > 0.0f ? hlsl::kFxTrailDropletSize * trailDroplets : 0.0f;
        const float trailGate = std::clamp(in.microBeadGain / 0.9f, 0.0f, 1.0f) * (1.0f - hlsl::smoothstep(4.0f, 12.0f, in.airSpeed));
        microSourceLikely_ = landing > 0.1f * (std::max(in.microOverrun, 0.0f) + std::max(in.microDecay, 0.0f) + 1e-4f) ||
                             (in.microBeadGain > 0.2f && trailCover_ > 0.01f) || (trailSize > 0.0f && trailGate > 0.05f && dropsCover_ > 0.004f);
        if (!in.microOn) {
            // (SmallDroplets and TrailDroplets both 0: none at all - cleared once, not stepped)
            if (!microEmpty_) {
                c->ClearUnorderedAccessViewUint(microUav_.Get(), none4);
                microEmpty_ = true;
                microStatsCopies_ = 0;
                microZeroReads_ = 0;
                microCover_ = microRadius_ = microDryCover_ = microDryShare_ = 0.0f;
            }
        } else if (in.microDeposit > 0.0f || in.sprayMicroDeposit > 0.0f || trailCover_ > 0.002f || dropsCover_ > 0.002f ||
                   (!microEmpty_ && (microStatsCopies_ < kMicroRing || microCover_ > 0.0005f))) {
            // (nothing lands, no water to bead or take them, and the map holds next to none: it rests as it is)
            w.size[0] = static_cast<float>(microW_);
            w.size[1] = static_cast<float>(microH_);
            w.micro0[0] = std::max(in.microDeposit, 0.0f);
            w.micro0[1] = std::clamp(in.microRadius, hlsl::kFxMicroRadiusLeast, 0.9f);
            w.micro0[2] = std::max(in.microCoarsen, 0.0f);
            w.micro0[3] = std::max(in.microOverrun, 0.0f);
            w.micro1[0] = std::clamp(in.microWet, 0.0f, 1.0f);
            w.micro1[1] = std::max(in.microBeadGain, 0.0f);
            w.micro1[2] = std::clamp(in.microBeadRadius, hlsl::kFxMicroRadiusLeast, 0.9f);
            w.micro1[3] = std::max(in.microDecay, 0.0f);
            w.micro2[0] = std::max(in.microUptake, 0.0f);
            w.micro2[1] = std::clamp(in.microCap, 0.0f, hlsl::kFxMicroCoverMost);
            microSeed_ = static_cast<std::uint32_t>(in.frame * 0x9E3779B1ull) ^ (static_cast<std::uint32_t>(in.seed) * 0x85EBCA6Bu);
            w.micro2[2] = hlsl::asfloat(microSeed_);
            w.micro2[3] = unit;
            w.micro3[0] = trailSize;
            w.micro3[1] = trailGate;
            w.micro3[2] = w.micro3[3] = 0.0f;
            // (the vehicle ahead's spray: g_fwSpray0..2)
            w.spray0[0] = std::max(in.sprayMicroDeposit, 0.0f);
            w.spray0[1] = std::clamp(in.sprayMicroRadius, hlsl::kFxMicroRadiusLeast, 0.9f);
            w.spray0[2] = std::max(in.sprayMicroCoarsen, 0.0f);
            w.spray0[3] = 0.0f;
            for (int e = 0; e < 4; ++e) {
                w.spray1[e] = in.sprayBand[e];
                w.spray2[e] = in.sprayLateral[e];
            }
            Upload(c, s.waterCb.Get(), &w, sizeof(w));
            ID3D11Buffer* mcb = s.waterCb.Get();
            c->CSSetConstantBuffers(0, 1, &mcb);
            // (t1 this frame's water map, t2 the blades' map, t4 their pass - the quality record, or the sound wipe's white stand-in should it
            // be missing -, t6 the water map of the frame before)
            ID3D11ShaderResourceView* t[7] = {nullptr, waterSrv_[now].Get(), blades ? wipersSrv_.Get() : nullptr, nullptr, qualityRead, nullptr,
                                              waterSrv_[before].Get()};
            c->CSSetShaderResources(0, 7, t);
            c->ClearUnorderedAccessViewUint(microStatsUav_.Get(), none4);
            ID3D11UnorderedAccessView* u[2] = {microUav_.Get(), microStatsUav_.Get()};
            const UINT keep2[2] = {static_cast<UINT>(-1), static_cast<UINT>(-1)};
            c->CSSetUnorderedAccessViews(1, 2, u, keep2);
            c->CSSetShader(s.csMicro.Get(), nullptr, 0);
            c->Dispatch((static_cast<UINT>(microW_) + 7u) / 8u, (static_cast<UINT>(microH_) + 7u) / 8u, 1);
            UnbindAll(c);
            microEmpty_ = false;
            // (its sums for the logs: this step's into the ring, the oldest read)
            if (microStatsStaging_[microStatsRing_]) {
                c->CopyResource(microStatsStaging_[microStatsRing_].Get(), microStats_.Get());
                const int oldest = (microStatsRing_ + 1) % kMicroRing;
                microStatsRing_ = oldest;
                if (++microStatsCopies_ >= kMicroRing && microStatsStaging_[oldest]) {
                    D3D11_MAPPED_SUBRESOURCE ms{};
                    if (SUCCEEDED(c->Map(microStatsStaging_[oldest].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms))) {
                        const auto* n = static_cast<const std::uint32_t*>(ms.pData);
                        const double texels = static_cast<double>(microW_) * microH_;
                        microCover_ = static_cast<float>(n[0] / 1000.0 / texels);
                        microRadius_ = n[0] > 0 ? static_cast<float>(static_cast<double>(n[1]) / n[0]) : 0.0f;
                        microDryCover_ = n[3] > 0 ? static_cast<float>(n[2] / 1000.0 / n[3]) : 0.0f;
                        microDryShare_ = static_cast<float>(n[3] / texels);
                        microZeroReads_ = microCover_ < 0.0002f ? std::min(microZeroReads_ + 1, 8) : 0;
                        c->Unmap(microStatsStaging_[oldest].Get(), 0);
                    }
                }
            }
        }
    }
    mark(6);
    waterIndex_ = now;
}

} // namespace rr::gfx
