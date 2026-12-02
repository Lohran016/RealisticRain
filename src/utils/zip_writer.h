#pragma once
// A ZIP archive of a few files, stored without compression (the diagnostic pack a player sends: the log, the settings, the
// recordings - text of a few megabytes at most). No library: the format's stored entries are headers, the bytes and a CRC-32.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rr {

struct ZipEntry {
    std::string name; // the path inside the archive, '/' separated (UTF-8)
    std::string data; // the file's bytes
};

// The CRC-32 the ZIP format uses (IEEE 802.3, reflected, as zlib's crc32).
std::uint32_t Crc32(std::string_view data);

// The archive's bytes. dosTime/dosDate: the entries' modification time in MS-DOS form (date bits 15-9 year since 1980, 8-5
// month, 4-0 day; time 15-11 hour, 10-5 minute, 4-0 seconds / 2).
std::string BuildZip(const std::vector<ZipEntry>& entries, std::uint16_t dosTime = 0, std::uint16_t dosDate = (1u << 5) | 1u);

} // namespace rr
