#include "game/locale_strings.h"

#include "game/sii.h"

namespace rr::game {
namespace {

bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

} // namespace

std::size_t ParseLocaleSui(std::string_view text, LocaleStrings& out) {
    // The same line reader as a unit's attributes: the pairs wrapped as one unit of a SiiNunit.
    std::string wrapped = "SiiNunit\n{\nlocalization_db : .strings\n{\n";
    wrapped.append(text);
    wrapped += "\n}\n}\n";
    std::vector<SiiUnit> units;
    if (!ParseSiiUnits(wrapped, units)) return 0;
    std::size_t pairs = 0;
    for (const SiiUnit& u : units) {
        const std::string* key = nullptr;
        for (const SiiAttribute& a : u.attributes) {
            if (a.key == "key[]") {
                key = &a.value;
            } else if (a.key == "val[]" && key) {
                out.text[*key] = a.value;
                key = nullptr;
                ++pairs;
            }
        }
    }
    return pairs;
}

bool LoadLocaleStrings(ModArchive& archive, LocaleStrings& out, std::string* why) {
    const ReadResult r = archive.Read("locale/common.sui", kMaxLocaleBytes);
    if (!r.ok()) {
        if (why) *why = std::string("locale/common.sui: ") + ReadStatusName(r.status) + (r.why.empty() ? "" : " (" + r.why + ")");
        return false;
    }
    std::string_view data = r.data;
    if (StartsWith(data, "\xEF\xBB\xBF")) data.remove_prefix(3);
    if (ParseLocaleSui(data, out) == 0) {
        if (why) *why = "locale/common.sui: no strings";
        return false;
    }
    return true;
}

std::string ResolveLocaleToken(std::string_view info, const LocaleStrings& strings) {
    while (!info.empty() && (info.front() == ' ' || info.front() == '\t')) info.remove_prefix(1);
    while (!info.empty() && (info.back() == ' ' || info.back() == '\t')) info.remove_suffix(1);
    if (!(info.size() > 4 && StartsWith(info, "@@") && info.substr(info.size() - 2) == "@@")) return {};
    const auto it = strings.text.find(std::string(info.substr(2, info.size() - 4)));
    return it == strings.text.end() ? std::string() : it->second;
}

} // namespace rr::game
