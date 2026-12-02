#include "game/gdeflate.h"

#include <algorithm>
#include <cstring>

namespace rr::game {
namespace {

constexpr int kStreams = 32;
constexpr std::size_t kTileBytes = 65536;
constexpr std::size_t kMaxOutput = 64u << 20;
constexpr std::size_t kOverrunBytes = 8 * 4; // words a decode may need past the end of its data (read as zero)

// Length symbols as DEFLATE's, except the last (285): base 3 with 16 extra bits (as Deflate64), not 258.
constexpr std::uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 3};
constexpr std::uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 16};
// Offsets: DEFLATE's 30 slots, and two more with 14 extra bits each.
constexpr std::uint32_t kDistBase[32] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,   193,
                                         257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 32769, 49153};
constexpr std::uint8_t kDistExtra[32] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14};
constexpr std::uint8_t kPrecodeOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

// A canonical Huffman code decoded as zlib's puff does: per-length counts and the symbols in code order.
struct Huffman {
    std::uint16_t count[16] = {};
    std::uint16_t symbol[320] = {};

    // False for an over-subscribed code; an incomplete one is accepted (its unused codes fail when met).
    bool Build(const std::uint8_t* lens, int n) {
        std::memset(count, 0, sizeof(count));
        for (int i = 0; i < n; ++i) ++count[lens[i]];
        count[0] = 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        std::uint16_t offs[16] = {};
        for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<std::uint16_t>(offs[len] + count[len]);
        for (int i = 0; i < n; ++i)
            if (lens[i] != 0) symbol[offs[lens[i]]++] = static_cast<std::uint16_t>(i);
        return true;
    }
};

struct Pending {
    std::size_t at = 0, length = 0;
    bool active = false;
};

class PageDecoder {
public:
    PageDecoder(const std::uint8_t* data, std::size_t size, std::size_t maxOut, std::string& out)
        : data_(data), size_(size), maxOut_(maxOut), out_(out), base_(out.size()) {}

    GDeflateStatus Run() {
        const GDeflateStatus st = Decode();
        if (st != GDeflateStatus::Ok) out_.resize(base_);
        else out_.resize(base_ + o_);
        return st;
    }

private:
    bool Failed() const { return status_ != GDeflateStatus::Ok; }
    void Fail(GDeflateStatus st = GDeflateStatus::BadData) {
        if (status_ == GDeflateStatus::Ok) status_ = st;
    }

    std::uint32_t NextWord() {
        std::uint32_t w = 0;
        if (pos_ + 4 <= size_) {
            w = static_cast<std::uint32_t>(data_[pos_]) | (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8) |
                (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16) | (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24);
        } else if (pos_ < size_) {
            for (std::size_t k = 0; pos_ + k < size_; ++k) w |= static_cast<std::uint32_t>(data_[pos_ + k]) << (8 * k);
        }
        pos_ += 4;
        if (pos_ > size_ + kOverrunBytes) Fail(); // the data ended before the stream did
        return w;
    }

    // The current stream takes the next input word when it holds fewer than 32 bits.
    void Ensure() {
        const int i = idx_;
        if (left_[i] < 32) {
            buf_[i] |= static_cast<std::uint64_t>(NextWord()) << left_[i];
            left_[i] += 32;
        }
    }
    void Advance() {
        Ensure();
        idx_ = (idx_ + 1) % kStreams;
    }
    std::uint32_t Pop(int n) {
        const int i = idx_;
        if (n > left_[i]) {
            Fail();
            return 0;
        }
        const std::uint32_t v = static_cast<std::uint32_t>(buf_[i] & ((1ull << n) - 1));
        buf_[i] >>= n;
        left_[i] -= n;
        return v;
    }
    // A symbol of the current stream; -1 (and a failure) when no code matches.
    int Sym(const Huffman& h) {
        const int i = idx_;
        const std::uint64_t b = buf_[i];
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= static_cast<int>((b >> (len - 1)) & 1);
            const int count = h.count[len];
            if (code - count < first) {
                if (len > left_[i]) break;
                buf_[i] >>= len;
                left_[i] -= len;
                return h.symbol[index + (code - first)];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        Fail();
        return -1;
    }

    // The output grows as it is written, never past base + maxOut.
    void Reserve(std::size_t upTo) {
        const std::size_t need = base_ + upTo;
        if (out_.size() >= need) return;
        out_.resize(std::max(need, std::min(out_.size() * 2, base_ + maxOut_)));
    }
    void Emit(std::uint8_t byte) {
        if (o_ >= maxOut_) {
            Fail(GDeflateStatus::TooLarge);
            return;
        }
        Reserve(o_ + 1);
        out_[base_ + o_++] = static_cast<char>(byte);
    }
    void DoCopy(const Huffman& dist) {
        const Pending p = pending_[idx_];
        pending_[idx_].active = false;
        const int s = Sym(dist);
        if (s < 0) return;
        const std::size_t offset = kDistBase[s] + Pop(kDistExtra[s]);
        if (Failed()) return;
        if (offset > p.at) { // the source would start before the output
            Fail();
            return;
        }
        char* page = out_.data() + base_;
        for (std::size_t k = 0; k < p.length; ++k) page[p.at + k] = page[p.at + k - offset];
    }

    GDeflateStatus Decode() {
        for (int k = 0; k < kStreams; ++k) Advance();
        bool done = false;
        Huffman lit, dist;
        while (!done && !Failed()) {
            idx_ = 0;
            Ensure();
            done = Pop(1) == 1;
            const std::uint32_t type = Pop(2);
            if (Failed()) break;
            if (type == 0) {
                Ensure();
                const std::uint32_t n = Pop(16);
                for (std::uint32_t k = 0; k < n && !Failed(); ++k) {
                    Emit(static_cast<std::uint8_t>(Pop(8)));
                    Advance();
                }
                for (int k = 0; k < kStreams; ++k) Advance();
                continue;
            }
            if (type == 3) {
                Fail();
                break;
            }
            if (type == 2) {
                Ensure();
                const int hlit = static_cast<int>(Pop(5)) + 257;
                const int hdist = static_cast<int>(Pop(5)) + 1;
                const int hclen = static_cast<int>(Pop(4)) + 4;
                std::uint8_t pre[19] = {};
                for (int k = 0; k < hclen && !Failed(); ++k) {
                    pre[kPrecodeOrder[k]] = static_cast<std::uint8_t>(Pop(3));
                    Advance();
                }
                Huffman precode;
                if (Failed() || !precode.Build(pre, 19)) {
                    Fail();
                    break;
                }
                idx_ = 0;
                std::uint8_t lens[320] = {};
                const int total = hlit + hdist;
                int n = 0;
                while (n < total && !Failed()) {
                    const int s = Sym(precode);
                    if (s < 0) break;
                    int repeat = 1;
                    std::uint8_t value = 0;
                    if (s < 16) {
                        value = static_cast<std::uint8_t>(s);
                    } else if (s == 16) {
                        if (n == 0) {
                            Fail();
                            break;
                        }
                        value = lens[n - 1];
                        repeat = 3 + static_cast<int>(Pop(2));
                    } else if (s == 17) {
                        repeat = 3 + static_cast<int>(Pop(3));
                    } else {
                        repeat = 11 + static_cast<int>(Pop(7));
                    }
                    if (n + repeat > total) {
                        Fail();
                        break;
                    }
                    for (int k = 0; k < repeat; ++k) lens[n++] = value;
                    Advance();
                }
                if (Failed() || !lit.Build(lens, hlit) || !dist.Build(lens + hlit, hdist)) {
                    Fail();
                    break;
                }
            } else {
                std::uint8_t lens[288 + 32];
                for (int k = 0; k < 144; ++k) lens[k] = 8;
                for (int k = 144; k < 256; ++k) lens[k] = 9;
                for (int k = 256; k < 280; ++k) lens[k] = 7;
                for (int k = 280; k < 288; ++k) lens[k] = 8;
                for (int k = 288; k < 320; ++k) lens[k] = 5;
                lit.Build(lens, 288);
                dist.Build(lens + 288, 32);
            }
            idx_ = 0;
            for (;;) {
                if (Failed()) break;
                if (!pending_[idx_].active) {
                    const int s = Sym(lit);
                    if (s < 0) break;
                    if (s < 256) {
                        Emit(static_cast<std::uint8_t>(s));
                        Advance();
                    } else if (s == 256) {
                        break;
                    } else {
                        const int slot = s - 257;
                        if (slot >= 29) {
                            Fail();
                            break;
                        }
                        const std::size_t length = kLenBase[slot] + Pop(kLenExtra[slot]);
                        if (Failed()) break;
                        if (o_ + length > maxOut_) {
                            Fail(GDeflateStatus::TooLarge);
                            break;
                        }
                        Reserve(o_ + length);
                        pending_[idx_] = {o_, length, true};
                        o_ += length;
                        Advance();
                    }
                } else {
                    DoCopy(dist);
                    Advance();
                }
            }
            for (int k = 0; k < kStreams && !Failed(); ++k) {
                if (pending_[idx_].active) DoCopy(dist);
                Advance();
            }
        }
        return status_;
    }

    const std::uint8_t* data_;
    std::size_t size_, maxOut_;
    std::string& out_;
    std::size_t base_, o_ = 0, pos_ = 0;
    GDeflateStatus status_ = GDeflateStatus::Ok;
    std::uint64_t buf_[kStreams] = {};
    int left_[kStreams] = {};
    int idx_ = 0;
    Pending pending_[kStreams];
};

std::uint32_t U32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

} // namespace

const char* GDeflateStatusName(GDeflateStatus status) {
    switch (status) {
    case GDeflateStatus::Ok: return "ok";
    case GDeflateStatus::BadHeader: return "bad header";
    case GDeflateStatus::BadData: return "bad data";
    case GDeflateStatus::TooLarge: return "too large";
    }
    return "?";
}

GDeflateStatus GDeflatePage(const std::uint8_t* data, std::size_t packed, std::size_t maxOut, std::string& out) {
    if (!data && packed != 0) return GDeflateStatus::BadData;
    if (maxOut > kMaxOutput) maxOut = kMaxOutput;
    PageDecoder decoder(data, packed, maxOut, out);
    return decoder.Run();
}

GDeflateStatus GDeflateDecompress(const void* data, std::size_t packed, std::size_t size, std::string& out) {
    if (size > kMaxOutput) return GDeflateStatus::TooLarge;
    const auto* p = static_cast<const std::uint8_t*>(data);
    if (!p || packed < 8 || p[0] != 4 || p[1] != 0xFB) return GDeflateStatus::BadHeader;
    const std::size_t tiles = static_cast<std::size_t>(p[2]) | (static_cast<std::size_t>(p[3]) << 8);
    const std::uint32_t bits = U32(p + 4);
    if (tiles == 0 || (bits & 3u) != 1u) return GDeflateStatus::BadHeader;
    const std::size_t last = (bits >> 2) & 0x3FFFFu;
    if (last > kTileBytes) return GDeflateStatus::BadHeader;
    const std::size_t lastBytes = last ? last : kTileBytes;
    const std::size_t tableEnd = 8 + 4 * tiles;
    if (tableEnd > packed) return GDeflateStatus::BadHeader;
    if ((tiles - 1) * kTileBytes + lastBytes != size) return GDeflateStatus::BadData;
    const std::uint8_t* offsets = p + 8;
    const std::uint8_t* region = p + tableEnd;
    const std::size_t regionBytes = packed - tableEnd;
    const std::size_t base = out.size();
    out.reserve(base + size);
    for (std::size_t t = 0; t < tiles; ++t) {
        const std::size_t start = t == 0 ? 0 : U32(offsets + 4 * t);
        const std::size_t end = t + 1 < tiles ? U32(offsets + 4 * (t + 1)) : start + U32(offsets);
        if (end < start || start > regionBytes || end > regionBytes) {
            out.resize(base);
            return GDeflateStatus::BadHeader;
        }
        const std::size_t before = out.size();
        const GDeflateStatus st = GDeflatePage(region + start, end - start, kTileBytes, out);
        if (st != GDeflateStatus::Ok) {
            out.resize(base);
            return st;
        }
        const std::size_t want = t + 1 < tiles ? kTileBytes : lastBytes;
        if (out.size() - before < want) {
            out.resize(base);
            return GDeflateStatus::BadData;
        }
        out.resize(before + want);
    }
    return out.size() - base == size ? GDeflateStatus::Ok : GDeflateStatus::BadData;
}

} // namespace rr::game
