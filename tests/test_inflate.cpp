#include "test_framework.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "game/inflate.h"
#include "mod_archive_builders.h"

using namespace rr::game;

namespace {

// Streams written by Python's zlib (compressobj with wbits -15: raw deflate) from the texts below.
// A stored block (level 0).
const std::uint8_t kStored[] = {
    0x01, 0x1b, 0x00, 0xe4, 0xff, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20, 0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x3a, 0x20, 0x6b,
    0x65, 0x70, 0x74, 0x20, 0x61, 0x73, 0x20, 0x69, 0x74, 0x20, 0x69, 0x73,
};
const char kStoredText[] = "stored block: kept as it is";

// A fixed-Huffman block with back references (strategy Z_FIXED).
const std::uint8_t kFixed[] = {
    0x4b, 0x4c, 0x4a, 0x4e, 0x44, 0x42, 0x0a, 0xe5, 0x99, 0x05, 0xa9, 0x45, 0x28, 0x64, 0x5a, 0x66, 0x45, 0x6a, 0x8a, 0x42,
    0x46, 0x69, 0x5a, 0x5a, 0x6e, 0x62, 0x9e, 0x42, 0x72, 0x7e, 0x4a, 0x6a, 0x31, 0x00,
};
const char kFixedText[] = "abcabcabcabcabc wiper wiper wiper fixed huffman codes";

// A dynamic-Huffman block (level 9) of DynamicText(): 1225 bytes in 159.
const std::uint8_t kDynamic[] = {
    0xa5, 0xd4, 0x4d, 0x0a, 0xc3, 0x20, 0x10, 0x05, 0xe0, 0x75, 0x3d, 0x85, 0xe4, 0x00, 0x31, 0xc6, 0xfc, 0x5f, 0x46, 0x44,
    0x2d, 0x09, 0x6d, 0x49, 0x88, 0x46, 0x28, 0xa5, 0x77, 0x2f, 0x25, 0xdb, 0x32, 0xc2, 0xeb, 0x6e, 0x36, 0xf3, 0x21, 0xf8,
    0xde, 0x24, 0x3f, 0x2f, 0xf6, 0xee, 0xb5, 0xb1, 0xd6, 0x87, 0xb0, 0xee, 0x4f, 0x3e, 0xf1, 0x32, 0x56, 0xe5, 0x66, 0xf6,
    0xc8, 0x5f, 0xec, 0xe2, 0x4c, 0x34, 0x7a, 0x33, 0x71, 0x9e, 0x78, 0x21, 0x9c, 0xbf, 0x8a, 0x74, 0x2e, 0x88, 0xb8, 0x1f,
    0xf6, 0x26, 0x1e, 0xab, 0xd3, 0xe7, 0xf4, 0x5d, 0xd0, 0x55, 0x19, 0x96, 0xa5, 0x60, 0x6f, 0x96, 0x7e, 0xb2, 0x12, 0x64,
    0x7b, 0x9a, 0xad, 0x41, 0x56, 0xd2, 0xac, 0x02, 0xd9, 0x81, 0x66, 0x1b, 0x90, 0xad, 0x69, 0xb6, 0x05, 0xd9, 0x91, 0x66,
    0x3b, 0x90, 0x55, 0x34, 0xdb, 0xa3, 0x5f, 0x96, 0x49, 0xd8, 0x00, 0xba, 0x0d, 0xcd, 0x8e, 0xe8, 0x73, 0x33, 0x11, 0x93,
    0x68, 0xd1, 0xda, 0x8c, 0x8b, 0x36, 0x4d, 0x66, 0x52, 0x26, 0xd1, 0xae, 0x75, 0x19, 0x57, 0xfd, 0x7b, 0x71, 0x3e,
};

// The same text as a zlib stream (zlib.compress level 9): header 78 DA, Adler-32 ad12ab34.
const std::uint8_t kZlib[] = {
    0x78, 0xda, 0xa5, 0xd4, 0x4d, 0x0a, 0xc3, 0x20, 0x10, 0x05, 0xe0, 0x75, 0x3d, 0x85, 0xe4, 0x00, 0x31, 0xc6, 0xfc, 0x5f,
    0x46, 0x44, 0x2d, 0x09, 0x6d, 0x49, 0x88, 0x46, 0x28, 0xa5, 0x77, 0x2f, 0x25, 0xdb, 0x32, 0xc2, 0xeb, 0x6e, 0x36, 0xf3,
    0x21, 0xf8, 0xde, 0x24, 0x3f, 0x2f, 0xf6, 0xee, 0xb5, 0xb1, 0xd6, 0x87, 0xb0, 0xee, 0x4f, 0x3e, 0xf1, 0x32, 0x56, 0xe5,
    0x66, 0xf6, 0xc8, 0x5f, 0xec, 0xe2, 0x4c, 0x34, 0x7a, 0x33, 0x71, 0x9e, 0x78, 0x21, 0x9c, 0xbf, 0x8a, 0x74, 0x2e, 0x88,
    0xb8, 0x1f, 0xf6, 0x26, 0x1e, 0xab, 0xd3, 0xe7, 0xf4, 0x5d, 0xd0, 0x55, 0x19, 0x96, 0xa5, 0x60, 0x6f, 0x96, 0x7e, 0xb2,
    0x12, 0x64, 0x7b, 0x9a, 0xad, 0x41, 0x56, 0xd2, 0xac, 0x02, 0xd9, 0x81, 0x66, 0x1b, 0x90, 0xad, 0x69, 0xb6, 0x05, 0xd9,
    0x91, 0x66, 0x3b, 0x90, 0x55, 0x34, 0xdb, 0xa3, 0x5f, 0x96, 0x49, 0xd8, 0x00, 0xba, 0x0d, 0xcd, 0x8e, 0xe8, 0x73, 0x33,
    0x11, 0x93, 0x68, 0xd1, 0xda, 0x8c, 0x8b, 0x36, 0x4d, 0x66, 0x52, 0x26, 0xd1, 0xae, 0x75, 0x19, 0x57, 0xfd, 0x7b, 0x71,
    0x3e, 0xad, 0x12, 0xab, 0x34,
};

std::string DynamicText() {
    std::string text;
    char line[160];
    for (int i = 0; i < 14; ++i) {
        std::snprintf(line, sizeof(line), "vehicle_accessory : .t%d.part {\n\tdata_path: \"/def/vehicle/truck/mod_truck/part_%d.sii\"\n}\n", i,
                      i * 7 % 13);
        text += line;
    }
    return text;
}

} // namespace

RR_TEST(Inflate_StoredFixedAndDynamicBlocks) {
    std::string out;
    std::size_t used = 0;
    RR_CHECK(InflateRaw(kStored, sizeof(kStored), 1 << 20, out, &used) == InflateStatus::Ok);
    RR_CHECK_EQ(out, std::string(kStoredText));
    RR_CHECK_EQ(used, sizeof(kStored));
    RR_CHECK(InflateRaw(kFixed, sizeof(kFixed), 1 << 20, out, &used) == InflateStatus::Ok);
    RR_CHECK_EQ(out, std::string(kFixedText));
    RR_CHECK_EQ(used, sizeof(kFixed));
    const std::string dyn = DynamicText();
    RR_CHECK_EQ(dyn.size(), std::size_t{1225});
    RR_CHECK(InflateRaw(kDynamic, sizeof(kDynamic), 1 << 20, out, &used) == InflateStatus::Ok);
    RR_CHECK_EQ(out, dyn);
    RR_CHECK_EQ(used, sizeof(kDynamic));
}

RR_TEST(Inflate_ZlibChecksAdler) {
    const std::string dyn = DynamicText();
    RR_CHECK_EQ(Adler32(dyn.data(), dyn.size()), 0xad12ab34u);
    std::string out;
    RR_CHECK(InflateZlib(kZlib, sizeof(kZlib), 1 << 20, out) == InflateStatus::Ok);
    RR_CHECK_EQ(out, dyn);
    std::string bad(reinterpret_cast<const char*>(kZlib), sizeof(kZlib));
    bad.back() = static_cast<char>(bad.back() ^ 1); // the checksum
    RR_CHECK(InflateZlib(bad.data(), bad.size(), 1 << 20, out) == InflateStatus::Corrupt);
    bad = std::string(reinterpret_cast<const char*>(kZlib), sizeof(kZlib));
    bad[1] = static_cast<char>(0xDB); // header check (CMF * 256 + FLG) % 31 fails
    RR_CHECK(InflateZlib(bad.data(), bad.size(), 1 << 20, out) == InflateStatus::Corrupt);
    // the test writers' own streams
    for (const std::string& text : {std::string(), std::string("x"), dyn, std::string(70000, 'q')}) {
        const std::string a = rrtest::ZlibStored(text), b = rrtest::ZlibLiterals(text);
        RR_CHECK(InflateZlib(a.data(), a.size(), 1 << 20, out) == InflateStatus::Ok && out == text);
        RR_CHECK(InflateZlib(b.data(), b.size(), 1 << 20, out) == InflateStatus::Ok && out == text);
    }
}

// Cut, damaged or oversized input ends with a status, never reads or writes out of bounds.
RR_TEST(Inflate_TruncatedCorruptAndCapped) {
    std::string out;
    for (std::size_t n = 0; n < sizeof(kDynamic); ++n) RR_CHECK(InflateRaw(kDynamic, n, 1 << 20, out) != InflateStatus::Ok);
    for (std::size_t n = 0; n < sizeof(kZlib); ++n) RR_CHECK(InflateZlib(kZlib, n, 1 << 20, out) != InflateStatus::Ok);
    RR_CHECK(InflateRaw(kStored, 10, 1 << 20, out) == InflateStatus::Truncated);
    const std::uint8_t reserved[] = {0x07}; // last block, type 3
    RR_CHECK(InflateRaw(reserved, sizeof(reserved), 1 << 20, out) == InflateStatus::Corrupt);
    std::uint8_t badLen[sizeof(kStored)];
    std::memcpy(badLen, kStored, sizeof(kStored));
    badLen[3] ^= 0x01; // NLEN no longer the complement of LEN
    RR_CHECK(InflateRaw(badLen, sizeof(badLen), 1 << 20, out) == InflateStatus::Corrupt);
    const std::string dyn = DynamicText();
    RR_CHECK(InflateRaw(kDynamic, sizeof(kDynamic), dyn.size() - 1, out) == InflateStatus::TooBig);
    RR_CHECK(InflateRaw(kDynamic, sizeof(kDynamic), dyn.size(), out) == InflateStatus::Ok);
    RR_CHECK(InflateRaw(kStored, sizeof(kStored), 5, out) == InflateStatus::TooBig);
    // every single-bit flip of the dynamic stream: a status, and the output never past the cap
    int ok = 0, failed = 0;
    for (std::size_t i = 0; i < sizeof(kDynamic) * 8; ++i) {
        std::uint8_t copy[sizeof(kDynamic)];
        std::memcpy(copy, kDynamic, sizeof(kDynamic));
        copy[i / 8] ^= static_cast<std::uint8_t>(1u << (i % 8));
        const InflateStatus st = InflateRaw(copy, sizeof(copy), 4096, out);
        RR_CHECK(out.size() <= 4096);
        (st == InflateStatus::Ok ? ok : failed)++;
    }
    std::printf("    %d of %d bit flips rejected\n", failed, ok + failed);
    RR_CHECK(failed > 0);
    // a match reaching before the start of the output: 'a', then length 3 at distance 2
    rrtest::DeflateBits b;
    b.Put(1, 1);
    b.Put(1, 2);
    b.Literal('a');
    b.Code(1, 7); // length code 257: 3 bytes
    b.Code(1, 5); // distance code 1: 2 back
    b.Code(0, 7);
    const std::string tooFar = b.Finish();
    RR_CHECK(InflateRaw(tooFar.data(), tooFar.size(), 1 << 20, out) == InflateStatus::Corrupt);
    rrtest::DeflateBits c; // the same at distance 1: an overlapping copy, "aaaa"
    c.Put(1, 1);
    c.Put(1, 2);
    c.Literal('a');
    c.Code(1, 7);
    c.Code(0, 5);
    c.Code(0, 7);
    const std::string overlap = c.Finish();
    RR_CHECK(InflateRaw(overlap.data(), overlap.size(), 1 << 20, out) == InflateStatus::Ok);
    RR_CHECK_EQ(out, std::string("aaaa"));
}
