#include "test_framework.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "game/city_hash.h"
#include "game/game_texture.h"
#include "game/hashfs_archive.h"
#include "game/inflate.h"
#include "gdeflate_encoder.h"
#include "mod_archive_builders.h"

using namespace rr::game;

namespace {

ByteSource Source(std::string bytes) { return MemorySource(std::make_shared<const std::string>(std::move(bytes))); }

// A DDS file: 128 header bytes (and 20 of a DX10 header when `dxgi` is set).
std::string MakeDds(std::uint32_t w, std::uint32_t h, std::uint32_t pfFlags, std::uint32_t fourCC, std::uint32_t bits, std::uint32_t rMask,
                    const std::string& data, std::uint32_t dxgi = 0) {
    std::string d = "DDS ";
    rrtest::PutLe(d, 124, 4);
    rrtest::PutLe(d, 0x1007, 4);
    rrtest::PutLe(d, h, 4);
    rrtest::PutLe(d, w, 4);
    d.resize(76, '\0');
    rrtest::PutLe(d, 32, 4);
    rrtest::PutLe(d, pfFlags, 4);
    rrtest::PutLe(d, dxgi ? 0x30315844u : fourCC, 4);
    rrtest::PutLe(d, bits, 4);
    rrtest::PutLe(d, rMask, 4);
    d.resize(128, '\0');
    if (dxgi) {
        rrtest::PutLe(d, dxgi, 4);
        d.resize(148, '\0');
    }
    return d + data;
}

std::string Ramp(std::size_t n, int mul = 1) {
    std::string s;
    for (std::size_t i = 0; i < n; ++i) s.push_back(static_cast<char>((i * static_cast<std::size_t>(mul) + 3) & 0xFF));
    return s;
}

// A .tobj with the layout of the game's: a length at byte 40, four more bytes, the .dds path from byte 48.
std::string MakeTobj(const std::string& path) {
    std::string t(40, '\x11');
    rrtest::PutLe(t, path.size(), 4);
    rrtest::PutLe(t, 0, 4);
    t += path;
    t.append(8, '\0');
    return t;
}

struct PackedItem {
    std::string path;
    int width, height;
    unsigned format, pitchLog;
    std::string data; // what the mip tail inflates to
    unsigned compression;
    unsigned cube = 0;
};

// A HashFS v2 archive of packed textures: each entry an image record, a sample record and a mip tail record, no plain file.
std::string BuildPackedArchive(const std::vector<PackedItem>& items, const std::map<std::string, std::string>& plain = {}) {
    std::string out(0x38, '\0'), entries, meta, payloads;
    auto align = [&] {
        while ((0x38 + payloads.size()) % 16) payloads.push_back('\0');
    };
    std::size_t count = 0;
    for (const PackedItem& it : items) {
        align();
        const std::size_t offset = 0x38 + payloads.size();
        std::string body;
        if (it.compression == 0) body = it.data;
        else if (it.compression == 1) body = rrtest::ZlibLiterals(it.data);
        else body = rrtest::EncodeTileStream(it.data);
        payloads += body;
        const std::size_t w = meta.size() / 4;
        rrtest::PutLe(entries, rr::game::CityHash64(it.path), 8);
        rrtest::PutLe(entries, w, 4);
        rrtest::PutLe(entries, 3, 2);
        rrtest::PutLe(entries, 0, 2);
        rrtest::PutLe(meta, (w + 3) | (1u << 24), 4);
        rrtest::PutLe(meta, (w + 5) | (2u << 24), 4);
        rrtest::PutLe(meta, (w + 6) | (132u << 24), 4);
        rrtest::PutLe(meta, static_cast<std::uint64_t>(it.width - 1) | (static_cast<std::uint64_t>(it.height - 1) << 16), 4);
        rrtest::PutLe(meta, 0u | (it.format << 4) | (it.cube << 12) | (it.pitchLog << 20) | (it.pitchLog << 24), 4);
        rrtest::PutLe(meta, 0xABCD, 4);
        rrtest::PutLe(meta, (body.size() & 0x0FFFFFFFu) | (it.compression << 28), 4);
        rrtest::PutLe(meta, it.data.size(), 4);
        rrtest::PutLe(meta, 0, 4);
        rrtest::PutLe(meta, offset / 16, 4);
        ++count;
    }
    for (const auto& [path, data] : plain) {
        align();
        const std::size_t offset = 0x38 + payloads.size();
        payloads += data;
        const std::size_t w = meta.size() / 4;
        rrtest::PutLe(entries, rr::game::CityHash64(path), 8);
        rrtest::PutLe(entries, w, 4);
        rrtest::PutLe(entries, 1, 2);
        rrtest::PutLe(entries, 0, 2);
        rrtest::PutLe(meta, (w + 1) | (128u << 24), 4);
        rrtest::PutLe(meta, data.size(), 4);
        rrtest::PutLe(meta, data.size(), 4);
        rrtest::PutLe(meta, 0, 4);
        rrtest::PutLe(meta, offset / 16, 4);
        ++count;
    }
    const std::string entryTable = rrtest::ZlibLiterals(entries), metaTable = rrtest::ZlibLiterals(meta);
    out += payloads;
    const std::size_t entryAt = out.size();
    out += entryTable;
    const std::size_t metaAt = out.size();
    out += metaTable;
    std::string h = "SCS#";
    rrtest::PutLe(h, 2, 2);
    rrtest::PutLe(h, 0, 2);
    h += "CITY";
    rrtest::PutLe(h, count, 4);
    rrtest::PutLe(h, entryTable.size(), 4);
    rrtest::PutLe(h, meta.size() / 4, 4);
    rrtest::PutLe(h, metaTable.size(), 4);
    rrtest::PutLe(h, entryAt, 8);
    rrtest::PutLe(h, metaAt, 8);
    out.replace(0, h.size(), h);
    return out;
}

// The rows of an image laid out with a row stride, the last one not padded.
std::string Strided(const std::string& tight, int width, int height, int stride) {
    std::string s;
    for (int y = 0; y < height; ++y) {
        s.append(tight, static_cast<std::size_t>(y * width), static_cast<std::size_t>(width));
        if (y + 1 < height) s.append(static_cast<std::size_t>(stride - width), '\x7E');
    }
    return s;
}

} // namespace

RR_TEST(GameTextureDdsFormats) {
    GameImage img;
    std::string why;
    // 8-bit luminance
    const std::string px = Ramp(8);
    RR_CHECK(ParseDds8(MakeDds(4, 2, 0x20000, 0, 8, 0xFF, px), img, &why));
    RR_CHECK_EQ(img.width, 4);
    RR_CHECK_EQ(img.height, 2);
    RR_CHECK_EQ(img.pixels, px);
    // 8-bit alpha only: no red mask
    RR_CHECK(ParseDds8(MakeDds(4, 2, 0x2, 0, 8, 0, px), img, &why));
    RR_CHECK_EQ(img.pixels, px);
    // 32 bit BGRA with its red mask at byte 2, and RGBA with it at byte 0
    std::string bgra, expect;
    for (int i = 0; i < 6; ++i) {
        bgra += std::string{static_cast<char>(i), static_cast<char>(10 + i), static_cast<char>(100 + i), static_cast<char>(200)};
        expect.push_back(static_cast<char>(100 + i));
    }
    RR_CHECK(ParseDds8(MakeDds(3, 2, 0x41, 0, 32, 0x00FF0000, bgra), img, &why));
    RR_CHECK_EQ(img.pixels, expect);
    expect.clear();
    for (int i = 0; i < 6; ++i) expect.push_back(static_cast<char>(i));
    RR_CHECK(ParseDds8(MakeDds(3, 2, 0x41, 0, 32, 0x000000FF, bgra), img, &why));
    RR_CHECK_EQ(img.pixels, expect);
    // 32 bits without a red mask: byte 0; 16 bit luminance-alpha: byte 0; 24 bit: the red mask's byte
    RR_CHECK(ParseDds8(MakeDds(3, 2, 0x1, 0, 32, 0, bgra), img, &why));
    RR_CHECK_EQ(img.pixels, expect);
    const std::string la = Ramp(12);
    RR_CHECK(ParseDds8(MakeDds(3, 2, 0x20001, 0, 16, 0x00FF, la), img, &why));
    RR_CHECK_EQ(img.pixels.size(), std::size_t(6));
    RR_CHECK_EQ(img.pixels[1], la[2]);
    const std::string rgb = Ramp(18);
    RR_CHECK(ParseDds8(MakeDds(3, 2, 0x40, 0, 24, 0xFF0000, rgb), img, &why));
    RR_CHECK_EQ(img.pixels[2], rgb[8]);
    // DX10: R8, A8, RGBA8 (byte 0), BGRA8 (byte 2)
    RR_CHECK(ParseDds8(MakeDds(4, 2, 0, 0, 0, 0, px, 61), img, &why));
    RR_CHECK_EQ(img.pixels, px);
    RR_CHECK(ParseDds8(MakeDds(4, 2, 0, 0, 0, 0, px, 65), img, &why));
    RR_CHECK_EQ(img.pixels, px);
    const std::string quad = Ramp(16);
    RR_CHECK(ParseDds8(MakeDds(2, 2, 0, 0, 0, 0, quad, 28), img, &why));
    RR_CHECK_EQ(img.pixels[3], quad[12]);
    RR_CHECK(ParseDds8(MakeDds(2, 2, 0, 0, 0, 0, quad, 29), img, &why));
    RR_CHECK(ParseDds8(MakeDds(2, 2, 0, 0, 0, 0, quad, 87), img, &why));
    RR_CHECK_EQ(img.pixels[1], quad[6]);
    RR_CHECK(ParseDds8(MakeDds(2, 2, 0, 0, 0, 0, quad, 91), img, &why));
}

RR_TEST(GameTextureDdsRefusals) {
    GameImage img;
    std::string why;
    const std::string px = Ramp(16);
    RR_CHECK(!ParseDds8(MakeDds(4, 4, 0x4, 0x31545844u, 0, 0, px), img, &why)); // DXT1
    RR_CHECK(!why.empty());
    why.clear();
    RR_CHECK(!ParseDds8(MakeDds(4, 4, 0, 0, 0, 0, px, 71), img, &why)); // DX10 BC1
    RR_CHECK(why.find("71") != std::string::npos);
    RR_CHECK(!ParseDds8(MakeDds(4, 4, 0x20000, 0, 8, 0xFF, px.substr(0, 15)), img, &why)); // one pixel short
    RR_CHECK(!ParseDds8(MakeDds(4, 4, 0, 0, 0, 0, px.substr(0, 15), 61), img, &why));
    RR_CHECK(!ParseDds8(MakeDds(0, 4, 0x20000, 0, 8, 0xFF, px), img, &why));
    RR_CHECK(!ParseDds8(MakeDds(4097, 1, 0x20000, 0, 8, 0xFF, std::string(5000, 'x')), img, &why));
    RR_CHECK(!ParseDds8(MakeDds(4, 4, 0x40, 0, 12, 0xFF, px), img, &why));
    RR_CHECK(!ParseDds8("DDS ", img, &why));
    RR_CHECK(!ParseDds8(std::string(200, 'z'), img, &why));
    std::string cut = MakeDds(4, 4, 0, 0, 0, 0, "", 61);
    RR_CHECK(!ParseDds8(cut.substr(0, 140), img, &why)); // the DX10 header cut off
    // a huge size with no data behind it must not allocate
    RR_CHECK(!ParseDds8(MakeDds(4096, 4096, 0x20000, 0, 8, 0xFF, px), img, &why));
}

RR_TEST(GameTextureTobjPath) {
    std::string path;
    RR_CHECK(TobjTexturePath(MakeTobj("/vehicle/bus/x/interior/mask.dds"), path));
    RR_CHECK_EQ(path, "/vehicle/bus/x/interior/mask.dds");
    RR_CHECK(TobjTexturePath(MakeTobj("/a/B.DDS"), path));
    RR_CHECK_EQ(path, "/a/B.DDS");
    // a damaged length: found by scanning
    std::string t = MakeTobj("/vehicle/y/mask.dds");
    rrtest::PatchLe(t, 40, 9999, 4);
    RR_CHECK(TobjTexturePath(t, path));
    RR_CHECK_EQ(path, "/vehicle/y/mask.dds");
    // a different layout altogether
    std::string other(20, '\x01');
    other += "/m/z/glass.dds";
    other.append(30, '\x02');
    RR_CHECK(TobjTexturePath(other, path));
    RR_CHECK_EQ(path, "/m/z/glass.dds");
    // no path at all, and a length that names something else
    RR_CHECK(!TobjTexturePath(std::string(100, '\x01'), path));
    RR_CHECK(!TobjTexturePath("", path));
    RR_CHECK(!TobjTexturePath(MakeTobj("/a/b.txt"), path));
}

RR_TEST(GameTextureFromPlainDds) {
    // the .tobj and a plain .dds, as older archives and mods hold them
    const std::string px = Ramp(64, 3);
    const std::string dds = MakeDds(8, 8, 0x20000, 0, 8, 0xFF, px);
    std::map<std::string, std::string> files = {{"vehicle/t/mask.tobj", MakeTobj("/vehicle/t/mask.dds")}, {"vehicle/t/mask.dds", dds}};
    std::string why;
    auto arc = OpenHashFsArchive(Source(rrtest::BuildHashFsV2(files)), &why);
    RR_CHECK(arc != nullptr);
    if (!arc) return;
    GameImage img;
    RR_CHECK(ReadGameTexture8(*arc, "/vehicle/t/mask.tobj", img, &why));
    RR_CHECK_EQ(img.width, 8);
    RR_CHECK_EQ(img.pixels, px);
    // a .tobj naming nothing usable falls back to its own name with .dds
    files["vehicle/t/other.tobj"] = std::string(100, '\x05');
    files["vehicle/t/other.dds"] = dds;
    auto arc2 = OpenHashFsArchive(Source(rrtest::BuildHashFsV2(files)), &why);
    RR_CHECK(arc2 != nullptr);
    if (!arc2) return;
    GameImage img2;
    RR_CHECK(ReadGameTexture8(*arc2, "vehicle/t/other.tobj", img2, &why));
    RR_CHECK_EQ(img2.pixels, px);
    // missing, and a .tobj whose .dds is not there
    RR_CHECK(!ReadGameTexture8(*arc2, "vehicle/t/none.tobj", img2, &why));
    RR_CHECK(!why.empty());
    files.erase("vehicle/t/mask.dds");
    auto arc3 = OpenHashFsArchive(Source(rrtest::BuildHashFsV2(files)), &why);
    RR_CHECK(arc3 != nullptr);
    if (!arc3) return;
    RR_CHECK(!ReadGameTexture8(*arc3, "vehicle/t/mask.tobj", img2, &why));
}

RR_TEST(GameTexturePackedInArchive) {
    // 128x128 R8 with a row pitch of 256: 127 * 256 + 128 bytes, stored, zlib and GDeflate
    std::string tight;
    for (int i = 0; i < 128 * 128; ++i) tight.push_back(static_cast<char>((i * 7 + (i >> 7) * 13) & 0xFF));
    const std::string strided = Strided(tight, 128, 128, 256);
    RR_CHECK_EQ(strided.size(), std::size_t(127 * 256 + 128));
    // 300 wide, pitch aligned to 256: a stride of 512, three tiles
    std::string wide;
    for (int i = 0; i < 300 * 20; ++i) wide.push_back(static_cast<char>((i * 5 + (i >> 4)) & 0xFF));
    const std::string wideStrided = Strided(wide, 300, 20, 512);
    std::string small;
    for (int i = 0; i < 64 * 64; ++i) small.push_back(static_cast<char>(i & 0xFF));
    std::vector<PackedItem> items = {
        {"vehicle/p/a_mask.tobj", 128, 128, 61, 8, strided, 0},
        {"vehicle/p/b_mask.tobj", 128, 128, 65, 8, strided, 1},
        {"vehicle/p/c_mask.tobj", 128, 128, 61, 8, strided, 3},
        {"vehicle/p/d_wide.tobj", 300, 20, 61, 8, wideStrided, 3},
        {"vehicle/p/e_small.tobj", 64, 64, 61, 0, small, 3},
        {"vehicle/p/f_rgba.tobj", 128, 128, 28, 8, strided, 0},
        {"vehicle/p/g_cube.tobj", 128, 128, 61, 8, strided, 0, 1},
        {"vehicle/p/h_short.tobj", 128, 128, 61, 8, strided.substr(0, 1000), 0},
        {"vehicle/p/i_zstd.tobj", 128, 128, 61, 8, strided, 4},
    };
    std::string why;
    auto arc = OpenHashFsArchive(Source(BuildPackedArchive(items, {{"vehicle/p/plain.txt", "hello"}})), &why);
    RR_CHECK(arc != nullptr);
    if (!arc) return;
    RR_CHECK(arc->Exists("vehicle/p/plain.txt"));
    // a packed entry has no plain file
    RR_CHECK(!arc->Read("vehicle/p/a_mask.tobj", 1 << 20).ok());
    ArchiveImage packed;
    RR_CHECK(arc->ReadImage("/vehicle/p/a_mask.tobj", packed, &why));
    RR_CHECK_EQ(packed.width, 128);
    RR_CHECK_EQ(packed.format, 61u);
    RR_CHECK_EQ(packed.pixels, tight);
    for (const char* name : {"a_mask", "b_mask", "c_mask"}) {
        GameImage img;
        RR_CHECK(ReadGameTexture8(*arc, std::string("/vehicle/p/") + name + ".tobj", img, &why));
        RR_CHECK_EQ(img.width, 128);
        RR_CHECK_EQ(img.height, 128);
        RR_CHECK_EQ(img.pixels, tight);
    }
    GameImage wideImg;
    RR_CHECK(ReadGameTexture8(*arc, "vehicle/p/d_wide.tobj", wideImg, &why));
    RR_CHECK_EQ(wideImg.width, 300);
    RR_CHECK_EQ(wideImg.height, 20);
    RR_CHECK_EQ(wideImg.pixels, wide);
    GameImage smallImg;
    RR_CHECK(ReadGameTexture8(*arc, "vehicle/p/e_small.tobj", smallImg, &why)); // no padding at all
    RR_CHECK_EQ(smallImg.pixels, small);
    // refused: another format, a cube, short data, a compression the reader does not know, a missing entry, a plain file
    GameImage none;
    why.clear();
    RR_CHECK(!ReadGameTexture8(*arc, "vehicle/p/f_rgba.tobj", none, &why));
    RR_CHECK(!why.empty());
    RR_CHECK(!arc->ReadImage("vehicle/p/f_rgba.tobj", packed, &why));
    RR_CHECK_EQ(why, "format 28");
    RR_CHECK(!arc->ReadImage("vehicle/p/g_cube.tobj", packed, &why));
    RR_CHECK(!arc->ReadImage("vehicle/p/h_short.tobj", packed, &why));
    RR_CHECK(!arc->ReadImage("vehicle/p/i_zstd.tobj", packed, &why));
    RR_CHECK(!arc->ReadImage("vehicle/p/missing.tobj", packed, &why));
    RR_CHECK(!arc->ReadImage("vehicle/p/plain.txt", packed, &why));
    RR_CHECK(!ReadGameTexture8(*arc, "vehicle/p/missing.tobj", none, &why));
}

RR_TEST(GameTexturePackedDamagedArchive) {
    // a damaged GDeflate mip tail is a refused texture, never a crash
    std::string tight;
    for (int i = 0; i < 128 * 128; ++i) tight.push_back(static_cast<char>((i * 7) & 0xFF));
    const std::string strided = Strided(tight, 128, 128, 256);
    const std::string archive = BuildPackedArchive({{"vehicle/p/a_mask.tobj", 128, 128, 61, 8, strided, 3}});
    std::uint32_t s = 12345;
    int refused = 0;
    for (int round = 0; round < 60; ++round) {
        std::string bad = archive;
        // the payload sits right after the 0x38-byte header
        for (int k = 0; k < 3; ++k) {
            s = s * 1664525u + 1013904223u;
            bad[0x38 + (s >> 8) % 8000] = static_cast<char>(s >> 3);
        }
        std::string why;
        auto arc = OpenHashFsArchive(Source(bad), &why);
        RR_CHECK(arc != nullptr);
        if (!arc) continue;
        ArchiveImage img;
        if (!arc->ReadImage("vehicle/p/a_mask.tobj", img, &why)) ++refused;
        else RR_CHECK_EQ(img.pixels.size(), std::size_t(128 * 128));
    }
    RR_CHECK(refused > 0);
}
