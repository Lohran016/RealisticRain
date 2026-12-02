#pragma once
// GDeflate decompression (DEFLATE over 32 interleaved bit streams) for the packed textures of the games' HashFS v2 archives
// (compression 3). A tile stream is a small header, a table of tile offsets and the tiles; every tile but the last inflates to
// 65536 bytes. Same rules as game/inflate.h: every read bounds-checked (words past the end read as zero, and a decode that needs
// more than a few of them is an error), the output capped, every loop bounded, no exceptions, no recursion: a damaged mod must
// never cost the game more than a refused texture.

#include <cstddef>
#include <cstdint>
#include <string>

namespace rr::game {

enum class GDeflateStatus {
    Ok,
    BadHeader, // not a tile stream, or its tile table does not fit the data
    BadData,   // an invalid block, code or distance, input ended early, or the output size differs from the one asked
    TooLarge,  // the output would pass the cap
};

const char* GDeflateStatusName(GDeflateStatus status);

// One page (tile): at most `maxOut` bytes appended to `out` (on a failure `out` is left as it was).
GDeflateStatus GDeflatePage(const std::uint8_t* data, std::size_t packed, std::size_t maxOut, std::string& out);

// A tile stream; `out` must come to exactly `size` bytes (else BadData) appended to it. A `size` over 64 MiB is TooLarge.
GDeflateStatus GDeflateDecompress(const void* data, std::size_t packed, std::size_t size, std::string& out);

} // namespace rr::game
