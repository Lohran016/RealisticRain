#include "utils/privacy.h"

#include <cctype>

namespace rr {
namespace {

char Fold(char c) {
    if (c == '/') return '\\';
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

// A character that can go on a folder's name (the match must not stop in the middle of one).
bool NameChar(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '_' || c == '-' || c == '.' || u >= 0x80;
}

} // namespace

std::string ReplaceUserProfile(std::string_view text, std::string_view profile) {
    while (!profile.empty() && (profile.back() == '\\' || profile.back() == '/')) profile.remove_suffix(1);
    if (profile.size() < 4 || text.size() < profile.size()) return std::string(text);
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        bool match = i + profile.size() <= text.size();
        for (std::size_t k = 0; match && k < profile.size(); ++k) match = Fold(text[i + k]) == Fold(profile[k]);
        if (match && i + profile.size() < text.size() && NameChar(text[i + profile.size()])) match = false;
        if (match) {
            out += "%USERPROFILE%";
            i += profile.size();
        } else {
            out += text[i++];
        }
    }
    return out;
}

} // namespace rr
