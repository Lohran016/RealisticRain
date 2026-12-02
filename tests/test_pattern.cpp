#include "test_framework.h"

#include "utils/pattern.h"

using namespace rr;

RR_TEST(Pattern_ParseAndWildcards) {
    auto p = ParseBytePattern("48 8B 0D ?? ?? ?? ?? 84 c0");
    RR_CHECK(p.has_value());
    RR_CHECK_EQ(p->Size(), size_t{9});
    RR_CHECK_EQ(p->bytes[3], std::int16_t{-1});
    RR_CHECK_EQ(p->bytes[8], std::int16_t{0xC0});
    RR_CHECK(!ParseBytePattern("?? 48").has_value());   // leading wildcard rejected
    RR_CHECK(!ParseBytePattern("4G").has_value());
    RR_CHECK(!ParseBytePattern("123").has_value());
    RR_CHECK(!ParseBytePattern("").has_value());
}

RR_TEST(Pattern_FindAllMatches) {
    const std::uint8_t data[] = {0x00, 0x48, 0x8B, 0x0D, 1, 2, 3, 4, 0x84, 0xC0, 0x48, 0x8B, 0x0D, 9, 9, 9, 9, 0x84, 0xC0, 0x48};
    auto p = *ParseBytePattern("48 8B 0D ? ? ? ? 84 C0");
    auto hits = FindPattern(data, sizeof(data), p);
    RR_CHECK_EQ(hits.size(), size_t{2});
    RR_CHECK_EQ(hits[0], size_t{1});
    RR_CHECK_EQ(hits[1], size_t{10});
    // Truncated match at the end is not reported.
    auto q = *ParseBytePattern("48 8B 0D 01");
    RR_CHECK_EQ(FindPattern(data, sizeof(data), q).size(), size_t{1});
    RR_CHECK_EQ(FindPattern(data, sizeof(data), p, 1).size(), size_t{1}); // maxHits honoured
}

RR_TEST(Pattern_RipRelative) {
    // mov rcx, [rip+0x10]  -> 48 8B 0D 10 00 00 00 ; target = next instruction + 0x10
    const std::uint8_t insn[] = {0x48, 0x8B, 0x0D, 0x10, 0x00, 0x00, 0x00};
    const auto target = ResolveRipRelative(insn, 3, 7);
    RR_CHECK_EQ(target, reinterpret_cast<std::uintptr_t>(insn) + 7 + 0x10);
    const std::uint8_t neg[] = {0xE8, 0xF0, 0xFF, 0xFF, 0xFF}; // call -16
    RR_CHECK_EQ(ResolveRipRelative(neg, 1, 5), reinterpret_cast<std::uintptr_t>(neg) + 5 - 16);
    RR_CHECK_EQ(ReadI32(neg + 1), -16);
}
