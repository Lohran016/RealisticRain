#include "utils/zip_writer.h"

#include <array>

namespace rr {
namespace {

const std::array<std::uint32_t, 256>& CrcTable() {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    return table;
}

void Put16(std::string& out, std::uint32_t v) {
    out += static_cast<char>(v & 0xFFu);
    out += static_cast<char>((v >> 8) & 0xFFu);
}

void Put32(std::string& out, std::uint32_t v) {
    Put16(out, v & 0xFFFFu);
    Put16(out, (v >> 16) & 0xFFFFu);
}

} // namespace

std::uint32_t Crc32(std::string_view data) {
    const auto& t = CrcTable();
    std::uint32_t c = 0xFFFFFFFFu;
    for (const char ch : data) c = t[(c ^ static_cast<unsigned char>(ch)) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::string BuildZip(const std::vector<ZipEntry>& entries, std::uint16_t dosTime, std::uint16_t dosDate) {
    std::string out, central;
    constexpr std::uint32_t kUtf8Names = 0x0800; // general purpose flag bit 11: the names are UTF-8
    for (const ZipEntry& e : entries) {
        const std::uint32_t offset = static_cast<std::uint32_t>(out.size());
        const std::uint32_t crc = Crc32(e.data);
        const auto size = static_cast<std::uint32_t>(e.data.size());
        const auto nameLen = static_cast<std::uint32_t>(e.name.size());
        // Local file header.
        Put32(out, 0x04034B50u);
        Put16(out, 20); // version needed: 2.0
        Put16(out, kUtf8Names);
        Put16(out, 0); // method: stored
        Put16(out, dosTime);
        Put16(out, dosDate);
        Put32(out, crc);
        Put32(out, size); // compressed
        Put32(out, size); // uncompressed
        Put16(out, nameLen);
        Put16(out, 0); // extra field length
        out += e.name;
        out += e.data;
        // Its central directory entry.
        Put32(central, 0x02014B50u);
        Put16(central, 20); // version made by
        Put16(central, 20); // version needed
        Put16(central, kUtf8Names);
        Put16(central, 0);
        Put16(central, dosTime);
        Put16(central, dosDate);
        Put32(central, crc);
        Put32(central, size);
        Put32(central, size);
        Put16(central, nameLen);
        Put16(central, 0); // extra
        Put16(central, 0); // comment
        Put16(central, 0); // disk number start
        Put16(central, 0); // internal attributes
        Put32(central, 0); // external attributes
        Put32(central, offset);
        central += e.name;
    }
    const std::uint32_t centralOffset = static_cast<std::uint32_t>(out.size());
    out += central;
    // End of central directory.
    Put32(out, 0x06054B50u);
    Put16(out, 0); // this disk
    Put16(out, 0); // the central directory's disk
    Put16(out, static_cast<std::uint32_t>(entries.size()));
    Put16(out, static_cast<std::uint32_t>(entries.size()));
    Put32(out, static_cast<std::uint32_t>(central.size()));
    Put32(out, centralOffset);
    Put16(out, 0); // comment length
    return out;
}

} // namespace rr
