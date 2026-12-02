#include "game/hashfs_archive.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "game/city_hash.h"
#include "game/gdeflate.h"
#include "game/inflate.h"

namespace rr::game {
namespace {

constexpr std::uint32_t kMagic = 0x23534353;           // "SCS#"
constexpr std::uint32_t kCity = 0x59544943;            // "CITY"
constexpr std::uint64_t kMaxEntries = 1u << 21;        // a mod with more entries than this is not one
constexpr std::size_t kMaxListing = 16u << 20;         // a directory's content
constexpr std::uint64_t kMaxTable = 256ull << 20;      // a v2 table, compressed or not
constexpr std::uint32_t kMaxImage = 64u << 20;         // a packed texture's data, inflated

std::uint16_t U16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t U32(const std::uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }
std::uint64_t U64(const std::uint8_t* p) { return U32(p) | (static_cast<std::uint64_t>(U32(p + 4)) << 32); }

struct Entry {
    std::uint64_t offset = 0;
    std::uint32_t size = 0, packed = 0;
    std::uint8_t compression = 0; // 0 stored, 1 zlib, other: unknown
    bool directory = false;
    bool readable = true;         // a v2 entry without plain or directory metadata (a texture) is not
    // a v2 texture: the image chunk's two words and the mip tail chunk (as the plain chunk: packed, compression, size, offset)
    bool hasImage = false, hasTail = false;
    std::uint32_t imageW0 = 0, imageW1 = 0;
    std::uint32_t tailPacked = 0, tailSize = 0;
    std::uint8_t tailCompression = 0;
    std::uint64_t tailOffset = 0;
};

class HashFsArchive final : public ModArchive {
public:
    HashFsArchive(ByteSource src, int version) : src_(std::move(src)), version_(version) {}

    const char* Kind() const override { return version_ == 1 ? "hashfs v1" : "hashfs v2"; }
    std::size_t EntryCount() const override { return entries_.size(); }
    bool Listable() const override { return directories_ > 0; }

    bool List(std::string_view dir, std::vector<ArchiveEntry>& out) override {
        out.clear();
        const Entry* e = Find(dir);
        if (!e || !e->directory) return false;
        const ReadResult r = Load(*e, kMaxListing);
        if (!r.ok()) return false;
        const std::string& d = r.data;
        if (version_ == 1) {
            std::size_t i = 0;
            while (i < d.size()) {
                std::size_t j = d.find('\n', i);
                if (j == std::string::npos) j = d.size();
                std::string line = d.substr(i, j - i);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty()) {
                    const bool sub = line[0] == '*';
                    if (sub) line.erase(0, 1);
                    if (!line.empty()) out.push_back({line, sub});
                }
                i = j + 1;
            }
        } else {
            if (d.size() < 4) return false;
            const std::uint32_t count = U32(reinterpret_cast<const std::uint8_t*>(d.data()));
            if (count > d.size() - 4) return false;
            std::size_t name = 4 + count;
            for (std::uint32_t k = 0; k < count; ++k) {
                const std::size_t len = static_cast<std::uint8_t>(d[4 + k]);
                if (name + len > d.size()) return false;
                std::string text = d.substr(name, len);
                name += len;
                const bool sub = !text.empty() && text[0] == '/';
                if (sub) text.erase(0, 1);
                if (!text.empty()) out.push_back({text, sub});
            }
        }
        std::sort(out.begin(), out.end(), [](const ArchiveEntry& a, const ArchiveEntry& b) { return LowerAscii(a.name) < LowerAscii(b.name); });
        return true;
    }

    bool Exists(std::string_view path) override {
        const Entry* e = Find(path);
        return e && !e->directory;
    }

    ReadResult Read(std::string_view path, std::size_t cap) override {
        const Entry* e = Find(path);
        if (!e || e->directory) return {};
        return Load(*e, cap);
    }

    bool ReadImage(std::string_view path, ArchiveImage& out, std::string* why) override {
        auto fail = [why](const std::string& text) {
            if (why) *why = text;
            return false;
        };
        const Entry* e = Find(path);
        if (!e || e->directory) return fail("not in the archive");
        if (!e->hasImage || !e->hasTail) return fail("no packed image");
        const std::uint32_t width = (e->imageW0 & 0xFFFFu) + 1, height = (e->imageW0 >> 16) + 1;
        const unsigned format = (e->imageW1 >> 4) & 0xFFu;
        const std::uint32_t cube = (e->imageW1 >> 12) & 3u, count = ((e->imageW1 >> 14) & 0x3Fu) + 1;
        const unsigned pitchLog = (e->imageW1 >> 20) & 0xFu;
        if (cube != 0 || count != 1) return fail("cube or array texture");
        if (format != 61 && format != 65) return fail("format " + std::to_string(format));
        const std::uint64_t stride = (static_cast<std::uint64_t>(width) + ((1ull << pitchLog) - 1)) & ~((1ull << pitchLog) - 1);
        const std::uint64_t needed = static_cast<std::uint64_t>(height - 1) * stride + width; // the last row is not padded
        if (e->tailSize > kMaxImage) return fail("image data over the cap");
        if (needed > e->tailSize) return fail("image data shorter than the image");
        std::string data;
        if (e->tailCompression == 0) {
            if (e->tailPacked < e->tailSize) return fail("stored size differs");
            data.resize(e->tailSize);
            if (e->tailSize && !src_.read(e->tailOffset, data.data(), data.size())) return fail("short entry");
        } else if (e->tailCompression == 1 || e->tailCompression == 3) {
            if (e->tailPacked > static_cast<std::uint64_t>(e->tailSize) + e->tailSize / 8 + 4096) return fail("compressed size too large");
            std::string packed(e->tailPacked, '\0');
            if (!packed.empty() && !src_.read(e->tailOffset, packed.data(), packed.size())) return fail("short entry");
            if (e->tailCompression == 1) {
                const InflateStatus st = InflateZlib(packed.data(), packed.size(), e->tailSize, data);
                if (st != InflateStatus::Ok || data.size() != e->tailSize) return fail(std::string("zlib: ") + InflateStatusName(st));
            } else {
                const GDeflateStatus st = GDeflateDecompress(packed.data(), packed.size(), e->tailSize, data);
                if (st != GDeflateStatus::Ok) return fail(std::string("gdeflate: ") + GDeflateStatusName(st));
            }
        } else {
            return fail("compression " + std::to_string(e->tailCompression));
        }
        out.width = static_cast<int>(width);
        out.height = static_cast<int>(height);
        out.format = format;
        out.pixels.resize(static_cast<std::size_t>(width) * height);
        for (std::uint32_t y = 0; y < height; ++y)
            std::memcpy(out.pixels.data() + static_cast<std::size_t>(y) * width, data.data() + static_cast<std::size_t>(y * stride), width);
        return true;
    }

    void Add(std::uint64_t hash, const Entry& e) {
        entries_[hash] = e;
        directories_ += e.directory ? 1 : 0;
    }

private:
    const Entry* Find(std::string_view path) const {
        const std::string key = NormalizeArchivePath(path);
        const auto it = entries_.find(CityHash64(key));
        return it == entries_.end() ? nullptr : &it->second;
    }

    static ReadResult Fail(ReadStatus status, std::string why) {
        ReadResult r;
        r.status = status;
        r.why = std::move(why);
        return r;
    }

    ReadResult Load(const Entry& e, std::size_t cap) const {
        ReadResult r;
        if (!e.readable) return Fail(ReadStatus::Unsupported, "no plain metadata (texture or other kind)");
        if (e.compression > 1) return Fail(ReadStatus::Unsupported, "compression " + std::to_string(e.compression));
        if (e.size > cap) return Fail(ReadStatus::TooBig, std::to_string(e.size) + " bytes");
        if (e.compression == 0) {
            r.data.resize(e.size);
            if (e.size && !src_.read(e.offset, r.data.data(), r.data.size())) return Fail(ReadStatus::Corrupt, "short entry");
            r.status = ReadStatus::Ok;
            return r;
        }
        if (e.packed > static_cast<std::uint64_t>(e.size) + e.size / 256 + 1024) return Fail(ReadStatus::Corrupt, "compressed size too large");
        std::string packed(e.packed, '\0');
        if (!packed.empty() && !src_.read(e.offset, packed.data(), packed.size())) return Fail(ReadStatus::Corrupt, "short entry");
        const InflateStatus st = InflateZlib(packed.data(), packed.size(), e.size, r.data);
        if (st != InflateStatus::Ok) return Fail(ReadStatus::Corrupt, std::string("zlib: ") + InflateStatusName(st));
        if (r.data.size() != e.size) return Fail(ReadStatus::Corrupt, "inflated size differs");
        r.status = ReadStatus::Ok;
        return r;
    }

    ByteSource src_;
    int version_;
    std::size_t directories_ = 0;
    std::unordered_map<std::uint64_t, Entry> entries_;
};

// A zlib-compressed table of exactly `size` bytes. Sizes the header gives are checked against the file before anything is
// allocated: a damaged header must not cost a large buffer (deflate cannot expand past about 1032:1 either).
bool ReadTable(const ByteSource& src, std::uint64_t offset, std::uint64_t packed, std::uint64_t size, std::string& out) {
    if (packed > kMaxTable || size > kMaxTable) return false;
    if (offset > src.size || packed > src.size - offset) return false;
    if (size > packed * 1100 + 1024) return false;
    std::string raw(static_cast<std::size_t>(packed), '\0');
    if (!raw.empty() && !src.read(offset, raw.data(), raw.size())) return false;
    return InflateZlib(raw.data(), raw.size(), static_cast<std::size_t>(size), out) == InflateStatus::Ok && out.size() == size;
}

} // namespace

std::unique_ptr<ModArchive> OpenHashFsArchive(ByteSource src, std::string* why) {
    auto fail = [why](const std::string& text) -> std::unique_ptr<ModArchive> {
        if (why) *why = text;
        return nullptr;
    };
    std::uint8_t h[0x38] = {};
    if (!src.read || src.size < 20 || !src.read(0, h, 20)) return fail("not a hashfs archive (too small)");
    if (U32(h) != kMagic) return fail("not a hashfs archive (no SCS# magic)");
    const int version = U16(h + 4);
    if (U32(h + 8) != kCity) return fail("hashfs hash method is not CITY");
    if (version == 1) {
        const std::uint64_t count = U32(h + 12), start = U32(h + 16);
        if (count > kMaxEntries || start + count * 32 > src.size) return fail("hashfs v1 entry table out of the archive");
        std::vector<std::uint8_t> table(static_cast<std::size_t>(count * 32));
        if (!table.empty() && !src.read(start, table.data(), table.size())) return fail("hashfs v1 entry table unreadable");
        auto arc = std::make_unique<HashFsArchive>(std::move(src), 1);
        for (std::size_t k = 0; k < count; ++k) {
            const std::uint8_t* p = table.data() + k * 32;
            Entry e;
            e.offset = U64(p + 8);
            const std::uint32_t flags = U32(p + 16);
            e.size = U32(p + 24);
            e.packed = U32(p + 28);
            e.directory = (flags & 1u) != 0;
            e.compression = (flags & 2u) ? 1 : 0;
            arc->Add(U64(p), e);
        }
        return arc;
    }
    if (version != 2) return fail("hashfs version " + std::to_string(version) + " is not read");
    if (src.size < 49 || !src.read(0, h, 49)) return fail("hashfs v2 header unreadable");
    // the salt (u16 after the version) is added to every path before it is hashed: without it no path would be found, and an
    // archive that lists nothing would look like a mod with no truck
    if (const unsigned salt = U16(h + 6); salt != 0) return fail("salted hashfs v2 archive (salt " + std::to_string(salt) + ") is not read");
    const std::uint64_t count = U32(h + 12), entryPacked = U32(h + 16), metaCount = U32(h + 20), metaPacked = U32(h + 24);
    const std::uint64_t entryAt = U64(h + 28), metaAt = U64(h + 36);
    if (count > kMaxEntries || metaCount > kMaxTable / 4) return fail("hashfs v2 tables too large");
    std::string entries, meta;
    if (!ReadTable(src, entryAt, entryPacked, count * 16, entries)) return fail("hashfs v2 entry table unreadable");
    if (!ReadTable(src, metaAt, metaPacked, metaCount * 4, meta)) return fail("hashfs v2 metadata table unreadable");
    const auto* m = reinterpret_cast<const std::uint8_t*>(meta.data());
    const std::size_t words = meta.size() / 4;
    auto arc = std::make_unique<HashFsArchive>(std::move(src), 2);
    for (std::size_t k = 0; k < count; ++k) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(entries.data()) + k * 16;
        const std::uint32_t metaIndex = U32(p + 8);
        const std::uint16_t metaRecords = U16(p + 12), flags = U16(p + 14);
        Entry e;
        e.directory = (flags & 1u) != 0;
        e.readable = false;
        // the entry's metadata headers (index of their payload in words, kind), one after another; the plain file's or the
        // directory's payload: compressed size (28 bits) and compression (4 bits), size, unknown, offset / 16
        for (std::uint32_t r = 0; r < metaRecords; ++r) {
            const std::size_t at = static_cast<std::size_t>(metaIndex) + r;
            if (at >= words) break;
            const std::uint32_t head = U32(m + at * 4);
            const std::uint32_t kind = head >> 24, payload = head & 0xFFFFFFu;
            if (kind == 1) { // image: width and height, then mips, format, pitch alignment
                if (static_cast<std::size_t>(payload) + 2 > words) continue;
                e.imageW0 = U32(m + static_cast<std::size_t>(payload) * 4);
                e.imageW1 = U32(m + static_cast<std::size_t>(payload) * 4 + 4);
                e.hasImage = true;
                continue;
            }
            if (kind == 132) { // mip tail: laid out as the plain chunk
                if (static_cast<std::size_t>(payload) + 4 > words) continue;
                const std::uint8_t* t = m + static_cast<std::size_t>(payload) * 4;
                e.tailPacked = U32(t) & 0x0FFFFFFFu;
                e.tailCompression = static_cast<std::uint8_t>(U32(t) >> 28);
                e.tailSize = U32(t + 4) & 0x0FFFFFFFu;
                e.tailOffset = static_cast<std::uint64_t>(U32(t + 12)) * 16;
                e.hasTail = true;
                continue;
            }
            if (kind != 128 && kind != 129) continue;
            if (e.readable) continue;
            if (static_cast<std::size_t>(payload) + 4 > words) break;
            const std::uint8_t* q = m + static_cast<std::size_t>(payload) * 4;
            e.packed = U32(q) & 0x0FFFFFFFu;
            e.compression = static_cast<std::uint8_t>(U32(q) >> 28);
            e.size = U32(q + 4);
            e.offset = static_cast<std::uint64_t>(U32(q + 12)) * 16;
            e.directory = e.directory || kind == 129;
            e.readable = true;
        }
        arc->Add(U64(p), e);
    }
    return arc;
}

} // namespace rr::game
