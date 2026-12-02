#include "game/inflate.h"

namespace rr::game {
namespace {

constexpr int kMaxBits = 15;      // the longest code
constexpr int kMaxLitLen = 286;   // literal/length codes a dynamic block may declare
constexpr int kMaxDist = 30;      // distance codes
constexpr int kFixedLitLen = 288; // the fixed block's literal/length codes (286 and 287 never occur)

struct State {
    const std::uint8_t* in = nullptr;
    std::size_t size = 0, pos = 0;
    std::uint32_t bitBuf = 0;
    int bitCount = 0;
    bool overrun = false; // a read past the input's end
    std::string* out = nullptr;
    std::size_t cap = 0;
};

// `need` bits (0..16), the first one read lowest.
int Bits(State& s, int need) {
    std::uint32_t value = s.bitBuf;
    while (s.bitCount < need) {
        if (s.pos >= s.size) {
            s.overrun = true;
            return 0;
        }
        value |= static_cast<std::uint32_t>(s.in[s.pos++]) << s.bitCount;
        s.bitCount += 8;
    }
    s.bitBuf = value >> need;
    s.bitCount -= need;
    return static_cast<int>(value & ((1u << need) - 1u));
}

struct Huffman {
    short count[kMaxBits + 1]; // codes of each length
    short symbol[kFixedLitLen]; // symbols ordered by code
};

// The symbol of the next code, -1 past the input's end, -2 for a code the table does not hold.
int Decode(State& s, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        code |= Bits(s, 1);
        if (s.overrun) return -1;
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -2;
}

// The canonical code of `n` symbols' lengths: 0 complete, > 0 incomplete (codes left over), < 0 over-subscribed.
int Construct(Huffman& h, const short* length, int n) {
    for (int len = 0; len <= kMaxBits; ++len) h.count[len] = 0;
    for (int sym = 0; sym < n; ++sym) ++h.count[length[sym]];
    if (h.count[0] == n) return 0; // no codes: complete, but Decode fails on any input
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return left;
    }
    short offs[kMaxBits + 1];
    offs[1] = 0;
    for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = static_cast<short>(offs[len] + h.count[len]);
    for (int sym = 0; sym < n; ++sym)
        if (length[sym] != 0) h.symbol[offs[length[sym]]++] = static_cast<short>(sym);
    return left;
}

InflateStatus Stored(State& s) {
    s.bitBuf = 0; // to the byte boundary
    s.bitCount = 0;
    if (s.pos + 4 > s.size) return InflateStatus::Truncated;
    const unsigned len = s.in[s.pos] | (s.in[s.pos + 1] << 8);
    const unsigned nlen = s.in[s.pos + 2] | (s.in[s.pos + 3] << 8);
    s.pos += 4;
    if (len != (~nlen & 0xFFFFu)) return InflateStatus::Corrupt;
    if (s.pos + len > s.size) return InflateStatus::Truncated;
    if (s.out->size() + len > s.cap) return InflateStatus::TooBig;
    s.out->append(reinterpret_cast<const char*>(s.in + s.pos), len);
    s.pos += len;
    return InflateStatus::Ok;
}

InflateStatus Codes(State& s, const Huffman& lencode, const Huffman& distcode) {
    static constexpr short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr short kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
                                            4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    std::string& out = *s.out;
    for (;;) {
        int symbol = Decode(s, lencode);
        if (symbol == -1) return InflateStatus::Truncated;
        if (symbol < 0) return InflateStatus::Corrupt;
        if (symbol < 256) {
            if (out.size() >= s.cap) return InflateStatus::TooBig;
            out.push_back(static_cast<char>(symbol));
            continue;
        }
        if (symbol == 256) return InflateStatus::Ok;
        symbol -= 257;
        if (symbol >= 29) return InflateStatus::Corrupt;
        const std::size_t len = static_cast<std::size_t>(kLenBase[symbol] + Bits(s, kLenExtra[symbol]));
        symbol = Decode(s, distcode);
        if (symbol == -1 || s.overrun) return InflateStatus::Truncated;
        if (symbol < 0 || symbol >= 30) return InflateStatus::Corrupt;
        const std::size_t dist = static_cast<std::size_t>(kDistBase[symbol] + Bits(s, kDistExtra[symbol]));
        if (s.overrun) return InflateStatus::Truncated;
        if (dist > out.size()) return InflateStatus::Corrupt;
        if (out.size() + len > s.cap) return InflateStatus::TooBig;
        // byte by byte: a copy may overlap what it writes (dist < len)
        std::size_t from = out.size() - dist;
        for (std::size_t k = 0; k < len; ++k) out.push_back(out[from++]);
    }
}

struct FixedTables {
    Huffman lencode, distcode;
    FixedTables() {
        short lengths[kFixedLitLen];
        int sym = 0;
        for (; sym < 144; ++sym) lengths[sym] = 8;
        for (; sym < 256; ++sym) lengths[sym] = 9;
        for (; sym < 280; ++sym) lengths[sym] = 7;
        for (; sym < kFixedLitLen; ++sym) lengths[sym] = 8;
        Construct(lencode, lengths, kFixedLitLen);
        for (sym = 0; sym < kMaxDist; ++sym) lengths[sym] = 5;
        Construct(distcode, lengths, kMaxDist);
    }
};

InflateStatus Fixed(State& s) {
    static const FixedTables tables; // built once, thread-safe (a function's static)
    return Codes(s, tables.lencode, tables.distcode);
}

InflateStatus Dynamic(State& s) {
    static constexpr short kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int nlen = Bits(s, 5) + 257;
    const int ndist = Bits(s, 5) + 1;
    const int ncode = Bits(s, 4) + 4;
    if (s.overrun) return InflateStatus::Truncated;
    if (nlen > kMaxLitLen || ndist > kMaxDist) return InflateStatus::Corrupt;
    short lengths[kMaxLitLen + kMaxDist];
    int index = 0;
    for (; index < ncode; ++index) lengths[kOrder[index]] = static_cast<short>(Bits(s, 3));
    for (; index < 19; ++index) lengths[kOrder[index]] = 0;
    if (s.overrun) return InflateStatus::Truncated;
    Huffman lencode, distcode;
    if (Construct(lencode, lengths, 19) != 0) return InflateStatus::Corrupt; // the code-length code must be complete
    index = 0;
    while (index < nlen + ndist) {
        int symbol = Decode(s, lencode);
        if (symbol == -1) return InflateStatus::Truncated;
        if (symbol < 0) return InflateStatus::Corrupt;
        if (symbol < 16) {
            lengths[index++] = static_cast<short>(symbol);
            continue;
        }
        short len = 0; // the length repeated
        if (symbol == 16) {
            if (index == 0) return InflateStatus::Corrupt; // nothing to repeat
            len = lengths[index - 1];
            symbol = 3 + Bits(s, 2);
        } else if (symbol == 17) {
            symbol = 3 + Bits(s, 3);
        } else {
            symbol = 11 + Bits(s, 7);
        }
        if (s.overrun) return InflateStatus::Truncated;
        if (index + symbol > nlen + ndist) return InflateStatus::Corrupt;
        while (symbol--) lengths[index++] = len;
    }
    if (lengths[256] == 0) return InflateStatus::Corrupt; // no end-of-block code
    int err = Construct(lencode, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) return InflateStatus::Corrupt; // incomplete only with one code
    err = Construct(distcode, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) return InflateStatus::Corrupt;
    return Codes(s, lencode, distcode);
}

} // namespace

const char* InflateStatusName(InflateStatus status) {
    switch (status) {
    case InflateStatus::Ok: return "ok";
    case InflateStatus::Truncated: return "truncated";
    case InflateStatus::Corrupt: return "corrupt";
    case InflateStatus::TooBig: return "too big";
    }
    return "?";
}

InflateStatus InflateRaw(const void* data, std::size_t size, std::size_t cap, std::string& out, std::size_t* consumed) {
    out.clear();
    State s;
    s.in = static_cast<const std::uint8_t*>(data);
    s.size = data ? size : 0;
    s.out = &out;
    s.cap = cap;
    InflateStatus status = InflateStatus::Ok;
    int last = 0;
    do {
        last = Bits(s, 1);
        const int type = Bits(s, 2);
        if (s.overrun) return InflateStatus::Truncated;
        if (type == 0) status = Stored(s);
        else if (type == 1) status = Fixed(s);
        else if (type == 2) status = Dynamic(s);
        else status = InflateStatus::Corrupt;
        if (status == InflateStatus::Ok && s.overrun) status = InflateStatus::Truncated;
    } while (status == InflateStatus::Ok && !last);
    if (consumed) *consumed = s.pos; // the bits left in bitBuf belong to the last byte read
    return status;
}

InflateStatus InflateZlib(const void* data, std::size_t size, std::size_t cap, std::string& out) {
    out.clear();
    const auto* in = static_cast<const std::uint8_t*>(data);
    if (!in || size < 2) return InflateStatus::Truncated;
    const unsigned cmf = in[0], flg = in[1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20) != 0) return InflateStatus::Corrupt;
    std::size_t consumed = 0;
    const InflateStatus status = InflateRaw(in + 2, size - 2, cap, out, &consumed);
    if (status != InflateStatus::Ok) return status;
    const std::size_t at = 2 + consumed;
    if (at + 4 > size) return InflateStatus::Truncated;
    const std::uint32_t want = (static_cast<std::uint32_t>(in[at]) << 24) | (static_cast<std::uint32_t>(in[at + 1]) << 16) |
                               (static_cast<std::uint32_t>(in[at + 2]) << 8) | in[at + 3];
    return Adler32(out.data(), out.size()) == want ? InflateStatus::Ok : InflateStatus::Corrupt;
}

std::uint32_t Adler32(const void* data, std::size_t size, std::uint32_t start) {
    constexpr std::uint32_t kMod = 65521;
    const auto* p = static_cast<const std::uint8_t*>(data);
    std::uint32_t a = start & 0xFFFF, b = start >> 16;
    while (size > 0) {
        const std::size_t n = size < 5552 ? size : 5552; // the most bytes before b can overflow
        for (std::size_t i = 0; i < n; ++i) {
            a += p[i];
            b += a;
        }
        a %= kMod;
        b %= kMod;
        p += n;
        size -= n;
    }
    return (b << 16) | a;
}

} // namespace rr::game
