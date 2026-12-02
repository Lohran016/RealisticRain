#include "game/game_cfg.h"

#include <cstdlib>

namespace rr::game {
namespace {

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

} // namespace

std::optional<std::string> CfgValue(std::string_view text, std::string_view name) {
    std::optional<std::string> found;
    while (!text.empty()) {
        const std::size_t eol = text.find('\n');
        std::string_view line = Trim(text.substr(0, eol));
        text = eol == std::string_view::npos ? std::string_view() : text.substr(eol + 1);
        constexpr std::string_view kSet = "uset ";
        if (line.substr(0, kSet.size()) != kSet) continue;
        line = Trim(line.substr(kSet.size()));
        const std::size_t space = line.find_first_of(" \t");
        if (space == std::string_view::npos || line.substr(0, space) != name) continue;
        std::string_view value = Trim(line.substr(space));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        found = std::string(value);
    }
    return found;
}

std::optional<bool> CfgDeveloperEnabled(std::string_view text) {
    const std::optional<std::string> v = CfgValue(text, "g_developer");
    if (!v || v->empty()) return std::nullopt;
    char* end = nullptr;
    const long n = std::strtol(v->c_str(), &end, 10);
    if (end == v->c_str() || *end != '\0') return std::nullopt;
    return n > 0;
}

} // namespace rr::game
