#include "game/mod_trucks.h"

#include <algorithm>
#include <chrono>
#include <string_view>
#include <tuple>
#include <utility>

#include "game/sii.h"

namespace rr::game {
namespace {

constexpr int kMaxDepth = 6;        // def/vehicle/truck_dealer/<brand>/... is 2 deep
constexpr int kMaxDirs = 4000;      // folders and files walked under def/vehicle/truck_*
constexpr int kMaxFiles = 8000;
constexpr std::size_t kMaxNotes = 12;

bool EndsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }
bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

void Note(ModScan& scan, std::string text) {
    if (scan.notes.size() < kMaxNotes) scan.notes.push_back(std::move(text));
    else if (scan.notes.size() == kMaxNotes) scan.notes.push_back("...");
}

// A .sii read as text: false (counted and noted) when it cannot be.
bool ReadSiiText(ModArchive& a, const std::string& path, ModScan& scan, std::string& text) {
    const ReadResult r = a.Read(path, kMaxSiiBytes);
    if (!r.ok()) {
        ++scan.siiSkipped;
        Note(scan, path + ": " + ReadStatusName(r.status) + (r.why.empty() ? "" : " (" + r.why + ")"));
        return false;
    }
    std::string why;
    if (!SiiToText(r.data, text, &why)) {
        ++scan.siiSkipped;
        Note(scan, path + ": " + why);
        return false;
    }
    return true;
}

void ScanConfig(ModArchive& a, const std::string& path, ModScan& scan) {
    std::string text;
    if (!ReadSiiText(a, path, scan, text)) return;
    ++scan.siiRead;
    SiiVehicleConfig c;
    if (!ParseVehicleConfig(text, c) || c.model.empty()) return;
    const std::string model = LowerAscii(c.model);
    const auto truck = std::find_if(scan.trucks.begin(), scan.trucks.end(),
                                    [&](const ModTruck& t) { return t.car == c.car && t.bus == c.bus && LowerAscii(t.folder) == model; });
    if (truck == scan.trucks.end()) return; // a configuration of a truck of the game or of another mod
    ModTruckConfig cfg;
    cfg.path = "/" + path;
    cfg.cabin = c.cabin;
    cfg.chassis = c.chassis;
    cfg.accessories = c.accessories;
    const std::string own = std::string(c.car ? "/def/vehicle/car/" : c.bus ? "/def/vehicle/bus/" : "/def/vehicle/truck/") + model + "/";
    for (const std::string& dp : c.dataPaths)
        if (StartsWith(LowerAscii(dp), own) && !a.Exists(dp.substr(1))) ++cfg.missingParts;
    if (!ConsoleSafePath(cfg.path, &cfg.why)) cfg.loadable = false;
    else if (c.accessories == 0) {
        cfg.loadable = false;
        cfg.why = "no accessories in its vehicle unit";
    }
    truck->configs.push_back(std::move(cfg));
}

} // namespace

bool ConsoleSafePath(const std::string& path, std::string* why) {
    auto fail = [why](const char* text) {
        if (why) *why = text;
        return false;
    };
    if (path.empty() || path[0] != '/') return fail("not an absolute game path");
    for (const char c : path) {
        const auto u = static_cast<unsigned char>(c);
        if (u <= ' ') return fail("blank in the path (the console would split it)");
        if (c == '"' || c == ';') return fail("quote or ';' in the path (the console would cut it)");
    }
    return true;
}

ModScan ScanModArchive(ModArchive& a, const ScanOptions& options) {
    ModScan scan;
    scan.kind = a.Kind();
    scan.entries = a.EntryCount();
    std::vector<ArchiveEntry> list;
    if (!a.Listable()) {
        Note(scan, "packed without directory entries: it cannot be searched for trucks");
        return scan;
    }
    // The truck folders, and with `options.cars` the car folders too (def/vehicle/car/<folder>/data.sii: the same accessory_truck_data unit).
    auto readFolders = [&](const char* root, bool car, const std::vector<ArchiveEntry>& folders, bool bus = false) {
        for (const ArchiveEntry& e : folders) {
            if (!e.directory) continue;
            const std::string dataPath = std::string(root) + "/" + e.name + "/data.sii";
            if (!a.Exists(dataPath)) continue; // parts or accessories for a truck of the game or of another mod
            std::string text;
            if (!ReadSiiText(a, dataPath, scan, text)) continue;
            ++scan.siiRead;
            SiiTruckData data;
            if (!ParseTruckData(text, data)) {
                Note(scan, dataPath + ": no accessory_truck_data unit");
                continue;
            }
            ModTruck t;
            t.folder = e.name;
            t.id = data.id;
            t.brand = data.brand;
            t.model = data.model.empty() ? e.name : data.model;
            t.car = car;
            t.bus = bus;
            if (!data.info.empty()) t.brandInfo = data.info[0];
            if (data.info.size() > 1) t.modelInfo = data.info[1];
            scan.trucks.push_back(std::move(t));
        }
    };
    if (a.List("def/vehicle/truck", list)) {
        readFolders("def/vehicle/truck", false, list);
    } else {
        // Not listed: either the mod has no such folder (a mod of sounds, of parts for the game's trucks), or the archive cannot
        // list it. Told apart by the nearest folder above that lists: if it names the next one, the listing failed (a damaged
        // table, a directory entry a HashFS packer left out) and that is a note, not a silent "no truck". A HashFS archive may
        // lack the entry of its root too (the game's own packs do), so a root that does not list proves nothing.
        static constexpr const char* kChain[] = {"def/vehicle", "def", ""};
        static constexpr const char* kChild[] = {"truck", "vehicle", "def"};
        for (int i = 0; i < 3; ++i) {
            if (!a.List(kChain[i], list)) continue;
            const bool named = std::any_of(list.begin(), list.end(), [&](const ArchiveEntry& e) { return e.directory && LowerAscii(e.name) == kChild[i]; });
            if (named) Note(scan, std::string("cannot list ") + JoinArchivePath(kChain[i], kChild[i]) + ": the search for trucks stopped there");
            break;
        }
        // an archive of cars alone (American Truck Simulator's Road Trip Ford pack) has no def/vehicle/truck: go on with the cars;
        // nor has one of buses alone (Euro Truck Simulator 2's dlc_bus.scs)
        if (!options.cars && !options.buses) return scan;
    }
    if (options.cars && a.List("def/vehicle/car", list)) readFolders("def/vehicle/car", true, list);
    if (options.buses && a.List("def/vehicle/bus", list)) readFolders("def/vehicle/bus", false, list, true);
    if (scan.trucks.empty()) return scan;

    // the ready configurations: every .sii under def/vehicle/truck_*/ and, with cars, car_*/ (named directly too, for an archive
    // that cannot list def/vehicle)
    std::vector<std::string> roots;
    if (a.List("def/vehicle", list))
        for (const ArchiveEntry& e : list)
            if (e.directory && (StartsWith(LowerAscii(e.name), "truck_") || (options.cars && StartsWith(LowerAscii(e.name), "car_")) ||
                                (options.buses && StartsWith(LowerAscii(e.name), "bus_"))))
                roots.push_back("def/vehicle/" + e.name);
    for (const char* known : {"truck_company", "truck_dealer", "truck_used", "truck_desktop", "car_company", "car_dealer", "car_desktop",
                              "bus_desktop", "bus_dealer"}) {
        if (!options.cars && StartsWith(known, "car_")) continue;
        if (!options.buses && StartsWith(known, "bus_")) continue;
        const std::string dir = std::string("def/vehicle/") + known;
        if (std::none_of(roots.begin(), roots.end(), [&](const std::string& r) { return LowerAscii(r) == dir; }) && a.List(dir, list))
            roots.push_back(dir);
    }
    std::vector<std::pair<std::string, int>> stack;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) stack.emplace_back(*it, 0);
    int dirs = 0, files = 0;
    while (!stack.empty() && dirs < kMaxDirs && files < kMaxFiles) {
        const auto [dir, depth] = stack.back();
        stack.pop_back();
        if (!a.List(dir, list)) continue;
        ++dirs;
        std::vector<std::string> subdirs;
        for (const ArchiveEntry& e : list) {
            const std::string child = JoinArchivePath(dir, e.name);
            if (e.directory) {
                if (depth < kMaxDepth) subdirs.push_back(child);
            } else if (EndsWith(LowerAscii(e.name), ".sii") && files < kMaxFiles) {
                ++files;
                ScanConfig(a, child, scan);
            }
        }
        for (auto it = subdirs.rbegin(); it != subdirs.rend(); ++it) stack.emplace_back(*it, depth + 1);
    }
    if (dirs >= kMaxDirs || files >= kMaxFiles) Note(scan, "def/vehicle/truck_*: walk stopped at its limit");

    for (ModTruck& t : scan.trucks)
        std::sort(t.configs.begin(), t.configs.end(), [](const ModTruckConfig& x, const ModTruckConfig& y) {
            return std::tie(x.cabin, x.chassis, x.path) < std::tie(y.cabin, y.chassis, y.path);
        });
    std::sort(scan.trucks.begin(), scan.trucks.end(), [](const ModTruck& x, const ModTruck& y) {
        const std::string kx = LowerAscii(x.brand + " " + x.model), ky = LowerAscii(y.brand + " " + y.model);
        return kx != ky ? kx < ky : x.folder < y.folder;
    });
    return scan;
}

namespace {

// "high_roof" -> "high roof", as the game's own list writes its cabins.
std::string Spaced(std::string text) {
    std::replace(text.begin(), text.end(), '_', ' ');
    return text;
}

// "/def/vehicle/truck_dealer/scania/s113.sii" -> "s113".
std::string FileStem(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    std::string stem = path.substr(slash == std::string::npos ? 0 : slash + 1);
    if (stem.size() > 4 && LowerAscii(stem.substr(stem.size() - 4)) == ".sii") stem.resize(stem.size() - 4);
    return stem;
}

// "/def/vehicle/truck_company_uk/mod_4x2.sii" -> "truck_company_uk" ("truck_dealer/test" for a deeper one).
std::string FolderOf(const std::string& path) {
    constexpr std::string_view kRoot = "/def/vehicle/";
    std::string dir = path.substr(0, path.rfind('/') == std::string::npos ? 0 : path.rfind('/'));
    if (LowerAscii(dir).compare(0, kRoot.size(), kRoot) == 0) dir.erase(0, kRoot.size());
    else if (!dir.empty() && dir[0] == '/') dir.erase(0, 1);
    return dir;
}

} // namespace

std::vector<std::string> ConfigLabels(const ModTruck& t, const std::string& name) {
    static constexpr const char* kDot = "  \xC2\xB7  "; // UTF-8 middle dot
    std::vector<std::string> labels;
    for (const ModTruckConfig& c : t.configs) {
        // the cabin; the chassis when another configuration has the same cabin, the file when both match
        int sameCabin = 0, sameBoth = 0;
        for (const ModTruckConfig& o : t.configs) {
            sameCabin += o.cabin == c.cabin ? 1 : 0;
            sameBoth += o.cabin == c.cabin && o.chassis == c.chassis ? 1 : 0;
        }
        std::string label = name + kDot + (c.cabin.empty() ? std::string("?") : Spaced(c.cabin));
        if (sameCabin > 1 && !c.chassis.empty()) label += kDot + c.chassis;
        if (sameBoth > 1) label += kDot + FileStem(c.path);
        labels.push_back(std::move(label));
    }
    // rows that still read the same (a truck_company and a truck_company_uk copy under one stem): told apart by their folder
    const std::vector<std::string> base = labels;
    for (std::size_t i = 0; i < labels.size(); ++i)
        for (std::size_t j = 0; j < base.size(); ++j)
            if (i != j && base[i] == base[j]) {
                labels[i] += kDot + FolderOf(t.configs[i].path);
                break;
            }
    return labels;
}

int ModCatalog::Trucks() const {
    int n = 0;
    for (const ModEntry& m : mods) n += static_cast<int>(m.scan.trucks.size());
    return n;
}

int ModCatalog::Rows() const {
    int n = 0;
    for (const ModEntry& m : mods)
        for (const ModTruck& t : m.scan.trucks) n += std::max(1, static_cast<int>(t.configs.size()));
    return n;
}

ModCatalog BuildModCatalog(const ModLogState& log, const DeviceOpener& open) {
    const auto start = std::chrono::steady_clock::now();
    ModCatalog cat;
    cat.log = log;
    for (const ActiveMod& mod : log.mods) {
        ModEntry entry;
        entry.mod = mod;
        if (mod.device.empty()) {
            entry.openError = "its device is not in the log";
        } else if (!open) {
            entry.openError = "no opener";
        } else {
            std::string why;
            std::unique_ptr<ModArchive> archive = open(mod.device, why);
            if (archive) {
                entry.opened = true;
                entry.scan = ScanModArchive(*archive);
            } else {
                entry.openError = why.empty() ? "cannot be opened" : why;
            }
        }
        cat.mods.push_back(std::move(entry));
    }
    cat.scanMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return cat;
}

} // namespace rr::game
