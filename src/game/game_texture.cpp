#include "game/game_texture.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace rr::game {
namespace {

constexpr std::size_t kMaxTobj = 64u << 10;
constexpr std::size_t kMaxDds = 16u << 20;
constexpr int kMaxSide = 4096;

std::uint32_t U32(std::string_view s, std::size_t at) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(s.data()) + at;
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

bool EndsWithDds(std::string_view s) {
    if (s.size() < 4) return false;
    const std::string_view tail = s.substr(s.size() - 4);
    return tail[0] == '.' && (tail[1] | 0x20) == 'd' && (tail[2] | 0x20) == 'd' && (tail[3] | 0x20) == 's';
}

bool PathChar(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u > 0x20 && u < 0x7F;
}

bool Fail(std::string* why, const std::string& text) {
    if (why) *why = text;
    return false;
}

// The .dds path in a .tobj's fixed layout: a length at byte 40, four more bytes, the characters from byte 48.
bool PathFromLayout(std::string_view tobj, std::string& path) {
    if (tobj.size() < 48) return false;
    const std::uint32_t len = U32(tobj, 40);
    if (len < 4 || len > 1024 || len > tobj.size() - 48) return false;
    const std::string_view text = tobj.substr(48, len);
    if (!EndsWithDds(text)) return false;
    for (const char c : text)
        if (!PathChar(c)) return false;
    path.assign(text);
    return true;
}

// Any path-looking run of bytes that ends in ".dds" (the last one).
bool PathFromScan(std::string_view tobj, std::string& path) {
    for (std::size_t end = tobj.size(); end >= 4; --end) {
        if (!EndsWithDds(tobj.substr(0, end))) continue;
        std::size_t begin = end - 4;
        while (begin > 0 && PathChar(tobj[begin - 1])) --begin;
        if (end - begin <= 4) continue;
        path.assign(tobj.substr(begin, end - begin));
        return true;
    }
    return false;
}

std::string SwapExtension(std::string_view path, std::string_view ext) {
    const std::size_t slash = path.find_last_of('/');
    const std::size_t dot = path.find_last_of('.');
    std::string out(path);
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) out.resize(dot);
    out.append(ext);
    return out;
}

} // namespace

bool TobjTexturePath(std::string_view tobj, std::string& ddsPath) {
    return PathFromLayout(tobj, ddsPath) || PathFromScan(tobj, ddsPath);
}

bool ParseDds8(std::string_view dds, GameImage& out, std::string* why) {
    if (dds.size() < 128 || std::memcmp(dds.data(), "DDS ", 4) != 0) return Fail(why, "not a DDS file");
    if (U32(dds, 4) != 124) return Fail(why, "DDS header size is not 124");
    const std::uint32_t height = U32(dds, 12), width = U32(dds, 16);
    if (width < 1 || height < 1 || width > kMaxSide || height > kMaxSide) return Fail(why, "DDS size " + std::to_string(width) + "x" + std::to_string(height));
    const std::uint32_t pfFlags = U32(dds, 80), fourCC = U32(dds, 84), bits = U32(dds, 88), rMask = U32(dds, 92);
    std::size_t dataAt = 128;
    std::size_t bytesPerPixel = 0, pick = 0;
    if (fourCC == 0x30315844u) { // "DX10"
        if (dds.size() < 148) return Fail(why, "DDS DX10 header cut off");
        const std::uint32_t format = U32(dds, 128);
        dataAt = 148;
        switch (format) {
        case 61: case 65: bytesPerPixel = 1; pick = 0; break;
        case 28: case 29: bytesPerPixel = 4; pick = 0; break;
        case 87: case 91: bytesPerPixel = 4; pick = 2; break;
        default: return Fail(why, "DXGI format " + std::to_string(format) + " is not read");
        }
    } else {
        if ((pfFlags & 0x4u) != 0 || fourCC != 0) return Fail(why, "block compressed or FourCC DDS (" + std::to_string(fourCC) + ")");
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return Fail(why, "DDS with " + std::to_string(bits) + " bits a pixel");
        bytesPerPixel = bits / 8;
        if (rMask != 0 && bytesPerPixel > 1) {
            std::size_t low = 0;
            while (low < 32 && ((rMask >> low) & 1u) == 0) ++low;
            pick = std::min<std::size_t>(low / 8, bytesPerPixel - 1);
        }
    }
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    if (dds.size() - dataAt < pixels * bytesPerPixel) return Fail(why, "DDS pixel data cut off");
    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.pixels.resize(pixels);
    const char* src = dds.data() + dataAt;
    if (bytesPerPixel == 1) std::memcpy(out.pixels.data(), src, pixels);
    else
        for (std::size_t k = 0; k < pixels; ++k) out.pixels[k] = src[k * bytesPerPixel + pick];
    return true;
}

bool ReadGameTexture8(ModArchive& archive, std::string_view tobjPath, GameImage& out, std::string* why) {
    std::string packedWhy;
    ArchiveImage image;
    if (archive.ReadImage(tobjPath, image, &packedWhy)) {
        if (image.format != 61 && image.format != 65) return Fail(why, "packed texture format " + std::to_string(image.format));
        if (image.width < 1 || image.height < 1 || image.pixels.size() != static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height))
            return Fail(why, "packed texture of a wrong size");
        out.width = image.width;
        out.height = image.height;
        out.pixels = std::move(image.pixels);
        return true;
    }
    const ReadResult tobj = archive.Read(tobjPath, kMaxTobj);
    if (!tobj.ok()) {
        std::string text = std::string(tobjPath) + ": ";
        if (tobj.status == ReadStatus::Missing) text += "not in the archive";
        else text += std::string(ReadStatusName(tobj.status)) + " " + tobj.why;
        if (!packedWhy.empty() && packedWhy != "not in the archive") text += " (packed: " + packedWhy + ")";
        return Fail(why, text);
    }
    std::vector<std::string> candidates;
    std::string named;
    if (TobjTexturePath(tobj.data, named)) candidates.push_back(named);
    candidates.push_back(SwapExtension(tobjPath, ".dds"));
    std::string last = "no .dds named";
    for (const std::string& c : candidates) {
        const ReadResult dds = archive.Read(c, kMaxDds);
        if (!dds.ok()) {
            last = c + ": " + ReadStatusName(dds.status) + (dds.why.empty() ? "" : " " + dds.why);
            continue;
        }
        GameImage parsed;
        if (!ParseDds8(dds.data, parsed, &last)) {
            last = c + ": " + last;
            continue;
        }
        out = std::move(parsed);
        return true;
    }
    return Fail(why, last);
}

} // namespace rr::game
