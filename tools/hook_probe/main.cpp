// hook_probe: the plugin's own context hooks on a Direct3D 11 device of this program, no game.
//
// Direct3D 11 keeps a context's methods in a table of its own and rewrites the entries as the context changes mode: the first
// call of a method, and above all multithread protection (ID3D10Multithread::SetMultithreadProtected, which another mod, an
// overlay or a video decoder may switch on at any time). Hooks placed on the functions the table held on one day see nothing
// once the table holds others (a player's log, 2026-11-10: "0 draws", "depth never captured").
// This program issues draws in each of those modes and prints how many the hooks reported.
//
//   hook_probe            the context has drawn before the hooks go in (as a game's has)
//   hook_probe --fresh    the hooks go in before the context's first draw
//   hook_probe --shaders  the game's shaders told by their content: the shader creation hook on two devices (ShaderProbe)

#include <d3d11_1.h>
#include <d3d10.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "hooks/d3d11_hooks.h"
#include "hooks/hook_manager.h"
#include "hooks/shader_hooks.h"
#include "simulation/upload_reader.h"
#include "utils/log.h"

using Microsoft::WRL::ComPtr;

namespace {
unsigned g_seen = 0; // draws the hooks reported (the callback after a draw)
int g_failed = 0;

// What the plugin's constants callback was handed (the shadow test).
struct ConstantSeen {
    int calls = 0, ordinary = 0;
    float first = 0.0f, middle = 0.0f, last = 0.0f;
} g_cs;
constexpr std::size_t kBigFloats = (2u << 20) / sizeof(float); // a 2 MB constants upload, as the game's
constexpr std::size_t kMiddle = 102400;                        // 400 KB in: a page of its own

// The shadow of the game's constant buffers (hooks::SetConstantShadow): a 2 MB dynamic constant buffer mapped, three pieces of it
// written (its start, a page 400 KB in, its end), unmapped; what the buffer itself holds afterwards, read back through a staging
// copy, must be what was written - in every mode of the context's table, shadowed or not -, and what the plugin's callback saw too.
void ShadowRound(ID3D11DeviceContext* ctx, ID3D11Buffer* big, ID3D11Buffer* staging, const char* label, int round, bool expectShadow) {
    g_cs = {};
    const rr::hooks::ShadowStats before = rr::hooks::TakeShadowStats();
    (void)before;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(big, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::printf("  %-58s map failed\n", label);
        ++g_failed;
        return;
    }
    auto* f = static_cast<float*>(m.pData);
    const float tag = 1000.0f * static_cast<float>(round + 1);
    for (std::size_t k = 0; k < 64; ++k) {
        f[k] = tag + static_cast<float>(k);
        f[kMiddle + k] = 2.0f * tag + static_cast<float>(k);
        f[kBigFloats - 64 + k] = 3.0f * tag + static_cast<float>(k);
    }
    ctx->Unmap(big, 0);
    const rr::hooks::ShadowStats sh = rr::hooks::TakeShadowStats();
    ctx->CopyResource(staging, big);
    D3D11_MAPPED_SUBRESOURCE r{};
    bool same = false;
    if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &r))) {
        const auto* g = static_cast<const float*>(r.pData);
        same = true;
        for (std::size_t k = 0; k < 64; ++k)
            same = same && g[k] == tag + static_cast<float>(k) && g[kMiddle + k] == 2.0f * tag + static_cast<float>(k) &&
                   g[kBigFloats - 64 + k] == 3.0f * tag + static_cast<float>(k);
        ctx->Unmap(staging, 0);
    }
    const bool seenOk = g_cs.calls == 0 || (g_cs.first == tag && g_cs.middle == 2.0f * tag && g_cs.last == 3.0f * tag + 63.0f);
    const bool shadowOk = !expectShadow || (sh.maps == 1 && g_cs.ordinary == g_cs.calls && g_cs.calls == 1);
    const bool ok = same && seenOk && shadowOk && !sh.broken;
    if (!ok) ++g_failed;
    std::printf("  %-58s buffer %s, callback %d (%d in ordinary memory) %s, shadowed maps %llu, %llu KB copied  %s\n", label, same ? "holds it" : "DIFFERS",
                g_cs.calls, g_cs.ordinary, seenOk ? "saw it" : "SAW OTHER", static_cast<unsigned long long>(sh.maps),
                static_cast<unsigned long long>(sh.bytes / 1024), ok ? "ok" : "FAIL");
}

void Issue(ID3D11DeviceContext* ctx, int n) {
    for (int i = 0; i < n; ++i) {
        ctx->PSSetShader(nullptr, nullptr, 0); // a state call before the draws, as a game makes
        ctx->Draw(3, 0);
        ctx->DrawIndexed(3, 0, 0);
        ctx->DrawIndexedInstanced(3, 1, 0, 0, 0);
    }
}

// One "frame": `n` draws of three kinds, the frame's end as the plugin sees it at Present, then the flush Present makes.
void Frame(ID3D11DeviceContext* ctx, const char* label, int n, bool expectAll) {
    g_seen = 0;
    Issue(ctx, n);
    const rr::hooks::HookTiming t = rr::hooks::TakeHookTiming(false);
    ctx->Flush();
    const unsigned issued = static_cast<unsigned>(n) * 3u;
    const bool ok = g_seen == issued && t.draws == issued;
    if (expectAll && !ok) ++g_failed;
    std::printf("  %-58s issued %4u, reported %4u, counted %4u  %s\n", label, issued, g_seen, t.draws,
                ok ? "ok" : (expectAll ? "MISSED" : "missed (this frame is allowed to: the table changed inside it)"));
}
} // namespace

// What hooks that stay on the functions found at their installation (the code before 2026-11-10) still see once multithread
// protection is on: state calls, maps of a constant buffer and draws, counted apart.
int OldHooksUnderProtection(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    Issue(ctx, 50);
    ctx->Flush();
    Issue(ctx, 2); // the table holds the usual functions, as at a game's Present
    rr::hooks::SetTableFollowing(false);
    static unsigned states = 0;
    rr::hooks::ContextCallbacks cb;
    cb.onAfterDrawArgs = [](const rr::hooks::DrawArgs&) { ++g_seen; };
    cb.onSetRenderTargets = [](UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*) { ++states; };
    rr::hooks::InstallContextHooks(ctx, cb);
    rr::hooks::SetConstantScanning(true);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 65536;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Buffer> buf;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &buf))) return 2;
    ComPtr<ID3D10Multithread> mt;
    if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&mt)))) return 2;
    auto frame = [&](const char* label) {
        g_seen = 0;
        states = 0;
        rr::hooks::TakeConstantUploadStats();
        rr::hooks::TakeHookTiming(false);
        for (int i = 0; i < 40; ++i) {
            ctx->PSSetShader(nullptr, nullptr, 0);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx->Map(buf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) ctx->Unmap(buf.Get(), 0);
            ctx->Draw(3, 0);
            ctx->DrawIndexed(3, 0, 0);
        }
        const rr::hooks::HookTiming t = rr::hooks::TakeHookTiming(false);
        const rr::hooks::ConstantUploadStats up = rr::hooks::TakeConstantUploadStats();
        ctx->Flush();
        std::printf("  %-44s of 40 each: OMSetRenderTargets seen %2u, constant maps %2llu, draws %2u of 80; hooked calls %u\n", label, states,
                    static_cast<unsigned long long>(up.discard), g_seen, t.calls);
    };
    std::printf("hooks that stay on the functions found when they went in (the old code):\n");
    frame("protection off, first frame");
    frame("protection off, second frame");
    mt->SetMultithreadProtected(TRUE);
    frame("protection ON, first frame");
    frame("protection ON, second frame");
    frame("protection ON, third frame");
    return 0;
}

// How fast the plugin's reading of a constants upload is by the kind of memory it lies in: ordinary memory, and write-combined
// memory (what a driver may hand the game for a mapped buffer: stores are batched, every ordinary load goes to the memory bus).
// A player's log of 2026-11-11 (Radeon RX 7700 XT, Ryzen 7 5700X): "the game's constants read in 5.4 to 6.6 ms" a frame, against
// 0.05 ms on the PC the plugin is developed on (RTX 5070, where that memory is ordinary).
int WriteCombinedBench() {
    constexpr std::size_t kBytes = 2u << 20; // one upload of the game's
    auto ms = [](LARGE_INTEGER a, LARGE_INTEGER b) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
    };
    std::vector<float> scratch(kBytes / sizeof(float) + 64);
    for (int kind = 0; kind < 2; ++kind) {
        void* mem = VirtualAlloc(nullptr, kBytes, MEM_COMMIT | MEM_RESERVE, kind == 0 ? PAGE_READWRITE : (PAGE_READWRITE | PAGE_WRITECOMBINE));
        if (!mem) {
            std::printf("  no memory of kind %d (%lu)\n", kind, GetLastError());
            continue;
        }
        // Filled like an upload: floats that are no projection matrix (a search reads all of it).
        auto* f = static_cast<float*>(mem);
        for (std::size_t i = 0; i < kBytes / sizeof(float); ++i) f[i] = static_cast<float>((i * 2654435761u) % 1000u) * 0.37f + 3.0f;
        double best[5] = {1e9, 1e9, 1e9, 1e9, 1e9};
        volatile float sink = 0.0f;
        for (int rep = 0; rep < 7; ++rep) {
            LARGE_INTEGER t0, t1;
            QueryPerformanceCounter(&t0);
            std::memcpy(scratch.data(), mem, kBytes);
            QueryPerformanceCounter(&t1);
            best[0] = std::min(best[0], ms(t0, t1));
            QueryPerformanceCounter(&t0);
            rr::sim::StreamCopy(scratch.data(), mem, kBytes);
            QueryPerformanceCounter(&t1);
            best[1] = std::min(best[1], ms(t0, t1));
            {
                rr::sim::UploadReader rd(mem, kBytes); // the copy and the search together, as the plugin runs them
                rr::sim::ProjectionInfo q;
                QueryPerformanceCounter(&t0);
                const long long at = rd.Find(0, rd.Count(), 16.0 / 9.0, q);
                QueryPerformanceCounter(&t1);
                sink = sink + static_cast<float>(at);
                best[2] = std::min(best[2], ms(t0, t1));
            }
            {
                rr::sim::ProjectionInfo q; // the search alone, straight on the memory (the code before 2026-11-10)
                QueryPerformanceCounter(&t0);
                const long long at = rr::sim::FindProjection(f, kBytes / sizeof(float), 16.0 / 9.0, q);
                QueryPerformanceCounter(&t1);
                sink = sink + static_cast<float>(at);
                best[3] = std::min(best[3], ms(t0, t1));
            }
            {
                rr::sim::UploadReader rd(mem, kBytes); // a matrix at a known place: 1000 of them, 64 bytes each
                QueryPerformanceCounter(&t0);
                for (std::size_t i = 0; i < 1000; ++i) sink = sink + rd.At((i * 7919u * 16u) % (kBytes / sizeof(float) - 16))[5];
                QueryPerformanceCounter(&t1);
                best[4] = std::min(best[4], ms(t0, t1));
            }
        }
        std::printf("  %-22s 2 MB: memcpy %7.3f ms, streaming copy %7.3f ms, copy + search (now) %7.3f ms, search in place (before) %8.3f ms; "
                    "1000 matrices at known places %7.3f ms\n",
                    kind == 0 ? "ordinary memory" : "write-combined memory", best[0], best[1], best[2], best[3], best[4]);
        VirtualFree(mem, 0, MEM_RELEASE);
    }
    return 0;
}

// The projection matrices of the picture's aspect in dumped constants uploads (the harness's dump_constants): where they
// stand, and runs of the same camera summed up - how the game lays a frame's constants out.
int ListConstants(int argc, char** argv) {
    for (int i = 2; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto* f = reinterpret_cast<const float*>(bytes.data());
        const std::size_t count = bytes.size() / sizeof(float);
        std::printf("%s: %zu bytes\n", argv[i], bytes.size());
        struct Run {
            double fov, nearPlane, farPlane;
            bool reversed;
            std::size_t first, last;
            int n;
        } run{};
        int runs = 0, total = 0;
        const auto flush = [&] {
            if (run.n == 0) return;
            if (runs < 60)
                std::printf("  %7zu..%7zu floats (%6.1f..%6.1f KB): %4d x  %6.2f deg near %.2f far %7.1f %s, %.1f KB apart\n", run.first, run.last,
                            run.first * 4.0 / 1024.0, run.last * 4.0 / 1024.0, run.n, run.fov, run.nearPlane, run.farPlane, run.reversed ? "rev" : "std",
                            run.n > 1 ? (run.last - run.first) * 4.0 / 1024.0 / (run.n - 1) : 0.0);
            ++runs;
            run.n = 0;
        };
        std::size_t pos = 0;
        while (pos + 16 <= count) {
            rr::sim::ProjectionInfo q;
            const long long at = rr::sim::FindProjection(f + pos, count - pos, 16.0 / 9.0, q);
            if (at < 0) break;
            const std::size_t offset = pos + static_cast<std::size_t>(at);
            pos = offset + 4;
            ++total;
            const double fov = 2.0 * std::atan(q.tanHalfFovY) * 180.0 / 3.14159265358979;
            const bool same = run.n > 0 && std::fabs(fov - run.fov) < 0.02 && std::fabs(q.nearPlane - run.nearPlane) < 1e-3 && q.reversedZ == run.reversed &&
                              std::fabs(q.farPlane - run.farPlane) < 0.01 * std::max(1.0, run.farPlane);
            if (!same) {
                flush();
                run = {fov, q.nearPlane, q.farPlane, q.reversedZ, offset, offset, 0};
            }
            run.last = offset;
            ++run.n;
        }
        flush();
        std::printf("  %d matrices in %d runs\n", total, runs);
    }
    return 0;
}

// hook_probe --shadow: the shadow of the game's constant buffers (hooks::SetConstantShadow) on a device of its own (feature level
// 11_1: a constant buffer over 64 KB needs it - the game's are 2 MB, on a 12_1 device), with no draws (the probe's draws have no
// shaders, and a device of that level may be removed by them): what was written always reaches the buffer, shadowed or not, as
// the context's table changes with multithread protection and flushes.
int ShadowProbe() {
    const std::filesystem::path logFile = std::filesystem::temp_directory_path() / "rr_hook_probe_shadow.log";
    rr::Log::Init(logFile, rr::LogLevel::Info);
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
        std::printf("no Direct3D 11.1 device (%08lx)\n", static_cast<unsigned long>(hr));
        return 2;
    }
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 2u << 20;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = bd.ByteWidth;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> big, staging;
    const HRESULT hb = dev->CreateBuffer(&bd, nullptr, &big);
    const HRESULT hs = dev->CreateBuffer(&sd, nullptr, &staging);
    ComPtr<ID3D10Multithread> mt;
    if (FAILED(hb) || FAILED(hs) || FAILED(ctx.As(&mt))) {
        std::printf("no 2 MB constant buffer (%08lx, staging %08lx, feature level %x)\n", static_cast<unsigned long>(hb), static_cast<unsigned long>(hs),
                    static_cast<unsigned>(dev->GetFeatureLevel()));
        return 2;
    }
    // A map and an unmap before the hooks go in, as a game has made by then.
    D3D11_MAPPED_SUBRESOURCE m0{};
    if (SUCCEEDED(ctx->Map(big.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m0))) ctx->Unmap(big.Get(), 0);
    if (!rr::hooks::Initialize()) return 2;
    rr::hooks::ContextCallbacks cb;
    cb.onConstantData = [](ID3D11Buffer*, const void* data, std::size_t size) {
        if (size < (2u << 20)) return;
        ++g_cs.calls;
        if (rr::hooks::ConstantDataInOrdinaryMemory()) ++g_cs.ordinary;
        rr::sim::UploadReader rd(data, size, rr::hooks::ConstantDataInOrdinaryMemory()); // as the plugin reads it
        g_cs.first = rd.At(0)[0];
        g_cs.middle = rd.At(kMiddle)[0];
        g_cs.last = rd.At(kBigFloats - 16)[15];
    };
    rr::hooks::InstallContextHooks(ctx.Get(), cb);
    rr::hooks::TakeHookTiming(false);
    std::printf("the constants shadow (2 MB dynamic constant buffer, feature level %x):\n", static_cast<unsigned>(dev->GetFeatureLevel()));
    rr::hooks::SetConstantScanning(true);
    int round = 0;
    ShadowRound(ctx.Get(), big.Get(), staging.Get(), "shadow off: read in place", round++, false);
    rr::hooks::SetConstantShadow(true);
    for (int i = 0; i < 3; ++i) ShadowRound(ctx.Get(), big.Get(), staging.Get(), "shadow on", round++, i > 0);
    for (int pass = 0; pass < 3; ++pass) {
        mt->SetMultithreadProtected(TRUE);
        ShadowRound(ctx.Get(), big.Get(), staging.Get(), "protection switched ON (its first map)", round++, false);
        rr::hooks::TakeHookTiming(false);
        for (int i = 0; i < 3; ++i) ShadowRound(ctx.Get(), big.Get(), staging.Get(), "protection on", round++, i > 0);
        mt->SetMultithreadProtected(FALSE);
        ShadowRound(ctx.Get(), big.Get(), staging.Get(), "protection switched OFF (its first map)", round++, false);
        rr::hooks::TakeHookTiming(false);
        for (int i = 0; i < 3; ++i) ShadowRound(ctx.Get(), big.Get(), staging.Get(), "protection off", round++, i > 0);
    }
    for (int i = 0; i < 4; ++i) {
        rr::hooks::TakeHookTiming(false);
        ctx->Flush(); // (as at a frame's end)
        ShadowRound(ctx.Get(), big.Get(), staging.Get(), "after a flush", round++, true);
    }
    const bool on = rr::hooks::ConstantShadowEnabled();
    if (!on) ++g_failed;
    std::printf("  %-58s %s\n", "the shadow still on at the end", on ? "ok" : "OFF (an Unmap was not seen)");
    rr::hooks::SetConstantShadow(false);
    rr::hooks::SetConstantScanning(false);
    rr::hooks::DisableAll();
    rr::hooks::RemoveAll();
    rr::Log::Shutdown();
    {
        std::ifstream in(logFile);
        for (std::string line; std::getline(in, line);)
            if (line.find("shadow") != std::string::npos || line.find("other functions") != std::string::npos)
                std::printf("  log: %s\n", line.size() > 40 ? line.c_str() + 40 : line.c_str());
    }
    std::printf("%s\n", g_failed ? "FAIL: the constants shadow lost what was written, or turned itself off" : "PASS");
    return g_failed ? 1 : 0;
}

// A pixel shader compiled here (d3dcompiler_47.dll, a part of Windows, loaded by name: the probe links no compiler).
std::vector<unsigned char> CompilePs(const char* source) {
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    static const CompileFn compile = [] {
        HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
        return m ? reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile")) : nullptr;
    }();
    std::vector<unsigned char> bytes;
    ComPtr<ID3DBlob> code, errors;
    if (!compile || FAILED(compile(source, std::strlen(source), "probe", nullptr, nullptr, "main", "ps_5_0", 0, 0, &code, &errors)) || !code) return bytes;
    const auto* p = static_cast<const unsigned char*>(code->GetBufferPointer());
    bytes.assign(p, p + code->GetBufferSize());
    return bytes;
}

void Expect(bool ok, const char* what, const std::string& detail = {}) {
    if (!ok) ++g_failed;
    std::printf("  %-78s %s%s%s\n", what, ok ? "ok" : "FAILED", detail.empty() ? "" : "  ", detail.c_str());
}

// hook_probe --shaders: the game's shaders told by their content (hooks/shader_hooks.h) on devices of this program.
// A shader made before the hook has no identity; after it every pixel shader object is known by the digest of its DXBC container
// and by its device - the same digest for the same bytes on a second device (the one a layer presents through) -; one learnt is
// known at its next creation on any device, is kept in the store's file, and is what the context hooks see bound at a draw.
// Direct3D's own debug layer, when Windows has it, stands for a proxy that wraps the device: what holds through it is printed.
int ShaderProbe() {
    namespace hk = rr::hooks;
    namespace sim = rr::sim;
    const std::filesystem::path logFile = std::filesystem::temp_directory_path() / "rr_hook_probe_shaders.log";
    const std::filesystem::path store = std::filesystem::temp_directory_path() / "rr_hook_probe_shaders.txt";
    std::error_code ec;
    std::filesystem::remove(store, ec);
    rr::Log::Init(logFile, rr::LogLevel::Info);
    const std::vector<unsigned char> red = CompilePs("float4 main() : SV_Target { return float4(1, 0, 0, 1); }");
    const std::vector<unsigned char> green = CompilePs("float4 main() : SV_Target { return float4(0, 1, 0, 1); }");
    if (red.empty() || green.empty()) {
        std::printf("no shader compiler (d3dcompiler_47.dll)\n");
        return 2;
    }
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    ComPtr<ID3D11Device> devA, devB;
    ComPtr<ID3D11DeviceContext> ctxA, ctxB;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &devA, nullptr, &ctxA);
    const bool hardware = SUCCEEDED(hr);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &devA, nullptr, &ctxA);
    if (FAILED(hr) || FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &devB, nullptr, &ctxB))) {
        std::printf("no two Direct3D 11 devices (%08lx)\n", static_cast<unsigned long>(hr));
        return 2;
    }
    std::printf("the game's shaders told by their content (device A: %s, device B: software):\n", hardware ? "hardware" : "software");
    sim::ShaderDigest redDigest, greenDigest;
    const bool digests = sim::DxbcDigest(red.data(), red.size(), redDigest) && sim::DxbcDigest(green.data(), green.size(), greenDigest);
    Expect(digests && !(redDigest == greenDigest), "two compiled shaders carry two digests", sim::DigestText(redDigest) + " / " + sim::DigestText(greenDigest));

    ComPtr<ID3D11PixelShader> early;
    devA->CreatePixelShader(red.data(), red.size(), nullptr, &early); // (before the hook, as a game's shaders made before the plugin loads)
    if (!hk::Initialize()) return 2;
    hk::SetGameShaderStore(store.wstring(), "hook_probe 1.0");
    Expect(hk::InstallShaderHooks(), "the hook goes in (ID3D11Device::CreatePixelShader of the system's Direct3D)");
    hk::ShaderIdentity id;
    Expect(early && !hk::ShaderIdentityOf(early.Get(), id) && hk::GameShaderKind(early.Get()) == sim::GameShader::Unknown,
           "a shader made before the hook has no identity");

    ComPtr<ID3D11PixelShader> redA, redB, greenA;
    devA->CreatePixelShader(red.data(), red.size(), nullptr, &redA);
    devB->CreatePixelShader(red.data(), red.size(), nullptr, &redB);
    devA->CreatePixelShader(green.data(), green.size(), nullptr, &greenA);
    hk::ShaderIdentity ia, ib, ig;
    const bool gotA = redA && hk::ShaderIdentityOf(redA.Get(), ia), gotB = redB && hk::ShaderIdentityOf(redB.Get(), ib),
               gotG = greenA && hk::ShaderIdentityOf(greenA.Get(), ig);
    Expect(gotA && ia.digest == redDigest && ia.device == devA.Get(), "made after the hook on device A: known by its digest and by that device");
    Expect(gotB && ib.digest == redDigest && ib.device == devB.Get(), "the same bytes on device B: the same digest, the other device");
    Expect(gotG && ig.digest == greenDigest, "another shader: another digest");
    {
        // What a game may also do: only validate (no object asked for), and hand bytes that are no shader.
        const HRESULT validated = devA->CreatePixelShader(red.data(), red.size(), nullptr, nullptr);
        ComPtr<ID3D11PixelShader> bad;
        const unsigned char junk[64] = {'n', 'o', 't', ' ', 'a', ' ', 's', 'h', 'a', 'd', 'e', 'r'};
        const HRESULT refused = devA->CreatePixelShader(junk, sizeof(junk), nullptr, &bad);
        Expect(validated == S_FALSE && FAILED(refused) && !bad && !hk::ShaderIdentityOf(nullptr, id), "a validation-only call and bytes that are no shader pass through",
               std::format("{:#x} / {:#x}", static_cast<unsigned>(validated), static_cast<unsigned>(refused)));
    }

    // Learnt where the frame's structure shows it (here: said so), then known by content.
    hk::NoteRaindropDraw(redA.Get());
    Expect(hk::GameShaderKind(redA.Get()) == sim::GameShader::Unknown, "not known before it is learnt");
    hk::LearnGameShader(redA.Get(), sim::GameShader::Raindrops);
    Expect(hk::GameShaderKind(redA.Get()) == sim::GameShader::Raindrops && hk::GameShaderKind(redB.Get()) == sim::GameShader::Raindrops &&
               hk::GameShaderKind(greenA.Get()) == sim::GameShader::Unknown,
           "learnt once: the object, and the same shader's object on the other device; the other shader not");
    ComPtr<ID3D11PixelShader> redAgain;
    devB->CreatePixelShader(red.data(), red.size(), nullptr, &redAgain);
    Expect(redAgain && hk::GameShaderKind(redAgain.Get()) == sim::GameShader::Raindrops, "an object of it made later is known as it is made");
    Expect(hk::IsRaindropObject(redA.Get()) && hk::IsRaindropObject(redB.Get()) && hk::IsRaindropObject(redAgain.Get()) && !hk::IsRaindropObject(greenA.Get()) &&
               !hk::IsRaindropObject(early.Get()) && !hk::IsRaindropObject(nullptr),
           "the hooks' quick check knows those objects, not the other shader's nor the one made before the hook");
    hk::NoteRaindropDraw(redAgain.Get());
    hk::NoteRaindropDraw(early.Get());
    {
        std::ifstream in(store, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        sim::GameShaderTable next; // (what the next session reads)
        const int taken = next.Load(text);
        Expect(taken == 1 && next.Kind(redDigest) == sim::GameShader::Raindrops && text.find("hook_probe 1.0") != std::string::npos,
               "kept in the store's file and read back by another table", std::format("{} entry", taken));
    }

    // Many threads making shaders at once (a game's loader threads), while another asks.
    {
        std::atomic<int> made{0}, known{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t)
            threads.emplace_back([&, t] {
                for (int i = 0; i < 150; ++i) {
                    ComPtr<ID3D11PixelShader> ps;
                    const auto& bytes = (i + t) % 2 ? red : green;
                    if (FAILED((t % 2 ? devA : devB)->CreatePixelShader(bytes.data(), bytes.size(), nullptr, &ps)) || !ps) continue;
                    ++made;
                    hk::ShaderIdentity mine;
                    if (hk::ShaderIdentityOf(ps.Get(), mine) && mine.digest == ((i + t) % 2 ? redDigest : greenDigest)) ++known;
                }
            });
        for (int i = 0; i < 2000; ++i) (void)hk::GameShaderKind(redA.Get());
        for (auto& th : threads) th.join();
        Expect(made.load() == 600 && known.load() == 600, "600 shaders made on four threads, each known by its own digest",
               std::format("{} made, {} known", made.load(), known.load()));
    }

    // The chain the plugin uses: the pixel shader the context hooks see bound is the object the creation hook recorded.
    hk::ContextCallbacks cb;
    hk::InstallContextHooks(ctxA.Get(), cb);
    ctxA->PSSetShader(greenA.Get(), nullptr, 0);
    ctxA->PSSetShader(redA.Get(), nullptr, 0);
    Expect(hk::CurrentGameState().pixelShader == redA.Get() && hk::GameShaderKind(hk::CurrentGameState().pixelShader) == sim::GameShader::Raindrops,
           "the shader bound on the followed context is told by its content");
    ctxA->PSSetShader(nullptr, nullptr, 0);

    // Two devices, as with a layer that presents the game's frames through a device of its own: the plugin follows the context
    // of the device that presents (B) while the game draws on A. The game's raindrop shader bound on A's immediate context
    // tells where the game draws - at its first bind, without counting draws.
    {
        Expect(hk::GameShaderContext() == nullptr, "one device: no other context is told as the game's");
        hk::FollowContext(ctxB.Get());
        ComPtr<ID3D11DeviceContext> deferredA;
        devA->CreateDeferredContext(0, &deferredA);
        if (deferredA) deferredA->PSSetShader(redA.Get(), nullptr, 0);
        Expect(hk::GameShaderContext() == nullptr, "two devices: the shader on a deferred context tells nothing");
        ctxA->PSSetShader(greenA.Get(), nullptr, 0);
        Expect(hk::GameShaderContext() == nullptr, "two devices: another shader on the other device's context tells nothing");
        {
            hk::PluginD3DScope own;
            ctxA->PSSetShader(redA.Get(), nullptr, 0);
        }
        Expect(hk::GameShaderContext() == nullptr, "two devices: the plugin's own calls tell nothing");
        ctxA->PSSetShader(redA.Get(), nullptr, 0);
        std::uint64_t binds = 0;
        const void* told = hk::GameShaderContext(&binds);
        Expect(told == ctxA.Get() && binds == 1, "two devices: the game's raindrop shader bound on the other device's immediate context tells it",
               std::format("{} bind(s)", binds));
        ctxA->PSSetShader(nullptr, nullptr, 0);
        hk::FollowContext(ctxA.Get());
        Expect(hk::GameShaderContext() == nullptr, "followed from then on: nothing left to tell");
    }

    // A device behind a wrapper: Direct3D's debug layer (an optional part of Windows). Information only, not counted: the plugin
    // never holds a program's own pointers (it takes the device from the swap chain inside DXGI's Present), and what matters is
    // printed - whether the object the hooks see is the one the creation hook recorded.
    {
        ComPtr<ID3D11Device> devD;
        ComPtr<ID3D11DeviceContext> ctxD;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_DEBUG, levels, 1, D3D11_SDK_VERSION, &devD, nullptr, &ctxD))) {
            std::printf("  %-78s %s\n", "a wrapped device (Direct3D's debug layer)", "not installed on this PC: skipped");
        } else {
            ComPtr<ID3D11PixelShader> redD;
            devD->CreatePixelShader(red.data(), red.size(), nullptr, &redD);
            hk::ShaderIdentity idD;
            const bool got = redD && hk::ShaderIdentityOf(redD.Get(), idD);
            std::printf("  %-78s %s\n", "a wrapped device (Direct3D's debug layer): the program's shader object",
                        got ? (idD.device == devD.Get() ? "is the one recorded, on the program's device pointer" : "is the one recorded, on ANOTHER device pointer")
                            : "is NOT the one recorded");
            const bool followed = hk::FollowContext(ctxD.Get());
            ctxD->PSSetShader(redD.Get(), nullptr, 0);
            const ID3D11PixelShader* seen = hk::CurrentGameState().pixelShader;
            const bool told = followed && seen && hk::GameShaderKind(seen) == sim::GameShader::Raindrops;
            std::printf("  %-78s %s (%s)\n", "through the wrapper, the shader the context hooks see bound",
                        told ? "is told by its content" : (seen ? "is NOT told by its content" : "is not seen at all"),
                        !followed ? "the wrapped context could not be followed" : (seen == redD.Get() ? "the program's own pointer" : "another pointer than the program's"));
            ctxD->PSSetShader(nullptr, nullptr, 0);
        }
    }

    std::printf("  report: %s\n", hk::ShaderReport().c_str());
    hk::DisableAll();
    hk::RemoveAll();
    rr::Log::Shutdown();
    {
        std::ifstream in(logFile);
        for (std::string line; std::getline(in, line);)
            if (line.find("shader") != std::string::npos || line.find("Shader") != std::string::npos)
                std::printf("  log: %s\n", line.size() > 40 ? line.c_str() + 40 : line.c_str());
    }
    std::filesystem::remove(store, ec);
    std::printf("%s\n", g_failed ? "FAIL: a shader was not told by its content where it must be" : "PASS");
    return g_failed ? 1 : 0;
}

int main(int argc, char** argv) {
    if (argc > 2 && std::strcmp(argv[1], "--constants") == 0) return ListConstants(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "--shadow") == 0) return ShadowProbe();
    if (argc > 1 && std::strcmp(argv[1], "--shaders") == 0) return ShaderProbe();
    if (argc > 1 && std::strcmp(argv[1], "--wc-bench") == 0) return WriteCombinedBench();
    const bool fresh = argc > 1 && std::strcmp(argv[1], "--fresh") == 0;
    // The hooks' own log lines go to a file and are shown at the end (the functions hooked, and when).
    const std::filesystem::path logFile = std::filesystem::temp_directory_path() / "rr_hook_probe.log";
    rr::Log::Init(logFile, rr::LogLevel::Info);

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
        std::printf("no Direct3D 11 device (%08lx)\n", static_cast<unsigned long>(hr));
        return 2;
    }
    if (argc > 1 && std::strcmp(argv[1], "--old-protected") == 0) {
        if (!rr::hooks::Initialize()) return 2;
        const int r = OldHooksUnderProtection(dev.Get(), ctx.Get());
        rr::hooks::DisableAll();
        rr::hooks::RemoveAll();
        return r;
    }
    if (!fresh) {
        Issue(ctx.Get(), 50);
        ctx->Flush();
    }
    if (!rr::hooks::Initialize()) return 2;
    rr::hooks::ContextCallbacks cb;
    cb.onAfterDrawArgs = [](const rr::hooks::DrawArgs&) { ++g_seen; };
    std::printf("hooks on a context that %s:\n", fresh ? "has not drawn yet" : "has drawn before");
    rr::hooks::InstallContextHooks(ctx.Get(), cb);
    rr::hooks::TakeHookTiming(false);

    // The first frame finds the functions the table shows after its first draw: the draws before the next state call are lost.
    Frame(ctx.Get(), "as hooked (a frame's functions are found in it)", 40, false);
    Frame(ctx.Get(), "the next frame", 40, true);

    ComPtr<ID3D10Multithread> mt;
    if (FAILED(ctx.As(&mt))) {
        std::printf("no ID3D10Multithread on the context\n");
        return 2;
    }
    mt->SetMultithreadProtected(TRUE);
    Frame(ctx.Get(), "multithread protection switched ON: its first frame", 40, false);
    Frame(ctx.Get(), "protection on, second frame", 40, true);
    Frame(ctx.Get(), "protection on, third frame", 40, true);
    mt->SetMultithreadProtected(FALSE);
    Frame(ctx.Get(), "protection switched OFF again: its first frame", 40, false);
    Frame(ctx.Get(), "protection off, second frame", 40, true);
    for (int i = 0; i < 3; ++i) {
        mt->SetMultithreadProtected(TRUE);
        Frame(ctx.Get(), "ON again: first frame", 20, false);
        Frame(ctx.Get(), "ON again: second frame", 20, true);
        mt->SetMultithreadProtected(FALSE);
        Frame(ctx.Get(), "OFF again: first frame", 20, false);
        Frame(ctx.Get(), "OFF again: second frame", 20, true);
    }

    // The plugin's own calls are never the game's.
    {
        rr::hooks::PluginD3DScope own;
        g_seen = 0;
        Issue(ctx.Get(), 10);
        const rr::hooks::HookTiming t = rr::hooks::TakeHookTiming(false);
        const bool ok = g_seen == 0 && t.draws == 0;
        if (!ok) ++g_failed;
        std::printf("  %-58s issued %4u, reported %4u, counted %4u  %s\n", "the plugin's own draws (never reported)", 30u, g_seen, t.draws, ok ? "ok" : "REPORTED");
    }

    std::printf("  calls: %s\n", rr::hooks::ContextReport().c_str());
    rr::hooks::DisableAll();
    rr::hooks::RemoveAll();
    rr::Log::Shutdown();
    {
        std::ifstream in(logFile);
        int hooked = 0;
        for (std::string line; std::getline(in, line);) {
            if (line.find("Hooked Ctx") != std::string::npos) ++hooked;
            if (line.find("other functions") != std::string::npos || line.find("Context followed") != std::string::npos ||
                line.find("not hooked") != std::string::npos || line.find("shares") != std::string::npos)
                std::printf("  log: %s\n", line.size() > 40 ? line.c_str() + 40 : line.c_str());
        }
        std::printf("  %d functions hooked in all\n", hooked);
    }
    std::printf("%s\n", g_failed ? "FAIL: draws were missed in frames that must see them all" : "PASS");
    return g_failed ? 1 : 0;
}
