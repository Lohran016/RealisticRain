#pragma once
// A single 8-bit channel image out of the games' archives: the glass "mask" and "depth" textures a vehicle's interior definition
// names by their .tobj path. HashFS v2 keeps those packed (the .tobj and its .dds as one entry, GDeflate compressed), older
// archives hold the .tobj and a plain .dds. Read only, every size checked: a damaged file is a refused texture, never a crash.

#include <string>
#include <string_view>

#include "game/mod_archive.h"

namespace rr::game {

struct GameImage {
    int width = 0, height = 0;
    std::string pixels; // 8 bit, one byte a pixel, row 0 first, no padding
};

// The texture a definition names by its .tobj path, as one 8-bit channel. `why` gets the reason on failure.
bool ReadGameTexture8(ModArchive& archive, std::string_view tobjPath, GameImage& out, std::string* why = nullptr);

// (exposed for tests)
// A .dds file's pixels as one channel: 8-bit formats as they are; 16/24/32-bit ones the byte their red mask selects (byte 0
// without a red mask: luminance, alpha); DX10 R8/A8, RGBA8 (byte 0) and BGRA8 (byte 2). Block compressed formats are refused.
bool ParseDds8(std::string_view dds, GameImage& out, std::string* why);
// The path of the .dds a binary .tobj names.
bool TobjTexturePath(std::string_view tobj, std::string& ddsPath);

} // namespace rr::game
