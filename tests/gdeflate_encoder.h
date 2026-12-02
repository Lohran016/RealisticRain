#pragma once
// A GDeflate ENCODER for the tests (tests/test_gdeflate.cpp, tests/test_game_texture.cpp): it mirrors the decoder's control flow
// (src/game/gdeflate.cpp) turn by turn. Each of the 32 streams collects the bits it consumes; the input words are then dealt out
// in the order the streams asked for them, which is the order the decoder will read them. Made-up content only.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rrtest {

inline constexpr int kGStreams = 32;
inline constexpr int kGLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 3};
inline constexpr int kGLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 16};
inline constexpr int kGDistBase[32] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,   193,
                                       257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 32769, 49153};
inline constexpr int kGDistExtra[32] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14};
inline constexpr int kGPrecodeOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

// Canonical DEFLATE codes of a set of lengths.
inline std::vector<std::uint32_t> CanonicalCodes(const std::vector<int>& lens) {
    int count[16] = {};
    for (const int l : lens) ++count[l];
    count[0] = 0;
    std::uint32_t next[16] = {};
    std::uint32_t code = 0;
    for (int bits = 1; bits < 16; ++bits) {
        code = (code + static_cast<std::uint32_t>(count[bits - 1])) << 1;
        next[bits] = code;
    }
    std::vector<std::uint32_t> codes(lens.size(), 0);
    for (std::size_t i = 0; i < lens.size(); ++i)
        if (lens[i] != 0) codes[i] = next[lens[i]]++;
    return codes;
}

struct GCode {
    std::vector<int> len;
    std::vector<std::uint32_t> code;
    explicit GCode(std::vector<int> lens) : len(std::move(lens)), code(CanonicalCodes(len)) {}
};

inline std::vector<int> StaticLitLens() {
    std::vector<int> l(288, 8);
    for (int i = 144; i < 256; ++i) l[i] = 9;
    for (int i = 256; i < 280; ++i) l[i] = 7;
    return l;
}
inline std::vector<int> StaticDistLens() { return std::vector<int>(32, 5); }

class GEnc {
public:
    GEnc() {
        for (int k = 0; k < kGStreams; ++k) Advance();
    }
    int idx = 0;
    void Reset() { idx = 0; }
    void Ensure() {
        if (left_[idx] < 32) {
            order_.push_back(idx);
            left_[idx] += 32;
        }
    }
    void Advance() {
        Ensure();
        idx = (idx + 1) % kGStreams;
    }
    // `n` bits of `v`, lowest first.
    void Put(std::uint32_t v, int n) {
        for (int b = 0; b < n; ++b) bits_[idx].push_back(static_cast<std::uint8_t>((v >> b) & 1u));
        left_[idx] -= n;
    }
    // A Huffman code, highest bit first.
    void Code(std::uint32_t c, int len) {
        for (int b = len - 1; b >= 0; --b) bits_[idx].push_back(static_cast<std::uint8_t>((c >> b) & 1u));
        left_[idx] -= len;
    }
    // The input words in the order the decoder asks for them.
    std::string Finish() const {
        std::string out;
        std::array<std::size_t, kGStreams> taken{};
        for (const int s : order_) {
            std::uint32_t w = 0;
            for (int b = 0; b < 32; ++b) {
                const std::size_t at = taken[s] * 32 + static_cast<std::size_t>(b);
                if (at < bits_[s].size() && bits_[s][at]) w |= 1u << b;
            }
            ++taken[s];
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((w >> (8 * i)) & 0xFF));
        }
        return out;
    }

private:
    std::array<std::vector<std::uint8_t>, kGStreams> bits_;
    std::array<int, kGStreams> left_{};
    std::vector<int> order_;
};

struct GTok {
    bool match = false;
    std::uint8_t lit = 0;
    int len = 0, off = 0;
};
inline GTok Lit(std::uint8_t b) { return {false, b, 0, 0}; }
inline GTok Match(int len, int off) { return {true, 0, len, off}; }

// What the tokens decode to (a copy completes before anything that follows it needs its bytes).
inline std::string ExpandTokens(const std::vector<GTok>& toks) {
    std::string out;
    for (const GTok& t : toks) {
        if (!t.match) {
            out.push_back(static_cast<char>(t.lit));
        } else {
            for (int k = 0; k < t.len; ++k) out.push_back(out[out.size() - static_cast<std::size_t>(t.off)]);
        }
    }
    return out;
}

inline void BeginBlock(GEnc& e, bool final, int type) {
    e.Reset();
    e.Ensure();
    e.Put(final ? 1 : 0, 1);
    e.Put(static_cast<std::uint32_t>(type), 2);
}

inline void StoredBlock(GEnc& e, const std::string& bytes, bool final) {
    BeginBlock(e, final, 0);
    e.Ensure();
    e.Put(static_cast<std::uint32_t>(bytes.size()), 16);
    for (const char c : bytes) {
        e.Put(static_cast<unsigned char>(c), 8);
        e.Advance();
    }
    for (int k = 0; k < kGStreams; ++k) e.Advance();
}

// The symbols of a block, each stream's offset following its length 32 turns later; `force285` writes every length with the
// last length symbol (3 + 16 extra bits).
inline void WriteTokens(GEnc& e, const std::vector<GTok>& toks, const GCode& lit, const GCode& dist, bool force285 = false) {
    struct Pend {
        bool active = false;
        int slot = 0, extra = 0;
    };
    std::array<Pend, kGStreams> pend;
    e.Reset();
    auto emitOffset = [&] {
        Pend& p = pend[static_cast<std::size_t>(e.idx)];
        e.Code(dist.code[static_cast<std::size_t>(p.slot)], dist.len[static_cast<std::size_t>(p.slot)]);
        e.Put(static_cast<std::uint32_t>(p.extra), kGDistExtra[p.slot]);
        p.active = false;
    };
    std::size_t t = 0;
    for (;;) {
        if (pend[static_cast<std::size_t>(e.idx)].active) {
            emitOffset();
            e.Advance();
        } else if (t < toks.size()) {
            const GTok tok = toks[t++];
            if (!tok.match) {
                e.Code(lit.code[tok.lit], lit.len[tok.lit]);
                e.Advance();
            } else {
                int slot = 28, extra = tok.len - 3;
                if (!force285 && tok.len <= 258) {
                    for (slot = 27; slot > 0 && tok.len < kGLenBase[slot]; --slot) {}
                    extra = tok.len - kGLenBase[slot];
                }
                const std::size_t sym = 257 + static_cast<std::size_t>(slot);
                e.Code(lit.code[sym], lit.len[sym]);
                e.Put(static_cast<std::uint32_t>(extra), kGLenExtra[slot]);
                int ds = 31;
                while (ds > 0 && tok.off < kGDistBase[ds]) --ds;
                pend[static_cast<std::size_t>(e.idx)] = {true, ds, tok.off - kGDistBase[ds]};
                e.Advance();
            }
        } else {
            e.Code(lit.code[256], lit.len[256]);
            break;
        }
    }
    for (int k = 0; k < kGStreams; ++k) {
        if (pend[static_cast<std::size_t>(e.idx)].active) emitOffset();
        e.Advance();
    }
}

inline void StaticBlock(GEnc& e, const std::vector<GTok>& toks, bool final, bool force285 = false) {
    BeginBlock(e, final, 1);
    WriteTokens(e, toks, GCode(StaticLitLens()), GCode(StaticDistLens()), force285);
}

// A dynamic block: the code lengths sent through a 19-symbol precode (`rle`: with repeats 16/17/18, the precode being 13 codes
// of 4 bits and 6 of 5; else only symbols 0..15, 4 bits each).
inline void DynamicBlock(GEnc& e, const std::vector<GTok>& toks, const std::vector<int>& litLens, const std::vector<int>& distLens, bool final,
                         bool rle, bool force285 = false) {
    BeginBlock(e, final, 2);
    e.Ensure();
    e.Put(static_cast<std::uint32_t>(litLens.size() - 257), 5);
    e.Put(static_cast<std::uint32_t>(distLens.size() - 1), 5);
    e.Put(19 - 4, 4);
    std::vector<int> pre(19, 0);
    for (int s = 0; s < 19; ++s) pre[static_cast<std::size_t>(s)] = rle ? (s < 13 ? 4 : 5) : (s < 16 ? 4 : 0);
    for (int k = 0; k < 19; ++k) {
        e.Put(static_cast<std::uint32_t>(pre[static_cast<std::size_t>(kGPrecodeOrder[k])]), 3);
        e.Advance();
    }
    const GCode pc(pre);
    e.Reset();
    std::vector<int> all = litLens;
    all.insert(all.end(), distLens.begin(), distLens.end());
    struct Item {
        int sym, extra, bits;
    };
    std::vector<Item> seq;
    std::size_t i = 0;
    while (i < all.size()) {
        const int v = all[i];
        std::size_t run = 1;
        while (i + run < all.size() && all[i + run] == v) ++run;
        if (!rle) {
            seq.push_back({v, 0, 0});
            ++i;
        } else if (v == 0 && run >= 11) {
            const std::size_t r = std::min<std::size_t>(run, 138);
            seq.push_back({18, static_cast<int>(r) - 11, 7});
            i += r;
        } else if (v == 0 && run >= 3) {
            const std::size_t r = std::min<std::size_t>(run, 10);
            seq.push_back({17, static_cast<int>(r) - 3, 3});
            i += r;
        } else {
            seq.push_back({v, 0, 0});
            ++i;
            --run;
            const std::size_t rep = std::min<std::size_t>(run, 6);
            if (v != 0 && rep >= 3) {
                seq.push_back({16, static_cast<int>(rep) - 3, 2});
                i += rep;
            }
        }
    }
    for (const Item& it : seq) {
        e.Code(pc.code[static_cast<std::size_t>(it.sym)], pc.len[static_cast<std::size_t>(it.sym)]);
        if (it.bits) e.Put(static_cast<std::uint32_t>(it.extra), it.bits);
        e.Advance();
    }
    e.Reset();
    WriteTokens(e, toks, GCode(litLens), GCode(distLens), force285);
}

// A whole page of literals only, as one final static block.
inline std::string EncodePageLiterals(const std::string& data) {
    std::vector<GTok> toks;
    for (const char c : data) toks.push_back(Lit(static_cast<std::uint8_t>(c)));
    GEnc e;
    StaticBlock(e, toks, true);
    return e.Finish();
}

// A tile stream of `data` (65536-byte tiles, each one literal-only page).
inline std::string EncodeTileStream(const std::string& data) {
    std::vector<std::string> pages;
    std::size_t last = 0;
    for (std::size_t at = 0; at < data.size() || pages.empty(); at += 65536) {
        const std::string chunk = data.substr(at, 65536);
        pages.push_back(EncodePageLiterals(chunk));
        last = chunk.size() == 65536 ? 0 : chunk.size();
    }
    std::string out;
    out.push_back(4);
    out.push_back(static_cast<char>(0xFB));
    const std::size_t n = pages.size();
    out.push_back(static_cast<char>(n & 0xFF));
    out.push_back(static_cast<char>(n >> 8));
    const std::uint32_t bits = 1u | (static_cast<std::uint32_t>(last) << 2);
    auto put32 = [&out](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    };
    put32(bits);
    put32(static_cast<std::uint32_t>(pages.back().size())); // offsets[0]: the last tile's size
    std::size_t start = pages[0].size();
    for (std::size_t t = 1; t < n; ++t) {
        put32(static_cast<std::uint32_t>(start));
        start += pages[t].size();
    }
    for (const std::string& p : pages) out += p;
    return out;
}

} // namespace rrtest
