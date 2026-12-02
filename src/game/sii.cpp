#include "game/sii.h"

#include <cstdint>
#include <cstdlib>
#include <utility>

#include "game/mod_archive.h"

namespace rr::game {
namespace {

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return s;
}

bool StartsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

std::string_view SkipBomAndBlanks(std::string_view s) {
    if (StartsWith(s, "\xEF\xBB\xBF")) s.remove_prefix(3);
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
    return s;
}

// The statements of a text .sii: one per line, '{' and '}' each a statement of its own, comments dropped; quotes respected.
std::vector<std::string> Statements(std::string_view text) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const std::string_view t = Trim(cur);
        if (!t.empty()) out.emplace_back(t);
        cur.clear();
    };
    const std::size_t n = text.size();
    bool inString = false;
    for (std::size_t i = 0; i < n; ++i) {
        const char c = text[i];
        if (inString) {
            if (c == '\n') { // an unclosed string ends with its line
                inString = false;
                flush();
                continue;
            }
            cur.push_back(c);
            if (c == '\\' && i + 1 < n && text[i + 1] != '\n') cur.push_back(text[++i]);
            else if (c == '"') inString = false;
            continue;
        }
        if (c == '"') {
            inString = true;
            cur.push_back(c);
        } else if (c == '#' || (c == '/' && i + 1 < n && text[i + 1] == '/')) {
            while (i + 1 < n && text[i + 1] != '\n') ++i;
        } else if (c == '/' && i + 1 < n && text[i + 1] == '*') {
            const std::size_t end = text.find("*/", i + 2);
            i = end == std::string_view::npos ? n : end + 1;
        } else if (c == '\n' || c == '\r') {
            flush();
        } else if (c == '{' || c == '}') {
            flush();
            out.emplace_back(1, c);
        } else {
            cur.push_back(c);
        }
    }
    flush();
    return out;
}

// The first ':' outside quotes.
std::size_t Colon(std::string_view s) {
    bool inString = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') inString = !inString;
        else if (s[i] == '\\' && inString) ++i;
        else if (s[i] == ':' && !inString) return i;
    }
    return std::string_view::npos;
}

std::string Unquote(std::string_view v) {
    if (v.size() < 2 || v.front() != '"' || v.back() != '"') return std::string(v);
    std::string out;
    for (std::size_t i = 1; i + 1 < v.size(); ++i) {
        if (v[i] == '\\' && i + 2 < v.size()) {
            ++i;
            out.push_back(v[i] == 'n' ? '\n' : v[i] == 't' ? '\t' : v[i]);
        } else {
            out.push_back(v[i]);
        }
    }
    return out;
}

// "info[]", "info[3]" for `name` "info".
bool IsArrayItem(std::string_view key, std::string_view name) {
    if (!StartsWith(key, name) || key.size() < name.size() + 2 || key[name.size()] != '[' || key.back() != ']') return false;
    for (std::size_t i = name.size() + 1; i + 1 < key.size(); ++i)
        if (key[i] < '0' || key[i] > '9') return false;
    return true;
}

// The stem of "/def/vehicle/truck/<model>/<part>/<stem>.sii".
std::string PartStem(std::string_view rest, std::string_view part) {
    // rest: "<part>/<stem>.sii" (lower case)
    if (!StartsWith(rest, part) || rest.size() <= part.size() + 1 || rest[part.size()] != '/') return {};
    std::string_view file = rest.substr(part.size() + 1);
    if (file.find('/') != std::string_view::npos) return {};
    if (file.size() > 4 && file.substr(file.size() - 4) == ".sii") file.remove_suffix(4);
    return std::string(file);
}

} // namespace

SiiFormat DetectSiiFormat(std::string_view bytes) {
    if (StartsWith(bytes, "ScsC")) return SiiFormat::Encrypted;
    if (StartsWith(bytes, "BSII")) return SiiFormat::Binary;
    if (StartsWith(bytes, "3nK")) return SiiFormat::Scrambled;
    if (StartsWith(SkipBomAndBlanks(bytes), "SiiNunit")) return SiiFormat::Text;
    return SiiFormat::Unknown;
}

const char* SiiFormatName(SiiFormat format) {
    switch (format) {
    case SiiFormat::Text: return "text";
    case SiiFormat::Scrambled: return "3nK";
    case SiiFormat::Encrypted: return "ScsC (encrypted)";
    case SiiFormat::Binary: return "BSII (binary)";
    case SiiFormat::Unknown: return "not a sii";
    }
    return "?";
}

bool SiiToText(std::string_view bytes, std::string& text, std::string* why) {
    text.clear();
    SiiFormat format = DetectSiiFormat(bytes);
    if (format == SiiFormat::Scrambled) {
        // "3nK", a byte, the seed; then each byte XORed with a key that steps from the seed
        if (bytes.size() < 6) {
            if (why) *why = "3nK header cut short";
            return false;
        }
        std::string plain(bytes.substr(6));
        std::uint8_t key = static_cast<std::uint8_t>(bytes[5]);
        for (char& c : plain) {
            const std::uint8_t k = static_cast<std::uint8_t>((((key << 2) ^ ~key) << 3) ^ key);
            c = static_cast<char>(static_cast<std::uint8_t>(c) ^ k);
            ++key;
        }
        format = DetectSiiFormat(plain);
        if (format == SiiFormat::Text) {
            text.assign(SkipBomAndBlanks(plain));
            return true;
        }
        if (why) *why = std::string("3nK over ") + SiiFormatName(format);
        return false;
    }
    if (format == SiiFormat::Text) {
        text.assign(SkipBomAndBlanks(bytes));
        return true;
    }
    if (why) *why = SiiFormatName(format);
    return false;
}

bool ParseSiiUnits(std::string_view text, std::vector<SiiUnit>& units, int* includes) {
    units.clear();
    if (includes) *includes = 0;
    int depth = 0;
    bool sawMagic = false;
    std::string pendingClass, pendingName;
    bool pending = false;
    std::size_t unit = SIZE_MAX; // index in `units` of the unit being read
    for (const std::string& st : Statements(text)) {
        if (st == "{") {
            if (depth == 1) {
                if (pending) {
                    units.push_back({pendingClass, pendingName, {}});
                    unit = units.size() - 1;
                    pending = false;
                } else {
                    unit = SIZE_MAX; // a block without a header: skipped
                }
            }
            ++depth;
            continue;
        }
        if (st == "}") {
            if (depth == 2) unit = SIZE_MAX;
            if (depth > 0) --depth;
            continue;
        }
        if (st[0] == '@') {
            if (includes) ++*includes;
            continue;
        }
        if (depth == 0) {
            if (st == "SiiNunit") sawMagic = true;
            continue;
        }
        const std::size_t colon = Colon(st);
        if (depth == 1) {
            if (colon == std::string::npos) continue;
            pendingClass = std::string(Trim(std::string_view(st).substr(0, colon)));
            pendingName = std::string(Trim(std::string_view(st).substr(colon + 1)));
            pending = true;
            continue;
        }
        if (depth == 2 && unit != SIZE_MAX && colon != std::string::npos) {
            units[unit].attributes.push_back({std::string(Trim(std::string_view(st).substr(0, colon))),
                                              Unquote(Trim(std::string_view(st).substr(colon + 1)))});
        }
    }
    return sawMagic;
}

bool ParseTruckData(std::string_view text, SiiTruckData& out) {
    out = {};
    std::vector<SiiUnit> units;
    if (!ParseSiiUnits(text, units)) return false;
    for (const SiiUnit& u : units) {
        if (u.className != "accessory_truck_data" || !StartsWith(u.name, "vehicle.") || u.name.size() <= 8) continue;
        out.id = u.name;
        for (const SiiAttribute& a : u.attributes)
            if (IsArrayItem(a.key, "info")) out.info.push_back(a.value);
        if (!out.info.empty()) out.brand = SiiBrandName(out.info[0]);
        if (out.info.size() > 1) out.model = SiiModelName(out.info[1], out.info[0]);
        return true;
    }
    return false;
}

bool ParseVehicleConfig(std::string_view text, SiiVehicleConfig& out) {
    out = {};
    std::vector<SiiUnit> units;
    if (!ParseSiiUnits(text, units)) return false;
    int declared = 0;
    for (const SiiUnit& u : units) {
        if (u.className == "vehicle") {
            if (++out.vehicleUnits > 1) continue; // 'load_truck' takes one: the first is counted
            out.unit = u.name;
            for (const SiiAttribute& a : u.attributes) {
                if (IsArrayItem(a.key, "accessories")) ++out.accessories;
                else if (a.key == "accessories") declared = std::atoi(a.value.c_str());
            }
        }
        for (const SiiAttribute& a : u.attributes)
            if (a.key == "data_path") out.dataPaths.push_back(a.value);
    }
    if (out.vehicleUnits == 0) return false;
    if (out.accessories == 0) out.accessories = declared;
    static constexpr std::string_view kTruck = "/def/vehicle/truck/", kCar = "/def/vehicle/car/", kBus = "/def/vehicle/bus/";
    for (const std::string& path : out.dataPaths) {
        const std::string lower = LowerAscii(path);
        const bool isCar = StartsWith(lower, kCar), isBus = StartsWith(lower, kBus);
        if (!isCar && !isBus && !StartsWith(lower, kTruck)) continue;
        const std::size_t prefix = isCar ? kCar.size() : isBus ? kBus.size() : kTruck.size();
        const std::string_view rest = std::string_view(lower).substr(prefix);
        const std::size_t slash = rest.find('/');
        if (slash == std::string_view::npos || slash == 0) continue;
        const std::string_view file = rest.substr(slash + 1);
        if (file == "data.sii" && out.model.empty()) {
            out.model = path.substr(prefix, slash); // as written
            out.car = isCar;
            out.bus = isBus;
        }
        if (out.cabin.empty()) out.cabin = PartStem(file, "cabin");
        if (out.chassis.empty()) out.chassis = PartStem(file, "chassis");
    }
    return true;
}

std::string SiiModelName(std::string_view info, std::string_view brandInfo) {
    std::string_view s = Trim(info);
    if (!(s.size() > 4 && StartsWith(s, "@@") && s.substr(s.size() - 2) == "@@")) return std::string(s);
    s = s.substr(2, s.size() - 4);
    if (StartsWith(s, "series_")) s.remove_prefix(7);
    std::string_view brand = Trim(brandInfo);
    if (brand.size() > 4 && StartsWith(brand, "@@") && brand.substr(brand.size() - 2) == "@@") {
        brand = brand.substr(2, brand.size() - 4);
        if (StartsWith(brand, "brand_")) brand.remove_prefix(6);
        if (!brand.empty() && s.size() > brand.size() + 1 && StartsWith(s, brand) && s[brand.size()] == '_') s.remove_prefix(brand.size() + 1);
    }
    std::string out(s);
    for (char& c : out)
        if (c == '_') c = ' ';
    return out;
}

std::string SiiBrandName(std::string_view info) {
    std::string_view s = Trim(info);
    if (!(s.size() > 4 && StartsWith(s, "@@") && s.substr(s.size() - 2) == "@@")) return std::string(s);
    s = s.substr(2, s.size() - 4);
    if (StartsWith(s, "brand_")) s.remove_prefix(6);
    static constexpr std::pair<std::string_view, std::string_view> kKnown[] = {
        {"daf", "DAF"},       {"iveco", "Iveco"},   {"man", "MAN"},     {"mercedes", "Mercedes-Benz"},
        {"renault", "Renault"}, {"scania", "Scania"}, {"volvo", "Volvo"},
        // American Truck Simulator: the game's own key for International is "intnational" (its locale says it is not a typo)
        {"intnational", "International"}, {"westernstar", "Western Star"}, {"ram", "RAM"},
    };
    for (const auto& [token, name] : kKnown)
        if (s == token) return std::string(name);
    std::string out;
    bool start = true;
    for (const char c : s) {
        if (c == '_') {
            out.push_back(' ');
            start = true;
        } else {
            out.push_back(start && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
            start = false;
        }
    }
    return out;
}

} // namespace rr::game
