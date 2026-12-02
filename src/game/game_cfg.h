#pragma once
// A value of the game's config.cfg ("uset g_developer "1""): the developer tools' hint that the 'cheat' command, which the game
// only runs while g_developer is above 0, will do nothing. The file is written when the game ends, so it says what the last
// session left, not what the running game holds.

#include <optional>
#include <string>
#include <string_view>

namespace rr::game {

// The value of `uset <name> "<value>"` (the last such line; quotes dropped); nullopt when the file has none.
std::optional<std::string> CfgValue(std::string_view cfgText, std::string_view name);

// g_developer above 0 as the file says; nullopt when it does not say (or not a number).
std::optional<bool> CfgDeveloperEnabled(std::string_view cfgText);

} // namespace rr::game
