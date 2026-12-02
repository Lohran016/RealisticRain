#pragma once
// Byte-pattern ("AOB") scanning used to locate game functions/globals in a version-tolerant way.
// Pattern syntax: hex bytes separated by spaces, "?" or "??" = wildcard. Example: "48 8B 0D ?? ?? ?? ?? 84 C0".

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace rr {

struct BytePattern {
    std::vector<std::int16_t> bytes; // 0..255 or -1 for wildcard
    std::size_t Size() const { return bytes.size(); }
};

std::optional<BytePattern> ParseBytePattern(std::string_view text);

// Returns offsets of up to maxHits matches inside [data, data+size).
std::vector<std::size_t> FindPattern(const std::uint8_t* data, std::size_t size, const BytePattern& pattern, std::size_t maxHits = 16);

// Target of a RIP-relative operand: address of the next instruction + signed 32-bit displacement.
inline std::uintptr_t ResolveRipRelative(const std::uint8_t* instruction, int displacementOffset, int instructionLength) {
    std::int32_t disp;
    const std::uint8_t* p = instruction + displacementOffset;
    disp = static_cast<std::int32_t>(static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                                     (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24));
    return reinterpret_cast<std::uintptr_t>(instruction) + static_cast<std::uintptr_t>(instructionLength) +
           static_cast<std::uintptr_t>(static_cast<std::intptr_t>(disp));
}

inline std::int32_t ReadI32(const std::uint8_t* p) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                                     (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24));
}

} // namespace rr
