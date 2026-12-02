#pragma once
// Deflate (RFC 1951) and zlib (RFC 1950) decompression for the files inside the game's mod archives: ZIP entries (method 8),
// HashFS entries and tables (zlib). Windows offers no raw deflate decoder (its Compression API frames MSZIP), and no third-party
// library is in the build, so this is a small decoder in the manner of zlib's puff.c: canonical Huffman codes decoded a bit at a
// time, every read bounds-checked, the output capped. No exceptions, no allocation beyond the output.
// Speed is that of puff (tens of MB/s): enough for the .sii text and the archive tables it is used for.

#include <cstddef>
#include <cstdint>
#include <string>

namespace rr::game {

enum class InflateStatus {
    Ok,
    Truncated, // the input ended inside the stream
    Corrupt,   // an invalid block, code or distance, a bad zlib header or checksum
    TooBig,    // the output would pass the cap
};

const char* InflateStatusName(InflateStatus status);

// Raw deflate: `out` receives the bytes (at most `cap`); `consumed` (optional) the input bytes the stream took, rounded up to a
// whole byte.
InflateStatus InflateRaw(const void* data, std::size_t size, std::size_t cap, std::string& out, std::size_t* consumed = nullptr);

// zlib: the two header bytes, the deflate stream and the Adler-32 of the output, which is checked.
InflateStatus InflateZlib(const void* data, std::size_t size, std::size_t cap, std::string& out);

std::uint32_t Adler32(const void* data, std::size_t size, std::uint32_t start = 1);

} // namespace rr::game
