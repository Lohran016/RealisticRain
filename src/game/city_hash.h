#pragma once
// CityHash64 (Google's CityHash v1.0.3, the 64-bit hash without a seed): the key of every path in the game's HashFS
// archives (hash method "CITY"). The game hashes the path as written, without a leading slash ("def/vehicle/truck").

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rr::game {

std::uint64_t CityHash64(const void* data, std::size_t size);
inline std::uint64_t CityHash64(std::string_view text) { return CityHash64(text.data(), text.size()); }

} // namespace rr::game
