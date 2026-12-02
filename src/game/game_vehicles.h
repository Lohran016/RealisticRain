#pragma once
// The vehicles of the running game itself, found in its own archives: the developer tools' brand groups of the test window
// (src/dev/truck_window.cpp, src/dev/game_catalog.cpp). Euro Truck Simulator 2 keeps its trucks in def.scs and its DLC
// archives; American Truck Simulator keeps all of its in one dlc_<brand>_<model>.scs per truck (and the Road Trip cars in
// dlc_rt_ford.scs). Both are read by the same scan the mod trucks use (mod_trucks.h, with the cars on), archive by archive:
// def.scs and every dlc_*.scs of the game's folder (base*.scs, core, effect, locale, version, base_map, base_cfg hold no
// vehicle definitions and are not opened, the base ones weigh 8-9 GB), the results merged by vehicle.
//
// Names are the game's own where they can be had: locale.scs's strings (locale_strings.h), else a small brand map and a
// tidied model key.

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "game/locale_strings.h"
#include "game/mod_trucks.h"

namespace rr::game {

// One archive's part of the scan, for the log.
struct ArchiveScanInfo {
    std::string name;     // file name: "dlc_peterbilt_389.scs"
    std::string kind;     // "hashfs v2"
    std::size_t entries = 0;
    int trucks = 0;
    int cars = 0;
    int configs = 0;
    double ms = 0.0;
    std::string error;    // why it could not be opened
};

struct GameVehicleScan {
    std::vector<ModTruck> vehicles;       // trucks and cars merged across the archives, sorted by brand and model (cars carry `car`)
    std::vector<ArchiveScanInfo> archives; // in scan order
    std::vector<std::string> notes;        // what could not be read
    bool localeLoaded = false;
    std::size_t localeStrings = 0;
    std::string localeWhy;                 // why the locale was not read
    double scanMs = 0.0;
    int Trucks() const;
    int Cars() const;
    int Configs() const; // every ready configuration found (before the list drops the near-duplicates)
    bool Empty() const { return vehicles.empty(); }
};

// "def.scs" and "dlc_*.scs": the archives that can hold vehicle definitions (a file name, any case).
bool IsVehicleArchiveName(std::string_view fileName);

// The vehicle archives of a game's root folder, full paths, def.scs first and the dlc archives by name; empty when the folder
// cannot be read.
std::vector<std::string> ListVehicleArchives(const std::filesystem::path& gameRoot);

// The game's root folder from the path of a DLL in <root>\bin\win_x64\plugins (or of the executable in <root>\bin\win_x64):
// empty when the path does not have that shape.
std::filesystem::path GameRootFromModulePath(const std::filesystem::path& module);

// Scans `archives` (device paths) with `open`, and names the vehicles from the locale archive `localeDevice` (empty: none).
// Never throws for a file it cannot read: that is an entry of `archives` with an `error`.
GameVehicleScan ScanGameVehicles(const std::vector<std::string>& archives, const std::string& localeDevice, const DeviceOpener& open);

// A model as shown when the game's locale does not have it: the series key without its brand prefix, tidied
// ("vnl2018" -> "VNL 2018", "t680_2022" -> "T680 2022", "5700xe" -> "5700XE", "cascadia2019" -> "Cascadia 2019").
std::string PrettyModelKey(std::string_view key);

// Sets `brand` and `model` of every vehicle from the game's strings, the fallback otherwise.
void ApplyDisplayNames(std::vector<ModTruck>& vehicles, const LocaleStrings& strings);

// The configurations of `t` the list shows: the first of each cabin and chassis (the game ships a vehicle's company, desktop,
// dealer and used copies, and one per colour for the cars), preferring a loadable one from the company folder, then the desktop
// and dealer ones, the used ones and last the heavy/oversize ones. Indices into t.configs, in their order.
std::vector<std::size_t> DistinctConfigs(const ModTruck& t);

} // namespace rr::game
