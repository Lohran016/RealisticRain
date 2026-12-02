#pragma once
// The trucks a game mod adds, and the ready configurations 'cheat load_truck <file> -k' can load them from: the developer
// tools' "Mod" group of the truck list (src/dev/mod_catalog.cpp, src/dev/truck_window.cpp).
//
// A truck is a folder def/vehicle/truck/<folder>/ holding a data.sii (its model id is the unit's name, "vehicle." + the folder
// in practice). Mods that only add parts or accessories to the game's trucks (def/vehicle/truck/<model>/accessory/...) have no
// data.sii there and add no truck. A ready configuration is any .sii under def/vehicle/truck_*/ (truck_company, truck_dealer,
// truck_used, ...) whose vehicle unit takes its data.sii from one of the mod's truck folders.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "game/game_log.h"
#include "game/mod_archive.h"

namespace rr::game {

// What one file read may cost (a .sii larger than this is not a truck's).
constexpr std::size_t kMaxSiiBytes = 256u << 10;

struct ModTruckConfig {
    std::string path;     // as 'cheat load_truck' takes it: "/def/vehicle/truck_dealer/scania/s113.sii"
    std::string cabin;    // the stems of its cabin's and chassis' definitions ("topline", "6x2"); empty when it names none
    std::string chassis;
    int accessories = 0;
    int missingParts = 0; // data_paths into the truck's own folder that the mod does not hold
    bool loadable = true; // false: `why`
    std::string why;
};

struct ModTruck {
    std::string folder;   // def/vehicle/truck/<folder> (def/vehicle/car/<folder> for a car)
    std::string id;       // the game's model id: "vehicle.scania113"
    std::string brand;    // as shown: "Scania"
    std::string model;    // as shown: "113H Topline" (the folder when its data.sii names none)
    bool car = false;     // a player-drivable car (American Truck Simulator's Road Trip Ford, ...), only found with ScanOptions::cars
    bool bus = false;     // a bus (def/vehicle/bus/<folder>: Euro Truck Simulator 2's), only found with ScanOptions::buses
    std::string brandInfo; // the data.sii's first and second info lines as written ("@@brand_ford@@", "@@series_ford_mustang_1967@@"),
    std::string modelInfo; // for the game's own display names (locale_strings.h)
    std::vector<ModTruckConfig> configs; // sorted by cabin, chassis, path
};

struct ModScan {
    std::string kind;                // the archive's kind
    std::size_t entries = 0;         // its table's entries
    std::vector<ModTruck> trucks;    // sorted by brand and model
    std::vector<std::string> notes;  // what could not be read, and why
    int siiRead = 0;                 // .sii files read and parsed
    int siiSkipped = 0;              // .sii files not read (too big, encrypted, broken)
};

struct ScanOptions {
    // Also the cars: def/vehicle/car/<folder>/data.sii and the ready configurations under def/vehicle/car_*/ (company, dealer,
    // desktop). Off for a mod's files (the "Mod" group lists trucks only); on for the game's own archives.
    bool cars = false;
    // Also the buses: def/vehicle/bus/<folder>/data.sii and the configurations under def/vehicle/bus_*/ (Euro Truck Simulator 2's
    // dlc_bus.scs: bus_desktop, bus_dealer). On for the game's own archives, so the test window can switch to them.
    bool buses = false;
};

// Looks for the trucks and their ready configurations in a mod's files. Reads at most one data.sii per truck folder and, when
// the mod has a truck, the .sii files under def/vehicle/truck_*/ (each at most kMaxSiiBytes).
ModScan ScanModArchive(ModArchive& archive, const ScanOptions& options = {});

struct ModEntry {
    ActiveMod mod;
    bool opened = false;
    std::string openError; // why its device could not be opened
    ModScan scan;
};

struct ModCatalog {
    ModLogState log;
    std::vector<ModEntry> mods;
    double scanMs = 0.0;
    std::string note; // the log could not be read, ...
    std::uint64_t scanId = 0; // 1, 2, ... in the order the scans ended: tells one result from the next (pointers get reused)
    int Trucks() const;
    // The rows of the truck list: one per ready configuration, one for a truck with none (shown greyed).
    int Rows() const;
};

// Opens a device as the log names it; nullptr with `why`.
using DeviceOpener = std::function<std::unique_ptr<ModArchive>(const std::string& device, std::string& why)>;

ModCatalog BuildModCatalog(const ModLogState& log, const DeviceOpener& open);

// The text of each of `t`'s rows in the truck list (one per configuration, in order): "<name> <dot> <cabin>" (a UTF-8 middle dot), with the chassis
// added when two configurations share the cabin, the file's stem when both match, and the folder (truck_company,
// truck_company_uk, ...) when rows would still read the same.
std::vector<std::string> ConfigLabels(const ModTruck& t, const std::string& name);

// Whether the game's console can take `path` as one argument (no blanks, quotes or separators).
bool ConsoleSafePath(const std::string& path, std::string* why = nullptr);

} // namespace rr::game
