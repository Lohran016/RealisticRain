#include "game/game_log.h"

#include <algorithm>
#include <cstdlib>

namespace rr::game {
namespace {

bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool EndsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

// A log line's message: after its time stamp ("00:00:32.018 : ").
std::string_view Message(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    if (!line.empty() && line[0] >= '0' && line[0] <= '9') {
        const std::size_t sep = line.find(" : ");
        if (sep != std::string_view::npos && sep < 24) line.remove_prefix(sep + 3);
    }
    return line;
}

// The text between `from` (after it) and `to` (searched from the end), or empty.
std::string Between(std::string_view s, std::string_view from, std::string_view to) {
    const std::size_t a = s.find(from);
    if (a == std::string_view::npos) return {};
    const std::size_t b = s.rfind(to);
    if (b == std::string_view::npos || b < a + from.size()) return {};
    return std::string(s.substr(a + from.size(), b - a - from.size()));
}

// The digits `s` starts with.
std::size_t DigitCount(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    return i;
}

// A count (at most 9 digits taken), -1 when `s` does not start with a digit.
int LeadingNumber(std::string_view s, std::size_t* used = nullptr) {
    const std::size_t n = DigitCount(s);
    int v = 0;
    for (std::size_t i = 0; i < n && i < 9; ++i) v = v * 10 + (s[i] - '0');
    if (used) *used = n;
    return n ? v : -1;
}

// "C:/.../workshop/content/227300/<id>/..." -> "<id>" (workshop ids have 9 or 10 digits).
std::string WorkshopIdOf(std::string_view device) {
    static constexpr std::string_view kKey = "/227300/";
    const std::size_t at = device.find(kKey);
    if (at == std::string_view::npos) return {};
    const std::string_view rest = device.substr(at + kKey.size());
    const std::size_t used = DigitCount(rest);
    if (used == 0 || (used < rest.size() && rest[used] != '/')) return {};
    return std::string(rest.substr(0, used));
}

struct ModInfo {
    std::string name, version, author, workshopId;
};

} // namespace

ModLogState ParseActiveMods(std::string_view log) {
    ModLogState st;
    static constexpr std::string_view kSelected = "New profile selected: ";
    const std::size_t at = log.rfind(kSelected);
    if (at == std::string_view::npos) return st;
    st.profileSelected = true;
    const std::size_t lineStart = log.rfind('\n', at);
    st.selectionAt = lineStart == std::string_view::npos ? 0 : lineStart + 1;
    std::size_t lineEnd = log.find('\n', at);
    if (lineEnd == std::string_view::npos) lineEnd = log.size();
    {
        std::string_view name = Message(log.substr(at + kSelected.size(), lineEnd - at - kSelected.size()));
        if (name.size() >= 2 && name.front() == '\'' && name.back() == '\'') name = name.substr(1, name.size() - 2);
        st.profile = std::string(name);
    }

    std::vector<ActiveMod> all, afterActive; // every pair; the pairs after the "[mods] Active" line
    std::vector<ModInfo> infos;
    bool activeSeen = false, poolSeen = false;
    std::string lastDevice;
    std::size_t pos = lineEnd;
    while (pos < log.size()) {
        std::size_t end = log.find('\n', pos + 1);
        if (end == std::string_view::npos) end = log.size();
        const std::string_view msg = Message(log.substr(pos + (log[pos] == '\n' ? 1 : 0), end - pos - (log[pos] == '\n' ? 1 : 0)));
        pos = end;
        if (StartsWith(msg, "[mods] Active ")) {
            const std::string_view rest = msg.substr(14);
            std::size_t used = 0;
            const int n = LeadingNumber(rest, &used);
            if (n >= 0 && StartsWith(rest.substr(used), " mods")) {
                st.declaredActive = n;
                activeSeen = true;
                afterActive.clear();
                lastDevice.clear();
                continue;
            }
            if (rest.find("(name: ") != std::string_view::npos) {
                ModInfo info;
                const bool hasAuthor = rest.find(", author: ") != std::string_view::npos;
                info.name = Between(rest, "(name: ", ", version: ");
                info.version = hasAuthor ? Between(rest, ", version: ", ", author: ") : Between(rest, ", version: ", ")");
                if (hasAuthor) info.author = Between(rest, ", author: ", ")");
                if (StartsWith(rest, "workshop mod ID ")) {
                    std::size_t idLen = 0;
                    LeadingNumber(rest.substr(16), &idLen);
                    info.workshopId = std::string(rest.substr(16, idLen));
                }
                if (!info.name.empty()) infos.push_back(std::move(info));
            }
            continue;
        }
        if (StartsWith(msg, "[fs] device ") && EndsWith(msg, " mounted to mod pool.")) {
            lastDevice = std::string(msg.substr(12, msg.size() - 12 - 21));
            continue;
        }
        if (StartsWith(msg, "[mod_package_manager] Mod \"")) {
            const std::size_t close = msg.rfind("\" has been mounted.");
            if (close == std::string_view::npos || close < 27) continue;
            ActiveMod mod;
            mod.name = std::string(msg.substr(27, close - 27));
            const std::string_view details = msg.substr(close);
            mod.package = Between(details, "(package_name: ", ", version: ");
            mod.version = Between(details, ", version: ", ", source: ");
            mod.source = Between(details, ", source: ", ")");
            mod.device = std::move(lastDevice);
            lastDevice.clear();
            all.push_back(mod);
            if (activeSeen) afterActive.push_back(std::move(mod));
            continue;
        }
        if (StartsWith(msg, "[ufs] mod pool: ")) {
            const std::string_view rest = msg.substr(16);
            std::size_t used = 0;
            st.poolPacks = LeadingNumber(rest, &used);
            const std::size_t files = rest.find(" packs, ");
            if (files != std::string_view::npos) st.poolFiles = LeadingNumber(rest.substr(files + 8));
            poolSeen = true;
            break; // the profile's mods are mounted; what follows is the mod manager's own reading
        }
    }

    std::vector<ActiveMod> chosen;
    if (activeSeen) {
        chosen = std::move(afterActive);
    } else if (poolSeen && st.poolPacks > 0) {
        // no "[mods] Active" line: the mods mounted last before the pool line, as many as it counts packs
        const std::size_t n = std::min<std::size_t>(all.size(), static_cast<std::size_t>(st.poolPacks));
        chosen.assign(all.end() - static_cast<std::ptrdiff_t>(n), all.end());
    }
    for (ActiveMod& m : chosen) {
        const bool seen = !m.device.empty() && std::any_of(st.mods.begin(), st.mods.end(), [&](const ActiveMod& o) { return o.device == m.device; });
        if (seen) continue;
        m.workshopId = WorkshopIdOf(m.device);
        for (const ModInfo& info : infos) {
            if (info.name != m.name) continue;
            m.author = info.author;
            if (m.workshopId.empty()) m.workshopId = info.workshopId;
            break;
        }
        st.mods.push_back(std::move(m));
    }
    return st;
}

NoMods WhyNoMods(const ModLogState& state) {
    if (!state.mods.empty()) return NoMods::HasMods;
    if (!state.profileSelected) return NoMods::NoProfile;
    if (state.declaredActive == 0 || (state.declaredActive < 0 && state.poolPacks == 0)) return NoMods::None;
    if (state.declaredActive > 0) return NoMods::MountsMissing;
    return NoMods::Unknown;
}

} // namespace rr::game
