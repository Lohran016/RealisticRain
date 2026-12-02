#include "game/zip_archive.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

#include "game/inflate.h"

namespace rr::game {
namespace {

constexpr std::uint32_t kEocdSig = 0x06054b50;
constexpr std::uint32_t kZip64LocatorSig = 0x07064b50;
constexpr std::uint32_t kZip64EocdSig = 0x06064b50;
constexpr std::uint32_t kCentralSig = 0x02014b50;
constexpr std::uint32_t kLocalSig = 0x04034b50;
constexpr std::uint64_t kMaxCentralBytes = 64ull << 20; // a central directory larger than this is not a mod's
constexpr std::uint64_t kMaxEntries = 1u << 20;

std::uint16_t U16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t U32(const std::uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }
std::uint64_t U64(const std::uint8_t* p) { return U32(p) | (static_cast<std::uint64_t>(U32(p + 4)) << 32); }

// Code page 437 above 0x7F (the ZIP default for names without the UTF-8 flag).
constexpr char16_t kCp437High[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

std::string Cp437ToUtf8(std::string_view bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (const char ch : bytes) {
        const auto b = static_cast<unsigned char>(ch);
        if (b < 0x80) {
            out.push_back(ch);
            continue;
        }
        const unsigned cp = kCp437High[b - 0x80];
        if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

struct ZipEntry {
    std::uint64_t localOffset = 0, compressed = 0, size = 0;
    std::uint16_t method = 0, flags = 0;
};

class ZipArchive final : public ModArchive {
public:
    ZipArchive(ByteSource src, std::int64_t shift) : src_(std::move(src)), shift_(shift) {}

    const char* Kind() const override { return "zip"; }
    std::size_t EntryCount() const override { return entries_; }

    bool List(std::string_view dir, std::vector<ArchiveEntry>& out) override {
        out.clear();
        const auto it = children_.find(LowerAscii(NormalizeArchivePath(dir)));
        if (it == children_.end()) return false;
        for (const auto& [key, entry] : it->second) out.push_back(entry);
        return true;
    }

    bool Exists(std::string_view path) override { return files_.count(LowerAscii(NormalizeArchivePath(path))) != 0; }

    ReadResult Read(std::string_view path, std::size_t cap) override {
        ReadResult r;
        const auto it = files_.find(LowerAscii(NormalizeArchivePath(path)));
        if (it == files_.end()) return r;
        const ZipEntry& e = it->second;
        if (e.flags & 1u) return Fail(ReadStatus::Unsupported, "encrypted entry");
        if (e.method != 0 && e.method != 8) return Fail(ReadStatus::Unsupported, "compression method " + std::to_string(e.method));
        if (e.size > cap) return Fail(ReadStatus::TooBig, std::to_string(e.size) + " bytes");
        std::uint8_t local[30];
        const std::int64_t at = static_cast<std::int64_t>(e.localOffset) + shift_;
        if (at < 0 || !src_.read(static_cast<std::uint64_t>(at), local, sizeof(local)) || U32(local) != kLocalSig)
            return Fail(ReadStatus::Corrupt, "no local header");
        const std::uint64_t data = static_cast<std::uint64_t>(at) + 30 + U16(local + 26) + U16(local + 28);
        if (e.method == 0) {
            if (e.compressed != e.size) return Fail(ReadStatus::Corrupt, "stored sizes differ");
            r.data.resize(static_cast<std::size_t>(e.size));
            if (e.size && !src_.read(data, r.data.data(), r.data.size())) return Fail(ReadStatus::Corrupt, "short entry");
            r.status = ReadStatus::Ok;
            return r;
        }
        // deflate never grows data by more than a few bytes per 16 KB block
        if (e.compressed > e.size + e.size / 256 + 1024) return Fail(ReadStatus::Corrupt, "compressed size too large");
        std::string packed(static_cast<std::size_t>(e.compressed), '\0');
        if (!packed.empty() && !src_.read(data, packed.data(), packed.size())) return Fail(ReadStatus::Corrupt, "short entry");
        const InflateStatus st = InflateRaw(packed.data(), packed.size(), static_cast<std::size_t>(e.size), r.data);
        if (st != InflateStatus::Ok) return Fail(ReadStatus::Corrupt, std::string("deflate: ") + InflateStatusName(st));
        if (r.data.size() != e.size) return Fail(ReadStatus::Corrupt, "inflated size differs");
        r.status = ReadStatus::Ok;
        return r;
    }

    // One central directory record's name and entry.
    void Add(const std::string& rawName, bool utf8, const ZipEntry& e) {
        ++entries_;
        const std::string name = NormalizeArchivePath(utf8 ? rawName : Cp437ToUtf8(rawName));
        if (name.empty()) return;
        const bool directory = !rawName.empty() && (rawName.back() == '/' || rawName.back() == '\\');
        if (!directory) files_[LowerAscii(name)] = e;
        // the entry and every folder above it, listed in its parent
        std::string path = name;
        bool isDir = directory;
        for (;;) {
            const std::size_t slash = path.rfind('/');
            const std::string parent = slash == std::string::npos ? std::string() : path.substr(0, slash);
            const std::string leaf = slash == std::string::npos ? path : path.substr(slash + 1);
            auto& siblings = children_[LowerAscii(parent)];
            auto [it, inserted] = siblings.try_emplace(LowerAscii(leaf), ArchiveEntry{leaf, isDir});
            if (!inserted) {
                if (isDir) it->second.directory = true;
                if (isDir) break; // its own parents are there already
            }
            if (slash == std::string::npos) break;
            path = parent;
            isDir = true;
        }
        if (directory) children_.try_emplace(LowerAscii(name));
    }

private:
    static ReadResult Fail(ReadStatus status, std::string why) {
        ReadResult r;
        r.status = status;
        r.why = std::move(why);
        return r;
    }

    ByteSource src_;
    std::int64_t shift_ = 0; // added to the offsets the archive records (data put in front of it)
    std::size_t entries_ = 0;
    std::unordered_map<std::string, ZipEntry> files_;
    std::unordered_map<std::string, std::map<std::string, ArchiveEntry>> children_;
};

} // namespace

std::unique_ptr<ModArchive> OpenZipArchive(ByteSource src, std::string* why) {
    auto fail = [why](const char* text) -> std::unique_ptr<ModArchive> {
        if (why) *why = text;
        return nullptr;
    };
    if (!src.read || src.size < 22) return fail("not a zip archive (too small)");
    // the end of central directory record: in the last 22 + 65535 (its comment) bytes
    const std::uint64_t tailSize = std::min<std::uint64_t>(src.size, 22 + 65535);
    const std::uint64_t tailAt = src.size - tailSize;
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tailSize));
    if (!src.read(tailAt, tail.data(), tail.size())) return fail("cannot read the archive's end");
    std::int64_t eocd = -1;
    for (std::int64_t i = static_cast<std::int64_t>(tail.size()) - 22; i >= 0; --i) {
        const std::uint8_t* p = tail.data() + i;
        if (U32(p) == kEocdSig && static_cast<std::uint64_t>(i) + 22 + U16(p + 20) <= tail.size()) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) return fail("not a zip archive (no end of central directory)");
    const std::uint8_t* e = tail.data() + eocd;
    const std::uint64_t eocdAt = tailAt + static_cast<std::uint64_t>(eocd);
    if (U16(e + 4) != 0 || U16(e + 6) != 0) return fail("split zip archives are not read");
    std::uint64_t count = U16(e + 10), cdSize = U32(e + 12), cdOffset = U32(e + 16);
    std::uint64_t recordAt = eocdAt; // the record the central directory ends at
    if (count == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
        std::uint8_t loc[20], z[56];
        const bool locator = eocdAt >= 20 && src.read(eocdAt - 20, loc, sizeof(loc)) && U32(loc) == kZip64LocatorSig;
        if (locator) {
            // the zip64 record where the locator says, or, with data put in front of the archive, right before the locator
            std::uint64_t zAt = U64(loc + 8);
            if (!src.read(zAt, z, sizeof(z)) || U32(z) != kZip64EocdSig) {
                zAt = eocdAt >= 20 + sizeof(z) ? eocdAt - 20 - sizeof(z) : 0;
                if (zAt == 0 || !src.read(zAt, z, sizeof(z)) || U32(z) != kZip64EocdSig) return fail("zip64 end of central directory missing");
            }
            count = U64(z + 32);
            cdSize = U64(z + 40);
            cdOffset = U64(z + 48);
            recordAt = zAt; // where it really is, which is where the central directory ends
        } else if (cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
            return fail("zip64 locator missing");
        }
        // else: a plain archive that holds exactly 65535 entries; the values read above stand
    }
    if (count > kMaxEntries || cdSize > kMaxCentralBytes) return fail("central directory too large");
    if (cdSize > recordAt) return fail("central directory out of the archive");
    // where the central directory really is: data put in front of an archive shifts every offset it records
    std::vector<std::uint8_t> cd(static_cast<std::size_t>(cdSize));
    std::int64_t shift = 0;
    const std::uint64_t expected = recordAt - cdSize;
    if (cdSize > 0) {
        if (!src.read(cdOffset, cd.data(), cd.size()) || cd.size() < 4 || U32(cd.data()) != kCentralSig) {
            if (!src.read(expected, cd.data(), cd.size()) || cd.size() < 4 || U32(cd.data()) != kCentralSig)
                return fail("central directory not found");
            shift = static_cast<std::int64_t>(expected) - static_cast<std::int64_t>(cdOffset);
        }
    }
    auto zip = std::make_unique<ZipArchive>(std::move(src), shift);
    std::size_t p = 0;
    for (std::uint64_t k = 0; k < count; ++k) {
        if (p + 46 > cd.size() || U32(cd.data() + p) != kCentralSig) return fail("central directory record broken");
        const std::uint8_t* h = cd.data() + p;
        ZipEntry entry;
        entry.flags = U16(h + 8);
        entry.method = U16(h + 10);
        entry.compressed = U32(h + 20);
        entry.size = U32(h + 24);
        const std::size_t nameLen = U16(h + 28), extraLen = U16(h + 30), commentLen = U16(h + 32);
        entry.localOffset = U32(h + 42);
        if (p + 46 + nameLen + extraLen + commentLen > cd.size()) return fail("central directory record broken");
        const std::string name(reinterpret_cast<const char*>(h + 46), nameLen);
        // zip64 extra field: the 64-bit values of the fields set to all ones, in this order
        const std::uint8_t* x = h + 46 + nameLen;
        for (std::size_t q = 0; q + 4 <= extraLen;) {
            const std::uint16_t id = U16(x + q), len = U16(x + q + 2);
            if (q + 4 + len > extraLen) break;
            if (id == 0x0001) {
                const std::uint8_t* v = x + q + 4;
                std::size_t used = 0;
                auto take = [&](std::uint64_t& field) {
                    if (used + 8 <= len) {
                        field = U64(v + used);
                        used += 8;
                    }
                };
                if (entry.size == 0xFFFFFFFFu) take(entry.size);
                if (entry.compressed == 0xFFFFFFFFu) take(entry.compressed);
                if (entry.localOffset == 0xFFFFFFFFu) take(entry.localOffset);
            }
            q += 4 + len;
        }
        zip->Add(name, (entry.flags & 0x0800u) != 0, entry);
        p += 46 + nameLen + extraLen + commentLen;
    }
    return zip;
}

} // namespace rr::game
