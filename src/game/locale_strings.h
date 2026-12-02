#pragma once
// The game's own names for its brands and models: the string tokens of a truck's data.sii ("@@brand_peterbilt@@",
// "@@series_peterbilt_389@@") are keys of the game's localization, which locale.scs keeps in locale/common.sui as
//     key[]: "brand_peterbilt"
//     val[]: "Peterbilt"
// pairs ("series_kenworth_t680_2022" -> "T680", "series_volvo_fh_2021" -> "FH5"). Read for the developer tools' list of the game's
// vehicles (game_vehicles.h) so the brand groups carry the names the game shows.

#include <string>
#include <string_view>
#include <unordered_map>

#include "game/mod_archive.h"

namespace rr::game {

struct LocaleStrings {
    std::unordered_map<std::string, std::string> text; // key -> value
    bool Empty() const { return text.empty(); }
};

// The key/val pairs of a localization .sui (a list of `key[]:` and `val[]:` lines; no SiiNunit wrapper needed; comments and
// @include lines are skipped). Returns the pairs found; a key without a following value is dropped.
std::size_t ParseLocaleSui(std::string_view text, LocaleStrings& out);

// locale/common.sui of a locale.scs, read at most `kMaxLocaleBytes`; false with `why` when it is not there or not readable.
constexpr std::size_t kMaxLocaleBytes = 1u << 20;
bool LoadLocaleStrings(ModArchive& localeArchive, LocaleStrings& out, std::string* why = nullptr);

// The text of a string token "@@key@@" ("" when `info` is no token or the key is not in `strings`).
std::string ResolveLocaleToken(std::string_view info, const LocaleStrings& strings);

} // namespace rr::game
