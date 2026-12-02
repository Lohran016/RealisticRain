#pragma once
// Direct3D 11 helpers: pipeline state backup/restore (the plugin must leave the game's context exactly as it found
// it), resource creation shortcuts and a non-blocking GPU timestamp profiler.

#include <d3d11_1.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

namespace rr::gfx {

template <class T>
using ComPtr = Microsoft::WRL::ComPtr<T>;

// A constant buffer binding with its range: the game binds ranges of one large ring buffer (D3D11.1
// *SetConstantBuffers1), so restoring only the buffer would rebind it from its start - and every later draw of the
// game that keeps that binding would read another draw's constants (the sky went black that way).
struct CbRange {
    ID3D11Buffer* buffer = nullptr; // referenced
    UINT first = 0;                 // in 16-byte constants
    UINT count = 0;                 // 0: the whole buffer (bound without a range)
};
enum class Stage { VS, PS, CS };
void GetConstantBuffers(ID3D11DeviceContext* ctx, Stage stage, UINT slot, UINT n, CbRange* out); // references the buffers
void SetConstantBuffers(ID3D11DeviceContext* ctx, Stage stage, UINT slot, UINT n, const CbRange* in);
void ReleaseConstantBuffers(UINT n, CbRange* cbs);

// Saves every piece of pipeline state the plugin's passes may touch and restores it on destruction.
class StateBackup {
public:
    explicit StateBackup(ID3D11DeviceContext* ctx);
    ~StateBackup();
    StateBackup(const StateBackup&) = delete;
    StateBackup& operator=(const StateBackup&) = delete;

private:
    static constexpr UINT kSlots = 8;
    ID3D11DeviceContext* ctx_;
    // IA
    ID3D11InputLayout* layout_ = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology_{};
    ID3D11Buffer* vb_ = nullptr;
    UINT vbStride_ = 0, vbOffset_ = 0;
    ID3D11Buffer* ib_ = nullptr;
    DXGI_FORMAT ibFormat_{};
    UINT ibOffset_ = 0;
    // Shaders and their resources
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11GeometryShader* gs_ = nullptr;
    ID3D11HullShader* hs_ = nullptr;
    ID3D11DomainShader* ds_ = nullptr;
    ID3D11ComputeShader* cs_ = nullptr;
    std::array<CbRange, 2> vsCb_{}, psCb_{};
    static constexpr UINT kCsCbSlots = 4; // the water sheet's substeps bind b2
    std::array<CbRange, kCsCbSlots> csCb_{};
    static constexpr UINT kSrvSlots = 14; // (the vertex and compute stages: the passes bind up to t9 there)
    // The pixel stage: the composite binds up to t31 (t23, t24 the views beside this one, t25 the picture's lamps, t26 - t28 the
    // reference water's maps, t29, t30 what its worn blades left and their strokes, t31 its micro map, t32, t33 the lamps' maps of
    // the views beside this one; t34 the reference water's smaller picture, in its resolve pass). It stood at 14 while the composite grew
    // to t21, and at 23 while it grew to t25: what the game had bound from there on was left as the composite's own textures, or unbound.
    static constexpr UINT kPsSrvSlots = 35;
    std::array<ID3D11ShaderResourceView*, kSrvSlots> vsSrv_{}, csSrv_{};
    std::array<ID3D11ShaderResourceView*, kPsSrvSlots> psSrv_{};
    std::array<ID3D11SamplerState*, 2> psSamp_{}, csSamp_{}, vsSamp_{};
    std::array<ID3D11UnorderedAccessView*, kSlots> csUav_{};
    // RS / OM
    ID3D11RasterizerState* rs_ = nullptr;
    UINT numViewports_ = 0;
    D3D11_VIEWPORT viewports_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    UINT numScissors_ = 0;
    D3D11_RECT scissors_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> rtv_{};
    ID3D11DepthStencilView* dsv_ = nullptr;
    std::array<ID3D11UnorderedAccessView*, kSlots> omUav_{};
    ID3D11BlendState* blend_ = nullptr;
    FLOAT blendFactor_[4]{};
    UINT sampleMask_ = 0;
    ID3D11DepthStencilState* depthState_ = nullptr;
    UINT stencilRef_ = 0;
};

// Binds render targets without ID3D11DeviceContext::OMSetRenderTargets: graphics mods hook that one call to follow the
// game's passes (snowymoon's dxgi proxy does), and the plugin's own binds in the middle of the game's frame must stay
// invisible to them - seen, they cost the sky behind the windshield. keepUavs keeps the bound pixel-stage UAVs (a bind
// inside the game's pass), otherwise they are unbound like OMSetRenderTargets does.
void BindTargets(ID3D11DeviceContext* ctx, UINT n, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv, bool keepUavs = false);

// Unbinds everything the plugin's passes use so resources can switch between SRV/UAV/RTV roles safely.
void UnbindAll(ID3D11DeviceContext* ctx);

ComPtr<ID3D11Buffer> CreateStructuredBuffer(ID3D11Device* dev, UINT stride, UINT count, bool uav, bool srv, bool dynamic = false);
ComPtr<ID3D11Buffer> CreateTypedBuffer(ID3D11Device* dev, DXGI_FORMAT format, UINT elementSize, UINT count);
ComPtr<ID3D11Buffer> CreateConstantBuffer(ID3D11Device* dev, UINT size, bool dynamic);

// Uploads `size` bytes into a dynamic buffer with WRITE_DISCARD.
bool Upload(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const void* data, size_t size);

// Non-blocking GPU timer: up to 8 named intervals per frame, results read back a few frames later.
class GpuProfiler {
public:
    static constexpr int kMaxMarks = 8;
    static constexpr int kFrames = 4;
    bool Init(ID3D11Device* dev);
    void BeginFrame(ID3D11DeviceContext* ctx);
    void Mark(ID3D11DeviceContext* ctx, int index); // timestamp at mark `index` (0 = start)
    void EndFrame(ID3D11DeviceContext* ctx);
    // Milliseconds between mark a and mark b of the most recent completed frame (smoothed).
    double Interval(int a, int b) const { return smoothed_[a][b]; }
    bool Valid() const { return valid_; }

private:
    void Collect(ID3D11DeviceContext* ctx);
    struct Frame {
        ComPtr<ID3D11Query> disjoint;
        std::array<ComPtr<ID3D11Query>, kMaxMarks> stamps;
        std::array<bool, kMaxMarks> used{};
        bool pending = false;
    };
    std::array<Frame, kFrames> frames_;
    int current_ = 0;
    bool valid_ = false;
    double smoothed_[kMaxMarks][kMaxMarks]{};
};

} // namespace rr::gfx
