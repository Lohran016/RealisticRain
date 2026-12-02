#include "game/mod_archive.h"

#include <cstring>

namespace rr::game {

ByteSource MemorySource(std::shared_ptr<const std::string> bytes) {
    ByteSource src;
    src.size = bytes ? bytes->size() : 0;
    src.read = [bytes](std::uint64_t offset, void* dst, std::size_t size) {
        if (!bytes || offset > bytes->size() || size > bytes->size() - offset) return false;
        if (size) std::memcpy(dst, bytes->data() + offset, size);
        return true;
    };
    return src;
}

const char* ReadStatusName(ReadStatus status) {
    switch (status) {
    case ReadStatus::Ok: return "ok";
    case ReadStatus::Missing: return "missing";
    case ReadStatus::TooBig: return "too big";
    case ReadStatus::Unsupported: return "unsupported";
    case ReadStatus::Corrupt: return "corrupt";
    }
    return "?";
}

std::string NormalizeArchivePath(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    std::size_t i = 0;
    while (i < path.size()) {
        std::size_t j = i;
        while (j < path.size() && path[j] != '/' && path[j] != '\\') ++j;
        const std::string_view part = path.substr(i, j - i);
        if (!part.empty() && part != ".") {
            if (!out.empty()) out.push_back('/');
            out.append(part);
        }
        i = j + 1;
    }
    return out;
}

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string JoinArchivePath(std::string_view dir, std::string_view name) {
    if (dir.empty()) return std::string(name);
    std::string out(dir);
    out.push_back('/');
    out.append(name);
    return out;
}

} // namespace rr::game
