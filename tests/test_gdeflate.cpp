#include "test_framework.h"

#include <cstdint>
#include <string>
#include <vector>

#include "game/gdeflate.h"
#include "gdeflate_encoder.h"

using namespace rr::game;
using namespace rrtest;

namespace {

struct Rng {
    std::uint32_t s = 2463534242u;
    std::uint32_t Next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
};

// The page bytes in a buffer of exactly their size (an out-of-bounds read would be next to the end of a heap block).
GDeflateStatus Page(const std::string& packed, std::size_t maxOut, std::string& out) {
    const std::vector<std::uint8_t> exact(packed.begin(), packed.end());
    return GDeflatePage(exact.data(), exact.size(), maxOut, out);
}

std::string Varied(std::size_t n) {
    std::string s;
    for (std::size_t i = 0; i < n; ++i) s.push_back(static_cast<char>((i * 37 + (i >> 3) * 11 + (i >> 7)) & 0xFF));
    return s;
}

std::vector<GTok> RandomLiterals(Rng& rng, std::size_t n) {
    std::vector<GTok> t;
    for (std::size_t i = 0; i < n; ++i) t.push_back(Lit(static_cast<std::uint8_t>(rng.Next() >> 11)));
    return t;
}

// 300 literals and matches of every kind of length and distance that fits.
std::vector<GTok> SmallMix(Rng& rng) {
    std::vector<GTok> t = RandomLiterals(rng, 300);
    t.push_back(Match(3, 1));
    t.push_back(Match(258, 100));
    t.push_back(Match(100, 300));
    t.push_back(Match(5, 2));
    t.push_back(Lit(200));
    t.push_back(Match(31, 7));
    t.push_back(Match(227, 299));
    t.push_back(Match(4, 4));
    for (int i = 0; i < 40; ++i) t.push_back(Lit(static_cast<std::uint8_t>(i * 7)));
    t.push_back(Match(18, 33));
    return t;
}

} // namespace

RR_TEST(GDeflateStoredBlocks) {
    const std::string data = Varied(1000);
    {
        GEnc e;
        StoredBlock(e, data, true);
        std::string out;
        RR_CHECK(Page(e.Finish(), 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, data);
    }
    {
        // two blocks, the first not final; and appended to what `out` already holds
        GEnc e;
        StoredBlock(e, data.substr(0, 400), false);
        StoredBlock(e, data.substr(400), true);
        std::string out = "head";
        RR_CHECK(Page(e.Finish(), 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, "head" + data);
    }
    {
        GEnc e;
        StoredBlock(e, "", true);
        std::string out;
        RR_CHECK(Page(e.Finish(), 100, out) == GDeflateStatus::Ok);
        RR_CHECK(out.empty());
    }
}

RR_TEST(GDeflateStaticBlock) {
    Rng rng;
    const std::vector<GTok> toks = SmallMix(rng);
    const std::string expect = ExpandTokens(toks);
    for (const bool force : {false, true}) {
        GEnc e;
        StaticBlock(e, toks, true, force);
        std::string out;
        RR_CHECK(Page(e.Finish(), 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, expect);
    }
}

RR_TEST(GDeflateLongMatchAndFarOffsets) {
    Rng rng;
    std::vector<GTok> toks = RandomLiterals(rng, 60000);
    toks.push_back(Match(100, 50000));  // offset slot 31 (49153 and up)
    toks.push_back(Match(100, 35000));  // offset slot 30 (32769 and up)
    toks.push_back(Match(1000, 1));     // length symbol 285: 3 + 16 extra bits
    toks.push_back(Match(300, 7));      // longer than 258, overlapping its own source
    toks.push_back(Match(3, 61000));    // far in slot 31
    const std::string expect = ExpandTokens(toks);
    RR_CHECK(expect.size() < 65536);
    GEnc e;
    StaticBlock(e, toks, true);
    const std::string packed = e.Finish();
    std::string out;
    RR_CHECK(Page(packed, 65536, out) == GDeflateStatus::Ok);
    RR_CHECK_EQ(out, expect);
    // the same page with the output cap one byte short
    out.clear();
    RR_CHECK(Page(packed, expect.size() - 1, out) == GDeflateStatus::TooLarge);
    RR_CHECK(out.empty());
}

RR_TEST(GDeflateDynamicBlocks) {
    Rng rng;
    // the static code's lengths through a precode of symbols 0..15 only
    {
        const std::vector<GTok> toks = SmallMix(rng);
        GEnc e;
        DynamicBlock(e, toks, StaticLitLens(), StaticDistLens(), true, false);
        std::string out;
        RR_CHECK(Page(e.Finish(), 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, ExpandTokens(toks));
    }
    // a small code sent with repeat symbols: 18 (long zero runs), 17 (a short one) and 16 (a repeated length)
    {
        std::vector<int> lit(260, 0), dist = {1, 1};
        lit[65] = 2;
        lit[69] = 2;
        for (int s = 256; s <= 259; ++s) lit[static_cast<std::size_t>(s)] = 3; // end of block, lengths 3, 4, 5
        std::vector<GTok> toks;
        const std::uint8_t pick[2] = {65, 69};
        for (int i = 0; i < 200; ++i) toks.push_back(Lit(pick[(rng.Next() >> 9) & 1]));
        toks.push_back(Match(3, 1));
        toks.push_back(Match(5, 2));
        toks.push_back(Lit(65));
        toks.push_back(Match(4, 2));
        toks.push_back(Match(5, 1));
        const std::string expect = ExpandTokens(toks);
        GEnc e;
        DynamicBlock(e, toks, lit, dist, true, true);
        std::string out;
        RR_CHECK(Page(e.Finish(), 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, expect);
    }
    // a stored block, a dynamic one and a static one in a row
    {
        const std::string head = Varied(50);
        std::vector<GTok> toks;
        for (const char c : head) toks.push_back(Lit(static_cast<std::uint8_t>(c)));
        toks.push_back(Match(20, 50));
        GEnc e;
        StoredBlock(e, head, false);
        DynamicBlock(e, toks, StaticLitLens(), StaticDistLens(), false, true);
        StaticBlock(e, toks, true);
        // each later block's matches reach back into the output of the earlier ones
        const std::string a = ExpandTokens(toks);
        std::string out;
        RR_CHECK(Page(e.Finish(), 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out.size(), head.size() + 2 * a.size());
        RR_CHECK_EQ(out.substr(0, head.size()), head);
        RR_CHECK_EQ(out.substr(head.size(), a.size()), a);
        RR_CHECK_EQ(out.substr(head.size() + a.size()), a);
    }
}

RR_TEST(GDeflateTileStreams) {
    // two tiles: a whole one and a short one
    std::string data = Varied(65536 + 5000);
    const std::string packed = EncodeTileStream(data);
    std::string out;
    RR_CHECK(GDeflateDecompress(packed.data(), packed.size(), data.size(), out) == GDeflateStatus::Ok);
    RR_CHECK_EQ(out, data);
    // appended to what is there
    out = "x";
    RR_CHECK(GDeflateDecompress(packed.data(), packed.size(), data.size(), out) == GDeflateStatus::Ok);
    RR_CHECK_EQ(out, "x" + data);
    // a size that is not the stream's
    out.clear();
    RR_CHECK(GDeflateDecompress(packed.data(), packed.size(), data.size() - 1, out) == GDeflateStatus::BadData);
    RR_CHECK(out.empty());
    RR_CHECK(GDeflateDecompress(packed.data(), packed.size(), data.size() + 1, out) == GDeflateStatus::BadData);
    RR_CHECK(GDeflateDecompress(packed.data(), packed.size(), (64u << 20) + 1, out) == GDeflateStatus::TooLarge);
    // one whole tile (a last size of 0 means 65536), a short one, three tiles
    for (const std::size_t n : {std::size_t(65536), std::size_t(100), std::size_t(1), std::size_t(3 * 65536), std::size_t(2 * 65536 + 77)}) {
        const std::string d = Varied(n);
        const std::string p = EncodeTileStream(d);
        out.clear();
        RR_CHECK(GDeflateDecompress(p.data(), p.size(), d.size(), out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, d);
    }
    // headers that are not a tile stream
    std::string bad = packed;
    bad[0] = 5;
    RR_CHECK(GDeflateDecompress(bad.data(), bad.size(), data.size(), out) == GDeflateStatus::BadHeader);
    bad = packed;
    bad[1] = 0;
    RR_CHECK(GDeflateDecompress(bad.data(), bad.size(), data.size(), out) == GDeflateStatus::BadHeader);
    bad = packed;
    bad[4] = 2; // tile size index 2
    RR_CHECK(GDeflateDecompress(bad.data(), bad.size(), data.size(), out) == GDeflateStatus::BadHeader);
    bad = packed;
    bad[2] = 0;
    bad[3] = 0; // no tiles
    RR_CHECK(GDeflateDecompress(bad.data(), bad.size(), data.size(), out) == GDeflateStatus::BadHeader);
    RR_CHECK(GDeflateDecompress(packed.data(), 7, data.size(), out) == GDeflateStatus::BadHeader);
    RR_CHECK(GDeflateDecompress(nullptr, 0, 10, out) == GDeflateStatus::BadHeader);
    bad = packed;
    bad[8 + 4] = static_cast<char>(0xFF); // the second tile starts past the data
    bad[8 + 5] = static_cast<char>(0xFF);
    RR_CHECK(GDeflateDecompress(bad.data(), bad.size(), data.size(), out) == GDeflateStatus::BadHeader);
    // a tile count whose table does not fit
    out.clear();
    bad = packed.substr(0, 20);
    bad[2] = static_cast<char>(0xFF);
    bad[3] = static_cast<char>(0xFF);
    RR_CHECK(GDeflateDecompress(bad.data(), bad.size(), data.size(), out) == GDeflateStatus::BadHeader);
    RR_CHECK(out.empty());
}

RR_TEST(GDeflateTruncatedAndCorrupt) {
    Rng rng;
    const std::vector<GTok> toks = SmallMix(rng);
    GEnc e;
    StaticBlock(e, toks, true);
    const std::string packed = e.Finish();
    const std::string expect = ExpandTokens(toks);
    {
        std::string out;
        RR_CHECK(Page(packed, 65536, out) == GDeflateStatus::Ok);
        RR_CHECK_EQ(out, expect);
    }
    // cut short: half the data cannot decode; a cut of any length never reads outside, never passes the cap
    for (std::size_t cut = 0; cut < packed.size(); cut += 3) {
        std::string out = "keep";
        const GDeflateStatus st = Page(packed.substr(0, cut), 65536, out);
        if (cut <= packed.size() / 2) RR_CHECK(st != GDeflateStatus::Ok);
        if (st != GDeflateStatus::Ok) RR_CHECK_EQ(out, "keep"); // left as it was
        else RR_CHECK(out.size() <= 4 + 65536);
    }
    {
        std::string none;
        RR_CHECK(GDeflatePage(nullptr, 0, 100, none) != GDeflateStatus::Ok);
        RR_CHECK(GDeflatePage(nullptr, 16, 100, none) != GDeflateStatus::Ok);
    }
    // pseudo-random corruptions of valid pages (a static one, a dynamic one, a stored one)
    GEnc d;
    DynamicBlock(d, toks, StaticLitLens(), StaticDistLens(), true, true);
    GEnc s;
    StoredBlock(s, Varied(500), true);
    const std::string pages[3] = {packed, d.Finish(), s.Finish()};
    int refused = 0, total = 0;
    for (int round = 0; round < 900; ++round) {
        std::string p = pages[round % 3];
        const int hits = 1 + static_cast<int>(rng.Next() % 4);
        for (int k = 0; k < hits; ++k) p[rng.Next() % p.size()] = static_cast<char>(rng.Next() >> 7);
        if (round % 7 == 0) p.resize(rng.Next() % p.size());
        const std::size_t cap = (round % 2) ? 65536 : 700;
        std::string out;
        const GDeflateStatus st = Page(p, cap, out);
        RR_CHECK(out.size() <= cap);
        if (st != GDeflateStatus::Ok) RR_CHECK(out.empty());
        refused += st != GDeflateStatus::Ok ? 1 : 0;
        ++total;
    }
    RR_CHECK(refused > 0 && refused < total);
    // random bytes of random lengths
    for (int round = 0; round < 300; ++round) {
        std::string p(rng.Next() % 600, '\0');
        for (char& c : p) c = static_cast<char>(rng.Next() >> 9);
        std::string out;
        (void)Page(p, 5000, out);
        RR_CHECK(out.size() <= 5000);
    }
    // corrupted tile streams
    const std::string data = Varied(65536 + 3000);
    const std::string tiles = EncodeTileStream(data);
    for (int round = 0; round < 300; ++round) {
        std::string p = tiles;
        const int hits = 1 + static_cast<int>(rng.Next() % 4);
        for (int k = 0; k < hits; ++k) p[rng.Next() % (round % 2 ? p.size() : 64)] = static_cast<char>(rng.Next() >> 7);
        std::string out;
        const std::vector<std::uint8_t> exact(p.begin(), p.end());
        const GDeflateStatus st = GDeflateDecompress(exact.data(), exact.size(), data.size(), out);
        RR_CHECK(st != GDeflateStatus::Ok || out.size() == data.size());
        if (st != GDeflateStatus::Ok) RR_CHECK(out.empty());
    }
}
