#pragma once
// Saves a GPU texture (typically the back buffer) to a PNG with WIC. Used by the test harness to capture evidence.

#include <d3d11.h>

#include <filesystem>

namespace rr::gfx {

bool SaveTextureAsPng(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture, const std::filesystem::path& path);

} // namespace rr::gfx
