#include "game/game_vehicles.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <system_error>
#include <tuple>
#include <utility>

#include "game/sii.h"

namespace rr::game {
namespace {

constexpr std::size_t kMaxNotes = 24;

bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool EndsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

std::string Utf8(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string FileNameOf(const std::string& device) {
    const std::size_t slash = device.find_last_of("/\\");
    return slash == std::string::npos ? device : device.substr(slash + 1);
}

void AddNote(GameVehicleScan& scan, std::string text) {
    if (scan.notes.size() < kMaxNotes) scan.notes.push_back(std::move(text));
    else if (scan.notes.size() == kMaxNotes) scan.notes.push_back("...");
}

char Upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// One word of a model key as shown: short or number-led words in capitals ("xf" -> "XF", "t680" -> "T680", "5700xe" -> "5700XE"), the
// others with a capital first letter ("euro6" -> "Euro6", "cascadia" -> "Cascadia"); digits alone as they are.
std::string PrettyWord(std::string_view w) {
    int letters = 0, digits = 0;
    for (const char c : w) {
        letters += IsLetter(c) ? 1 : 0;
        digits += IsDigit(c) ? 1 : 0;
    }
    std::string out(w);
    if (letters == 0) return out;
    const bool capitals = out.size() <= 3 || (digits > 0 && letters <= 3);
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (capitals || i == 0) out[i] = Upper(out[i]);
        else if (out[i] >= 'A' && out[i] <= 'Z') out[i] = static_cast<char>(out[i] - 'A' + 'a');
    }
    return out;
}

// The folder a configuration lies in, for the order the list prefers: company copies, then desktop, dealer and used ones, the
// heavy/oversize ones last.
int FolderRank(const std::string& path) {
    const std::string p = LowerAscii(path);
    if (p.find("/heavy/") != std::string::npos || p.find("/oversize/") != std::string::npos || p.find("/double/") != std::string::npos) return 40;
    if (p.find("_company") != std::string::npos) return 0;
    if (p.find("_desktop") != std::string::npos) return 10;
    if (p.find("_dealer") != std::string::npos) return 20;
    if (p.find("_used") != std::string::npos) return 30;
    return 35;
}

void SortConfigs(ModTruck& t) {
    std::sort(t.configs.begin(), t.configs.end(), [](const ModTruckConfig& x, const ModTruckConfig& y) {
        return std::tie(x.cabin, x.chassis, x.path) < std::tie(y.cabin, y.chassis, y.path);
    });
}

} // namespace

int GameVehicleScan::Trucks() const {
    int n = 0;
    for (const ModTruck& v : vehicles) n += v.car ? 0 : 1;
    return n;
}

int GameVehicleScan::Cars() const {
    int n = 0;
    for (const ModTruck& v : vehicles) n += v.car ? 1 : 0;
    return n;
}

int GameVehicleScan::Configs() const {
    int n = 0;
    for (const ModTruck& v : vehicles) n += static_cast<int>(v.configs.size());
    return n;
}

bool IsVehicleArchiveName(std::string_view fileName) {
    const std::string n = LowerAscii(fileName);
    return n == "def.scs" || (StartsWith(n, "dlc_") && EndsWith(n, ".scs"));
}

std::vector<std::string> ListVehicleArchives(const std::filesystem::path& gameRoot) {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(gameRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc) || fileEc) continue;
        if (IsVehicleArchiveName(Utf8(it->path().filename()))) found.push_back(it->path());
    }
    std::sort(found.begin(), found.end(), [](const std::filesystem::path& a, const std::filesystem::path& b) {
        const std::string x = LowerAscii(Utf8(a.filename())), y = LowerAscii(Utf8(b.filename()));
        const bool xd = x == "def.scs", yd = y == "def.scs";
        return xd != yd ? xd : x < y;
    });
    std::vector<std::string> out;
    for (const std::filesystem::path& p : found) out.push_back(Utf8(p));
    return out;
}

std::filesystem::path GameRootFromModulePath(const std::filesystem::path& module) {
    auto nameIs = [](const std::filesystem::path& p, const char* name) { return LowerAscii(Utf8(p.filename())) == name; };
    std::filesystem::path dir = module.parent_path(); // the DLL's folder or the executable's
    if (nameIs(dir, "plugins")) dir = dir.parent_path();
    if (!nameIs(dir, "win_x64")) return {};
    dir = dir.parent_path();
    if (!nameIs(dir, "bin")) return {};
    return dir.parent_path();
}

std::string PrettyModelKey(std::string_view key) {
    std::string out;
    std::string word;
    auto flush = [&] {
        if (word.empty()) return;
        // "vnl2018" -> "vnl" "2018": letters followed by a four digit year
        if (word.size() > 4 && IsLetter(word[0])) {
            const std::string_view tail = std::string_view(word).substr(word.size() - 4);
            const bool year = std::all_of(tail.begin(), tail.end(), IsDigit) && (StartsWith(tail, "19") || StartsWith(tail, "20")) &&
                              IsLetter(word[word.size() - 5]);
            if (year) {
                if (!out.empty()) out += ' ';
                out += PrettyWord(std::string_view(word).substr(0, word.size() - 4));
                out += ' ';
                out += tail;
                word.clear();
                return;
            }
        }
        if (!out.empty()) out += ' ';
        out += PrettyWord(word);
        word.clear();
    };
    for (const char c : key) {
        if (c == '_' || c == ' ') flush();
        else word.push_back(c);
    }
    flush();
    return out;
}

void ApplyDisplayNames(std::vector<ModTruck>& vehicles, const LocaleStrings& strings) {
    for (ModTruck& v : vehicles) {
        if (!v.brandInfo.empty()) {
            std::string brand = ResolveLocaleToken(v.brandInfo, strings);
            if (brand.empty()) brand = SiiBrandName(v.brandInfo);
            if (!brand.empty()) v.brand = brand;
        }
        if (!v.modelInfo.empty()) {
            std::string model = ResolveLocaleToken(v.modelInfo, strings);
            if (model.empty()) {
                const std::string tidy = SiiModelName(v.modelInfo, v.brandInfo);
                const bool token = v.modelInfo.find("@@") != std::string::npos;
                model = token ? PrettyModelKey(tidy) : tidy; // a plain name is the data's own: kept as written
            }
            if (!model.empty()) v.model = model;
        }
    }
}

std::vector<std::size_t> DistinctConfigs(const ModTruck& t) {
    std::map<std::pair<std::string, std::string>, std::size_t> best; // (cabin, chassis) -> index of the one chosen
    auto better = [&](std::size_t a, std::size_t b) { // a before b
        const ModTruckConfig &x = t.configs[a], &y = t.configs[b];
        return std::make_tuple(x.loadable ? 0 : 1, FolderRank(x.path), x.path) < std::make_tuple(y.loadable ? 0 : 1, FolderRank(y.path), y.path);
    };
    for (std::size_t i = 0; i < t.configs.size(); ++i) {
        const auto key = std::make_pair(t.configs[i].cabin, t.configs[i].chassis);
        const auto it = best.find(key);
        if (it == best.end()) best.emplace(key, i);
        else if (better(i, it->second)) it->second = i;
    }
    std::vector<std::size_t> out;
    for (const auto& [key, index] : best) out.push_back(index);
    std::sort(out.begin(), out.end());
    return out;
}

GameVehicleScan ScanGameVehicles(const std::vector<std::string>& archives, const std::string& localeDevice, const DeviceOpener& open) {
    const auto start = std::chrono::steady_clock::now();
    GameVehicleScan scan;
    ScanOptions options;
    options.cars = true;
    options.buses = true;
    for (const std::string& device : archives) {
        ArchiveScanInfo info;
        info.name = FileNameOf(device);
        const auto t0 = std::chrono::steady_clock::now();
        std::string why;
        std::unique_ptr<ModArchive> archive = open ? open(device, why) : nullptr;
        if (!archive) {
            info.error = why.empty() ? "cannot be opened" : why;
            AddNote(scan, info.name + ": not opened: " + info.error);
        } else {
            ModScan one = ScanModArchive(*archive, options);
            info.kind = one.kind;
            info.entries = one.entries;
            for (const std::string& n : one.notes) AddNote(scan, info.name + ": " + n);
            for (ModTruck& v : one.trucks) {
                (v.car ? info.cars : info.trucks) += 1;
                info.configs += static_cast<int>(v.configs.size());
                // the same vehicle in another archive (a DLC's extra configurations of a truck): its configurations are added
                const auto same = std::find_if(scan.vehicles.begin(), scan.vehicles.end(),
                                               [&](const ModTruck& o) { return o.car == v.car && o.bus == v.bus && o.id == v.id; });
                if (same == scan.vehicles.end()) {
                    scan.vehicles.push_back(std::move(v));
                    continue;
                }
                for (ModTruckConfig& c : v.configs)
                    if (std::none_of(same->configs.begin(), same->configs.end(), [&](const ModTruckConfig& o) { return o.path == c.path; }))
                        same->configs.push_back(std::move(c));
            }
        }
        info.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        scan.archives.push_back(std::move(info));
    }

    LocaleStrings strings;
    if (localeDevice.empty()) {
        scan.localeWhy = "no locale archive";
    } else {
        std::string why;
        std::unique_ptr<ModArchive> locale = open ? open(localeDevice, why) : nullptr;
        if (!locale) scan.localeWhy = why.empty() ? "locale archive cannot be opened" : why;
        else scan.localeLoaded = LoadLocaleStrings(*locale, strings, &scan.localeWhy);
        scan.localeStrings = strings.text.size();
    }
    ApplyDisplayNames(scan.vehicles, strings);

    for (ModTruck& v : scan.vehicles) SortConfigs(v);
    // two models the game names alike (ETS2's Iveco Stralis and Stralis Hi-Way both read "Stralis") are told apart by their folder
    std::vector<bool> twin;
    for (const ModTruck& v : scan.vehicles)
        twin.push_back(std::count_if(scan.vehicles.begin(), scan.vehicles.end(), [&](const ModTruck& o) {
                           return o.car == v.car && o.brand == v.brand && o.model == v.model;
                       }) > 1);
    for (std::size_t i = 0; i < scan.vehicles.size(); ++i) {
        if (!twin[i]) continue;
        const std::string& folder = scan.vehicles[i].folder;
        const std::size_t dot = folder.find('.');
        scan.vehicles[i].model += " (" + folder.substr(dot == std::string::npos ? 0 : dot + 1) + ")";
    }
    std::sort(scan.vehicles.begin(), scan.vehicles.end(), [](const ModTruck& x, const ModTruck& y) {
        const std::string kx = LowerAscii(x.brand + " " + x.model), ky = LowerAscii(y.brand + " " + y.model);
        return std::tie(kx, x.folder) < std::tie(ky, y.folder);
    });
    scan.scanMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return scan;
}

} // namespace rr::game
