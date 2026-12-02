#pragma once
// Small writers of the game's mod archive formats for the tests (tests/test_mod_archives.cpp, tests/test_mod_trucks.cpp): ZIP,
// HashFS v1 and v2, zlib and deflate streams. Made-up content only: no file of a real mod is in the repository.

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "game/city_hash.h"
#include "game/inflate.h"

namespace rrtest {

inline void PutLe(std::string& out, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

inline void PatchLe(std::string& out, std::size_t at, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out[at + i] = static_cast<char>((v >> (8 * i)) & 0xFF);
}

// A deflate bit stream: header bits and extra bits lowest first, Huffman codes highest bit first.
struct DeflateBits {
    std::string out;
    std::uint32_t buf = 0;
    int n = 0;
    void Put(std::uint32_t bits, int count) {
        buf |= bits << n;
        n += count;
        while (n >= 8) {
            out.push_back(static_cast<char>(buf & 0xFF));
            buf >>= 8;
            n -= 8;
        }
    }
    void Code(std::uint32_t c, int len) {
        std::uint32_t r = 0;
        for (int i = 0; i < len; ++i) r |= ((c >> i) & 1u) << (len - 1 - i);
        Put(r, len);
    }
    // A literal of the fixed code.
    void Literal(unsigned char b) {
        if (b < 144) Code(0x30u + b, 8);
        else Code(0x190u + (b - 144u), 9);
    }
    std::string Finish() {
        if (n > 0) out.push_back(static_cast<char>(buf & 0xFF));
        buf = 0;
        n = 0;
        return out;
    }
};

// Raw deflate of `data` as one fixed-Huffman block of literals only: valid deflate, simple to write.
inline std::string DeflateLiterals(std::string_view data) {
    DeflateBits b;
    b.Put(1, 1); // the last block
    b.Put(1, 2); // fixed codes
    for (const char ch : data) b.Literal(static_cast<unsigned char>(ch));
    b.Code(0, 7); // end of block
    return b.Finish();
}

inline void PutAdlerBe(std::string& out, std::string_view data) {
    const std::uint32_t a = rr::game::Adler32(data.data(), data.size());
    for (int i = 3; i >= 0; --i) out.push_back(static_cast<char>((a >> (8 * i)) & 0xFF));
}

// zlib streams: stored blocks, or literals in a fixed block.
inline std::string ZlibStored(std::string_view data) {
    std::string out = "\x78\x01";
    std::size_t pos = 0;
    do {
        const std::size_t n = std::min<std::size_t>(65535, data.size() - pos);
        out.push_back(pos + n == data.size() ? 1 : 0);
        PutLe(out, n, 2);
        PutLe(out, ~n & 0xFFFF, 2);
        out.append(data.substr(pos, n));
        pos += n;
    } while (pos < data.size());
    PutAdlerBe(out, data);
    return out;
}

inline std::string ZlibLiterals(std::string_view data) {
    std::string out = "\x78\x01" + DeflateLiterals(data);
    PutAdlerBe(out, data);
    return out;
}

struct ZipItem {
    std::string name;
    std::string data;
    bool deflate = false;
    std::uint16_t flags = 0;
    std::uint16_t method = 0xFFFF; // set: written as this method whatever `deflate` says
};

// A ZIP archive; `front` is put before it (its recorded offsets do not count it, as with a self-extracting stub).
inline std::string BuildZip(const std::vector<ZipItem>& items, std::string_view front = {}) {
    std::string out(front), cd;
    const std::size_t base = front.size();
    for (const ZipItem& it : items) {
        const std::string body = it.deflate ? DeflateLiterals(it.data) : it.data;
        const std::uint16_t method = it.method != 0xFFFF ? it.method : (it.deflate ? 8 : 0);
        const std::size_t local = out.size() - base;
        PutLe(out, 0x04034b50, 4);
        PutLe(out, 20, 2);
        PutLe(out, it.flags, 2);
        PutLe(out, method, 2);
        PutLe(out, 0, 4); // time, date
        PutLe(out, 0, 4); // crc (not checked by the reader)
        PutLe(out, body.size(), 4);
        PutLe(out, it.data.size(), 4);
        PutLe(out, it.name.size(), 2);
        PutLe(out, 0, 2);
        out += it.name;
        out += body;
        PutLe(cd, 0x02014b50, 4);
        PutLe(cd, 20, 2);
        PutLe(cd, 20, 2);
        PutLe(cd, it.flags, 2);
        PutLe(cd, method, 2);
        PutLe(cd, 0, 4);
        PutLe(cd, 0, 4);
        PutLe(cd, body.size(), 4);
        PutLe(cd, it.data.size(), 4);
        PutLe(cd, it.name.size(), 2);
        PutLe(cd, 0, 2); // extra
        PutLe(cd, 0, 2); // comment
        PutLe(cd, 0, 2); // disk
        PutLe(cd, 0, 2); // internal attributes
        PutLe(cd, 0, 4); // external attributes
        PutLe(cd, local, 4);
        cd += it.name;
    }
    const std::size_t cdAt = out.size() - base;
    out += cd;
    PutLe(out, 0x06054b50, 4);
    PutLe(out, 0, 2);
    PutLe(out, 0, 2);
    PutLe(out, items.size(), 2);
    PutLe(out, items.size(), 2);
    PutLe(out, cd.size(), 4);
    PutLe(out, cdAt, 4);
    PutLe(out, 0, 2);
    return out;
}

// The same archive written as zip64: the end of central directory holds all-ones values and a zip64 record and its locator
// carry the real ones (`zip` is a BuildZip result with no archive comment, `front` the bytes BuildZip was given in front).
inline std::string BuildZip64FromZip(const std::string& zip, std::size_t front = 0) {
    const std::size_t eocd = zip.size() - 22;
    const std::uint64_t count = static_cast<unsigned char>(zip[eocd + 10]) | (static_cast<unsigned char>(zip[eocd + 11]) << 8);
    std::uint64_t cdSize = 0, cdOffset = 0;
    for (int i = 3; i >= 0; --i) {
        cdSize = (cdSize << 8) | static_cast<unsigned char>(zip[eocd + 12 + i]);
        cdOffset = (cdOffset << 8) | static_cast<unsigned char>(zip[eocd + 16 + i]);
    }
    std::string out = zip.substr(0, eocd);
    const std::uint64_t recordAt = out.size() - front; // as the archive records it: the front bytes do not count
    PutLe(out, 0x06064b50, 4);
    PutLe(out, 44, 8);
    PutLe(out, 45, 2);
    PutLe(out, 45, 2);
    PutLe(out, 0, 4);
    PutLe(out, 0, 4);
    PutLe(out, count, 8);
    PutLe(out, count, 8);
    PutLe(out, cdSize, 8);
    PutLe(out, cdOffset, 8);
    PutLe(out, 0x07064b50, 4); // the locator
    PutLe(out, 0, 4);
    PutLe(out, recordAt, 8);
    PutLe(out, 1, 4);
    PutLe(out, 0x06054b50, 4);
    PutLe(out, 0, 2);
    PutLe(out, 0, 2);
    PutLe(out, 0xFFFF, 2);
    PutLe(out, 0xFFFF, 2);
    PutLe(out, 0xFFFFFFFFu, 4);
    PutLe(out, 0xFFFFFFFFu, 4);
    PutLe(out, 0, 2);
    return out;
}

// Every folder of a set of file paths, with what it holds (name, is a folder); "" the root.
inline std::map<std::string, std::set<std::pair<std::string, bool>>> FoldersOf(const std::map<std::string, std::string>& files) {
    std::map<std::string, std::set<std::pair<std::string, bool>>> dirs;
    for (const auto& [path, data] : files) {
        std::string child = path;
        bool isDir = false;
        for (;;) {
            const std::size_t slash = child.rfind('/');
            const std::string parent = slash == std::string::npos ? "" : child.substr(0, slash);
            dirs[parent].insert({slash == std::string::npos ? child : child.substr(slash + 1), isDir});
            if (slash == std::string::npos) break;
            child = parent;
            isDir = true;
        }
    }
    return dirs;
}

// A HashFS v1 archive of `files`; with `dirs` its directory entries ('*' in front of a sub folder), `zlib` the entries packed.
inline std::string BuildHashFsV1(const std::map<std::string, std::string>& files, bool dirs = true, bool zlib = false) {
    struct Item {
        std::string path, data;
        bool dir;
    };
    std::vector<Item> items;
    for (const auto& [path, data] : files) items.push_back({path, data, false});
    if (dirs)
        for (const auto& [dir, children] : FoldersOf(files)) {
            std::string listing;
            for (const auto& [name, sub] : children) listing += (sub ? "*" : "") + name + "\n";
            items.push_back({dir, listing, true});
        }
    std::string out = "SCS#";
    PutLe(out, 1, 2);
    PutLe(out, 0, 2);
    out += "CITY";
    PutLe(out, items.size(), 4);
    PutLe(out, 20, 4); // the entry table right after the header
    std::size_t dataAt = 20 + items.size() * 32;
    std::string table, payloads;
    for (const Item& it : items) {
        const std::string body = zlib ? ZlibLiterals(it.data) : it.data;
        PutLe(table, rr::game::CityHash64(it.path), 8);
        PutLe(table, dataAt + payloads.size(), 8);
        PutLe(table, (it.dir ? 1u : 0u) | (zlib ? 2u : 0u), 4);
        PutLe(table, 0, 4); // crc
        PutLe(table, it.data.size(), 4);
        PutLe(table, body.size(), 4);
        payloads += body;
    }
    return out + table + payloads;
}

// A HashFS v2 archive of `files` with its directory entries ('/' in front of a sub folder); `imageFirst` puts an image
// metadata record before each file's plain record, as the game's textures have.
inline std::string BuildHashFsV2(const std::map<std::string, std::string>& files, bool imageFirst = false) {
    struct Item {
        std::string path, data;
        bool dir;
    };
    std::vector<Item> items;
    for (const auto& [path, data] : files) items.push_back({path, data, false});
    for (const auto& [dir, children] : FoldersOf(files)) {
        std::string listing;
        PutLe(listing, children.size(), 4);
        for (const auto& [name, sub] : children) listing.push_back(static_cast<char>(name.size() + (sub ? 1 : 0)));
        for (const auto& [name, sub] : children) listing += (sub ? "/" : "") + name;
        items.push_back({dir, listing, true});
    }
    std::string out(0x38, '\0');
    std::string entries, meta, payloads;
    for (std::size_t k = 0; k < items.size(); ++k) {
        const Item& it = items[k];
        while ((0x38 + payloads.size()) % 16) payloads.push_back('\0');
        const std::size_t offset = 0x38 + payloads.size();
        const bool pack = (k % 2) == 0; // every other entry zlib-packed
        const std::string body = pack ? ZlibLiterals(it.data) : it.data;
        payloads += body;
        const std::size_t w = meta.size() / 4;
        const bool image = imageFirst && !it.dir;
        PutLe(entries, rr::game::CityHash64(it.path), 8);
        PutLe(entries, w, 4);
        PutLe(entries, image ? 2 : 1, 2);
        PutLe(entries, it.dir ? 1 : 0, 2);
        const std::uint32_t kind = it.dir ? 129u : 128u;
        if (image) {
            PutLe(meta, (w + 2) | (1u << 24), 4);    // image record: payload of 2 words at w + 2
            PutLe(meta, (w + 4) | (kind << 24), 4);  // plain record: payload at w + 4
            PutLe(meta, 0x12345678, 4);
            PutLe(meta, 0x9ABCDEF0, 4);
        } else {
            PutLe(meta, (w + 1) | (kind << 24), 4);
        }
        PutLe(meta, (body.size() & 0x0FFFFFFFu) | ((pack ? 1u : 0u) << 28), 4);
        PutLe(meta, it.data.size(), 4);
        PutLe(meta, 0, 4);
        PutLe(meta, offset / 16, 4);
    }
    const std::string entryTable = ZlibLiterals(entries), metaTable = ZlibLiterals(meta);
    out += payloads;
    const std::size_t entryAt = out.size();
    out += entryTable;
    const std::size_t metaAt = out.size();
    out += metaTable;
    std::string h = "SCS#";
    PutLe(h, 2, 2);
    PutLe(h, 0, 2);
    h += "CITY";
    PutLe(h, items.size(), 4);
    PutLe(h, entryTable.size(), 4);
    PutLe(h, meta.size() / 4, 4);
    PutLe(h, metaTable.size(), 4);
    PutLe(h, entryAt, 8);
    PutLe(h, metaAt, 8);
    out.replace(0, h.size(), h);
    return out;
}

} // namespace rrtest
