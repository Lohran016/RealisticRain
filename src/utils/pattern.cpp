#include "utils/pattern.h"

#include <cctype>
#include <cstring>

namespace rr {

std::optional<BytePattern> ParseBytePattern(std::string_view text) {
    BytePattern p;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= text.size()) break;
        size_t j = i;
        while (j < text.size() && !std::isspace(static_cast<unsigned char>(text[j]))) ++j;
        const std::string_view tok = text.substr(i, j - i);
        i = j;
        if (tok == "?" || tok == "??") {
            p.bytes.push_back(-1);
            continue;
        }
        if (tok.size() != 2) return std::nullopt;
        int v = 0;
        for (char c : tok) {
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return std::nullopt;
        }
        p.bytes.push_back(static_cast<std::int16_t>(v));
    }
    if (p.bytes.empty() || p.bytes[0] < 0) return std::nullopt; // first byte must be concrete (fast scan anchor)
    return p;
}

std::vector<std::size_t> FindPattern(const std::uint8_t* data, std::size_t size, const BytePattern& pattern, std::size_t maxHits) {
    std::vector<std::size_t> hits;
    const std::size_t n = pattern.Size();
    if (n == 0 || size < n) return hits;
    const auto first = static_cast<std::uint8_t>(pattern.bytes[0]);
    const std::uint8_t* p = data;
    const std::uint8_t* end = data + size - n + 1;
    while (p < end) {
        p = static_cast<const std::uint8_t*>(std::memchr(p, first, static_cast<std::size_t>(end - p)));
        if (!p) break;
        bool match = true;
        for (std::size_t k = 1; k < n; ++k) {
            const std::int16_t b = pattern.bytes[k];
            if (b >= 0 && p[k] != static_cast<std::uint8_t>(b)) {
                match = false;
                break;
            }
        }
        if (match) {
            hits.push_back(static_cast<std::size_t>(p - data));
            if (hits.size() >= maxHits) break;
        }
        ++p;
    }
    return hits;
}

} // namespace rr
