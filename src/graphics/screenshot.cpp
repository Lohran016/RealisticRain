#include "graphics/screenshot.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <cstring>
#include <vector>

#include "utils/log.h"

using Microsoft::WRL::ComPtr;

namespace rr::gfx {
namespace {

// Converts one row of a supported back-buffer format to BGRA8 (alpha forced opaque).
bool ConvertRow(DXGI_FORMAT f, const std::uint8_t* src, std::uint8_t* dst, UINT width) {
    switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
        for (UINT x = 0; x < width; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 0];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 2];
            dst[x * 4 + 3] = 255;
        }
        return true;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        for (UINT x = 0; x < width; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = 255;
        }
        return true;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        for (UINT x = 0; x < width; ++x) {
            std::uint32_t v;
            std::memcpy(&v, src + x * 4, 4);
            dst[x * 4 + 2] = static_cast<std::uint8_t>((v & 0x3FF) >> 2);
            dst[x * 4 + 1] = static_cast<std::uint8_t>(((v >> 10) & 0x3FF) >> 2);
            dst[x * 4 + 0] = static_cast<std::uint8_t>(((v >> 20) & 0x3FF) >> 2);
            dst[x * 4 + 3] = 255;
        }
        return true;
    default:
        return false;
    }
}

} // namespace

bool SaveTextureAsPng(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const std::filesystem::path& path) {
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    if (d.SampleDesc.Count != 1) {
        LogWarn("Screenshot: multisampled textures are not supported");
        return false;
    }
    D3D11_TEXTURE2D_DESC sd = d;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(dev->CreateTexture2D(&sd, nullptr, &staging))) return false;
    ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, tex, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    std::vector<std::uint8_t> pixels(static_cast<size_t>(d.Width) * d.Height * 4);
    bool converted = true;
    for (UINT y = 0; y < d.Height && converted; ++y)
        converted = ConvertRow(d.Format, static_cast<const std::uint8_t*>(map.pData) + static_cast<size_t>(y) * map.RowPitch,
                               pixels.data() + static_cast<size_t>(y) * d.Width * 4, d.Width);
    ctx->Unmap(staging.Get(), 0);
    if (!converted) {
        LogWarn("Screenshot: unsupported format {}", static_cast<int>(d.Format));
        return false;
    }

    const HRESULT coinit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(d.Width, d.Height))) {
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
            ok = SUCCEEDED(frame->SetPixelFormat(&fmt)) && fmt == GUID_WICPixelFormat32bppBGRA &&
                 SUCCEEDED(frame->WritePixels(d.Height, d.Width * 4, static_cast<UINT>(pixels.size()), pixels.data())) &&
                 SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        }
    }
    if (coinit == S_OK || coinit == S_FALSE) CoUninitialize();
    if (!ok) LogWarn("Screenshot: writing {} failed", path.string());
    return ok;
}

} // namespace rr::gfx
