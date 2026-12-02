#include "test_framework.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "game/game_vehicles.h"
#include "game/hashfs_archive.h"
#include "game/locale_strings.h"
#include "game/mod_trucks.h"
#include "game/sii.h"
#include "mod_archive_builders.h"

using namespace rr::game;

namespace {

ByteSource Source(std::string bytes) { return MemorySource(std::make_shared<const std::string>(std::move(bytes))); }

std::string Data(const char* id, const char* brandToken, const char* modelToken) {
    return std::string("SiiNunit\n{\naccessory_truck_data : ") + id + "\n{\n\tinfo[]: \"" + brandToken + "\"\n\tinfo[]: \"" + modelToken +
           "\"\n\n\tfallback[]: \"chassis|short.sii\"\n}\n}\n";
}

// A ready configuration under /def/vehicle/<kind>/<folder>/ (kind "truck" or "car").
std::string Config(const char* kind, const char* folder, const char* cabin, const char* chassis) {
    const std::string base = std::string("/def/vehicle/") + kind + "/" + folder;
    return "SiiNunit\n{\nvehicle : .cfg.vehicle\n{\n\taccessories[]: .data\n\taccessories[]: .cab\n\taccessories[]: .chs\n}\n"
           "vehicle_accessory : .data\n{\n\tdata_path: \"" + base + "/data.sii\"\n}\n"
           "vehicle_accessory : .cab\n{\n\tdata_path: \"" + base + "/cabin/" + cabin + ".sii\"\n}\n"
           "vehicle_accessory : .chs\n{\n\tdata_path: \"" + base + "/chassis/" + chassis + ".sii\"\n}\n}\n";
}

// American Truck Simulator's way: one DLC archive per truck (data.sii, and the ready configurations of company, dealer, desktop
// and used with the same cabin and chassis several times, one of them in a heavy folder).
std::map<std::string, std::string> TruckDlc() {
    return {
        {"def/vehicle/truck/peterbilt.389/data.sii", Data("vehicle.peterbilt.389", "@@brand_peterbilt@@", "@@series_peterbilt_389@@")},
        {"def/vehicle/truck_company/peterbilt_389_a.sii", Config("truck", "peterbilt.389", "duty", "short")},
        {"def/vehicle/truck_company/peterbilt_389_b.sii", Config("truck", "peterbilt.389", "standard", "long")},
        {"def/vehicle/truck_company/heavy/peterbilt_389.sii", Config("truck", "peterbilt.389", "exclusive", "long")},
        {"def/vehicle/truck_dealer/peterbilt/peterbilt_1.389.sii", Config("truck", "peterbilt.389", "standard", "long")},
        {"def/vehicle/truck_dealer/peterbilt/peterbilt_3.389.sii", Config("truck", "peterbilt.389", "exclusive", "long")},
        {"def/vehicle/truck_desktop/peterbilt_389.sii", Config("truck", "peterbilt.389", "exclusive", "long")},
        {"def/vehicle/truck_used/peterbilt/peterbilt_0.389.sii", Config("truck", "peterbilt.389", "duty", "short")},
    };
}

// The Road Trip Ford pack: cars only, no def/vehicle/truck at all.
std::map<std::string, std::string> CarDlc() {
    return {
        {"def/vehicle/car/ford.mustang_67/data.sii", Data("vehicle.ford.mustang_67", "@@brand_ford@@", "@@series_ford_mustang_1967@@")},
        {"def/vehicle/car/ford.mustang_67/cabin/fastback.sii", "SiiNunit { }"},
        {"def/vehicle/car/ford.f150_23/data.sii", Data("vehicle.ford.f150_23", "@@brand_ford@@", "@@series_ford_f150_2023@@")},
        {"def/vehicle/car/fallback.ford.sii", "SiiNunit { }"},
        {"def/vehicle/car_company/ford_mustang_67_red.sii", Config("car", "ford.mustang_67", "fastback", "rwd")},
        {"def/vehicle/car_company/ford_mustang_67_white.sii", Config("car", "ford.mustang_67", "fastback", "rwd")},
        {"def/vehicle/car_dealer/ford/ford_f150_23.sii", Config("car", "ford.f150_23", "supercrew", "4x4")},
        {"def/vehicle/car_desktop/ford_mustang_67.sii", Config("car", "ford.mustang_67", "fastback", "rwd")},
    };
}

// Euro Truck Simulator 2's dlc_bus.scs: buses only, no def/vehicle/truck (models under def/vehicle/bus, configurations under bus_*).
std::map<std::string, std::string> BusDlc() {
    return {
        {"def/vehicle/bus/man.lions_24/data.sii", Data("vehicle.man.lions_24", "@@brand_man@@", "@@series_man_lions_2024@@")},
        {"def/vehicle/bus/man.lions_24/cabin/121h4.sii", "SiiNunit { }"},
        {"def/vehicle/bus/fallback.man.sii", "SiiNunit { }"},
        {"def/vehicle/bus_desktop/man_lions_24.sii", Config("bus", "man.lions_24", "121h4", "121_4x2")},
        {"def/vehicle/bus_dealer/man/man_lions_24_a.sii", Config("bus", "man.lions_24", "121h4", "121_4x2")},
    };
}

// locale.scs's strings: the game's brand and series names (and a line the reader has to get past).
std::string CommonSui() {
    return "\tkey[]: \"pipe_char\"\n\tval[]: \"|\" #+ Helper\n\n"
           "# Truck brands\n"
           "\tkey[]: \"brand_peterbilt\"\n\tval[]: \"Peterbilt\"\n\n"
           "\tkey[]: \"brand_ford\"\n\tval[]: \"Ford\"\n\n"
           "\tkey[]: \"brand_intnational\"\t# not a typo, key is constructed from brand token\n\tval[]: \"International\"\n\n"
           "\tkey[]: \"series_peterbilt_389\"\n\tval[]: \"389\"\n\n"
           "\tkey[]: \"series_ford_mustang_1967\"\n\tval[]: \"Mustang 1967\"\n\n"
           "@include \"other.sui\"\n"
           "\tkey[]: \"orphan\"\n"
           "\tkey[]: \"series_ford_f150_2023\"\n\tval[]: \"F150 2023\"\n";
}

std::unique_ptr<ModArchive> Hash(const std::map<std::string, std::string>& files) { return OpenHashFsArchive(Source(rrtest::BuildHashFsV2(files))); }

const ModTruck* Find(const GameVehicleScan& scan, const std::string& id) {
    const auto it = std::find_if(scan.vehicles.begin(), scan.vehicles.end(), [&](const ModTruck& t) { return t.id == id; });
    return it == scan.vehicles.end() ? nullptr : &*it;
}

} // namespace

// The scan of a car's folders: def/vehicle/car/<folder>/data.sii and the configurations under car_*; off for a mod's files.
RR_TEST(GameVehicles_CarsAreFoundOnlyWhenAsked) {
    auto a = Hash(CarDlc());
    RR_CHECK(a != nullptr);
    if (!a) return;
    const ModScan trucksOnly = ScanModArchive(*a);
    RR_CHECK(trucksOnly.trucks.empty()); // a mod's list keeps to trucks
    ScanOptions options;
    options.cars = true;
    const ModScan scan = ScanModArchive(*a, options);
    RR_CHECK_EQ(scan.trucks.size(), std::size_t{2});
    if (scan.trucks.size() != 2) return;
    // sorted by brand and model: the F150 before the Mustang (as the data's own names, before the locale's)
    const ModTruck& mustang = scan.trucks[1];
    RR_CHECK(mustang.car);
    RR_CHECK_EQ(mustang.id, std::string("vehicle.ford.mustang_67"));
    RR_CHECK_EQ(mustang.folder, std::string("ford.mustang_67"));
    RR_CHECK_EQ(mustang.brandInfo, std::string("@@brand_ford@@"));
    RR_CHECK_EQ(mustang.modelInfo, std::string("@@series_ford_mustang_1967@@"));
    RR_CHECK_EQ(mustang.configs.size(), std::size_t{3}); // company x2 and desktop; the dealer has the F150 only
    for (const ModTruckConfig& c : mustang.configs) {
        RR_CHECK(c.loadable);
        RR_CHECK_EQ(c.cabin, std::string("fastback"));
        RR_CHECK_EQ(c.chassis, std::string("rwd"));
        RR_CHECK_EQ(c.accessories, 3);
        RR_CHECK_EQ(c.missingParts, 1); // its chassis file is not in the made-up archive (data.sii and the cabin are)
    }
    const ModTruck& f150 = scan.trucks[0];
    RR_CHECK(f150.car);
    RR_CHECK_EQ(f150.configs.size(), std::size_t{1});
    if (!f150.configs.empty()) RR_CHECK_EQ(f150.configs[0].path, std::string("/def/vehicle/car_dealer/ford/ford_f150_23.sii"));
}

// The buses of the game's own archives are found with ScanOptions::buses, as buses (not trucks, not cars); a mod's scan leaves them.
RR_TEST(GameVehicles_BusesAreFoundOnlyWhenAsked) {
    auto a = Hash(BusDlc());
    RR_CHECK(a != nullptr);
    if (!a) return;
    RR_CHECK(ScanModArchive(*a).trucks.empty());
    ScanOptions options;
    options.buses = true;
    const ModScan scan = ScanModArchive(*a, options);
    RR_CHECK_EQ(scan.trucks.size(), std::size_t{1});
    if (scan.trucks.empty()) return;
    const ModTruck& man = scan.trucks[0];
    RR_CHECK(man.bus);
    RR_CHECK(!man.car);
    RR_CHECK_EQ(man.id, std::string("vehicle.man.lions_24"));
    RR_CHECK_EQ(man.folder, std::string("man.lions_24"));
    RR_CHECK_EQ(man.configs.size(), std::size_t{2}); // desktop and dealer
    for (const ModTruckConfig& c : man.configs) {
        RR_CHECK(c.loadable);
        RR_CHECK_EQ(c.missingParts, 1); // its chassis is not in the made-up archive
    }
    SiiVehicleConfig c;
    RR_CHECK(ParseVehicleConfig(Config("bus", "man.lions_24", "121h4", "121_4x2"), c));
    RR_CHECK(c.bus && !c.car);
    RR_CHECK_EQ(c.model, std::string("man.lions_24"));
    RR_CHECK_EQ(c.cabin, std::string("121h4"));
}

// A vehicle config of a car names a data.sii under /def/vehicle/car/: the model folder and the car flag follow it.
RR_TEST(GameVehicles_ParseCarConfig) {
    SiiVehicleConfig c;
    RR_CHECK(ParseVehicleConfig(Config("car", "ford.mustang_67", "fastback", "rwd"), c));
    RR_CHECK(c.car);
    RR_CHECK_EQ(c.model, std::string("ford.mustang_67"));
    RR_CHECK_EQ(c.cabin, std::string("fastback"));
    RR_CHECK_EQ(c.chassis, std::string("rwd"));
    RR_CHECK(ParseVehicleConfig(Config("truck", "peterbilt.389", "duty", "short"), c));
    RR_CHECK(!c.car);
    RR_CHECK_EQ(c.model, std::string("peterbilt.389"));
}

RR_TEST(GameVehicles_LocaleStrings) {
    LocaleStrings s;
    RR_CHECK_EQ(ParseLocaleSui(CommonSui(), s), std::size_t{7}); // the orphan key has no value
    RR_CHECK_EQ(s.text["brand_intnational"], std::string("International"));
    RR_CHECK_EQ(s.text["series_ford_f150_2023"], std::string("F150 2023"));
    RR_CHECK_EQ(s.text["pipe_char"], std::string("|")); // the comment after the value is not part of it
    RR_CHECK_EQ(ResolveLocaleToken("@@brand_ford@@", s), std::string("Ford"));
    RR_CHECK_EQ(ResolveLocaleToken("  @@series_peterbilt_389@@ ", s), std::string("389"));
    RR_CHECK_EQ(ResolveLocaleToken("@@series_unknown@@", s), std::string());
    RR_CHECK_EQ(ResolveLocaleToken("Tatra", s), std::string()); // plain text is no token
    RR_CHECK_EQ(ResolveLocaleToken("@@@@", s), std::string());
    // read from locale/common.sui of an archive, a UTF-8 byte order mark dropped
    auto locale = Hash({{"locale/common.sui", "\xEF\xBB\xBF" + CommonSui()}, {"locale/en_us/local.sii", "SiiNunit { }"}});
    RR_CHECK(locale != nullptr);
    if (!locale) return;
    LocaleStrings loaded;
    std::string why;
    RR_CHECK(LoadLocaleStrings(*locale, loaded, &why));
    RR_CHECK_EQ(loaded.text.size(), std::size_t{7});
    auto empty = Hash({{"def/x.sii", "SiiNunit { }"}});
    LocaleStrings none;
    RR_CHECK(!LoadLocaleStrings(*empty, none, &why));
    RR_CHECK(!why.empty());
}

// The names the game shows where its locale has them, a tidied key where it does not.
RR_TEST(GameVehicles_DisplayNames) {
    RR_CHECK_EQ(PrettyModelKey("vnl2018"), std::string("VNL 2018"));
    RR_CHECK_EQ(PrettyModelKey("t680_2022"), std::string("T680 2022"));
    RR_CHECK_EQ(PrettyModelKey("t680 2022"), std::string("T680 2022"));
    RR_CHECK_EQ(PrettyModelKey("5700xe"), std::string("5700XE"));
    RR_CHECK_EQ(PrettyModelKey("cascadia2019"), std::string("Cascadia 2019"));
    RR_CHECK_EQ(PrettyModelKey("vnr e"), std::string("VNR E"));
    RR_CHECK_EQ(PrettyModelKey("xf euro6"), std::string("XF Euro6"));
    RR_CHECK_EQ(PrettyModelKey("lonestar"), std::string("Lonestar"));
    RR_CHECK_EQ(PrettyModelKey("2021"), std::string("2021"));
    RR_CHECK_EQ(PrettyModelKey("mustang_1967"), std::string("Mustang 1967"));
    RR_CHECK_EQ(PrettyModelKey(""), std::string());

    std::vector<ModTruck> v(4);
    v[0].brandInfo = "@@brand_intnational@@"; // the game's own key for International
    v[0].modelInfo = "@@series_intnational_lonestar@@"; // not in the (empty) locale below
    v[1].brandInfo = "@@brand_westernstar@@";
    v[1].modelInfo = "@@series_westernstar_5700xe@@";
    v[2].brandInfo = "@@brand_peterbilt@@";
    v[2].modelInfo = "@@series_peterbilt_389@@";
    v[3].brandInfo = "Tatra"; // a mod-like plain text: kept as written
    v[3].modelInfo = "Phoenix";
    ApplyDisplayNames(v, LocaleStrings{});
    RR_CHECK_EQ(v[0].brand, std::string("International")); // the brand map covers the game's typo'd key
    RR_CHECK_EQ(v[0].model, std::string("Lonestar"));
    RR_CHECK_EQ(v[1].brand, std::string("Western Star"));
    RR_CHECK_EQ(v[1].model, std::string("5700XE"));
    RR_CHECK_EQ(v[2].brand, std::string("Peterbilt"));
    RR_CHECK_EQ(v[2].model, std::string("389"));
    RR_CHECK_EQ(v[3].brand, std::string("Tatra"));
    RR_CHECK_EQ(v[3].model, std::string("Phoenix"));
    LocaleStrings s;
    s.text["series_intnational_lonestar"] = "LoneStar";
    s.text["brand_westernstar"] = "Western Star Trucks";
    ApplyDisplayNames(v, s);
    RR_CHECK_EQ(v[0].model, std::string("LoneStar"));
    RR_CHECK_EQ(v[1].brand, std::string("Western Star Trucks"));
}

// The rows the list shows: the first of each cabin and chassis, a company one before the others, the heavy ones last.
RR_TEST(GameVehicles_DistinctConfigs) {
    auto a = Hash(TruckDlc());
    RR_CHECK(a != nullptr);
    if (!a) return;
    const ModScan scan = ScanModArchive(*a);
    RR_CHECK_EQ(scan.trucks.size(), std::size_t{1});
    if (scan.trucks.size() != 1) return;
    const ModTruck& t = scan.trucks[0];
    RR_CHECK_EQ(t.configs.size(), std::size_t{7});
    const std::vector<std::size_t> rows = DistinctConfigs(t);
    RR_CHECK_EQ(rows.size(), std::size_t{3}); // duty/short, standard/long, exclusive/long
    std::vector<std::string> paths;
    for (const std::size_t i : rows) paths.push_back(t.configs[i].path);
    // duty/short: the company copy over the used one; standard/long: the company one over the dealer's; exclusive/long: no company
    // copy outside the heavy folder, so the desktop one over the dealer's and the heavy
    RR_CHECK(std::find(paths.begin(), paths.end(), "/def/vehicle/truck_company/peterbilt_389_a.sii") != paths.end());
    RR_CHECK(std::find(paths.begin(), paths.end(), "/def/vehicle/truck_company/peterbilt_389_b.sii") != paths.end());
    RR_CHECK(std::find(paths.begin(), paths.end(), "/def/vehicle/truck_desktop/peterbilt_389.sii") != paths.end());
    // in the configurations' own order (by cabin, chassis, path)
    RR_CHECK(std::is_sorted(rows.begin(), rows.end()));
    // a configuration the console cannot take is chosen last
    ModTruck u;
    u.configs.resize(2);
    u.configs[0].path = "/def/vehicle/truck_company/with space.sii";
    u.configs[0].cabin = "a";
    u.configs[0].loadable = false;
    u.configs[1].path = "/def/vehicle/truck_used/x.sii";
    u.configs[1].cabin = "a";
    const std::vector<std::size_t> pick = DistinctConfigs(u);
    RR_CHECK_EQ(pick.size(), std::size_t{1});
    if (!pick.empty()) RR_CHECK_EQ(pick[0], std::size_t{1});
}

RR_TEST(GameVehicles_ArchiveNamesAndRoot) {
    RR_CHECK(IsVehicleArchiveName("def.scs"));
    RR_CHECK(IsVehicleArchiveName("DEF.SCS"));
    RR_CHECK(IsVehicleArchiveName("dlc_peterbilt_389.scs"));
    RR_CHECK(IsVehicleArchiveName("dlc_rt_ford.scs"));
    for (const char* skipped : {"base.scs", "base_vehicle.scs", "base_share.scs", "base_map.scs", "base_cfg.scs", "core.scs", "effect.scs", "locale.scs",
                                "version.scs", "def.scs.bak", "dlc_x.zip", "mod_dlc_x.scs", "dlc_.txt"})
        RR_CHECK(!IsVehicleArchiveName(skipped));

    // GameRootFromModulePath: <root>\bin\win_x64\plugins\<dll> and <root>\bin\win_x64\<exe>
    RR_CHECK_EQ(GameRootFromModulePath("C:\\Steam\\common\\American Truck Simulator\\bin\\win_x64\\plugins\\RealisticRainDev.dll").generic_string(),
                std::string("C:/Steam/common/American Truck Simulator"));
    RR_CHECK_EQ(GameRootFromModulePath("F:\\SteamLibrary\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe").generic_string(),
                std::string("F:/SteamLibrary/common/Euro Truck Simulator 2"));
    RR_CHECK_EQ(GameRootFromModulePath("C:\\Steam\\common\\ATS\\BIN\\WIN_X64\\Plugins\\x.dll").generic_string(), std::string("C:/Steam/common/ATS"));
    RR_CHECK(GameRootFromModulePath("C:\\build\\RealisticRainDev.dll").empty());
    RR_CHECK(GameRootFromModulePath("C:\\game\\plugins\\x.dll").empty());
    RR_CHECK(GameRootFromModulePath("").empty());

    // ListVehicleArchives: def.scs first, then the dlc archives by name; nothing else, folders and unreadable roots included
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "rr_test_game_root";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "dlc_not_a_file.scs", ec);
    for (const char* name : {"dlc_zeta.scs", "base.scs", "dlc_alpha.scs", "def.scs", "locale.scs", "core.scs", "readme.txt"}) std::ofstream(root / name) << "x";
    const std::vector<std::string> list = ListVehicleArchives(root);
    RR_CHECK_EQ(list.size(), std::size_t{3});
    if (list.size() == 3) {
        RR_CHECK(std::filesystem::path(list[0]).filename() == "def.scs");
        RR_CHECK(std::filesystem::path(list[1]).filename() == "dlc_alpha.scs");
        RR_CHECK(std::filesystem::path(list[2]).filename() == "dlc_zeta.scs");
    }
    std::filesystem::remove_all(root, ec);
    RR_CHECK(ListVehicleArchives(root).empty());
}

// The whole scan on synthetic archives: a truck DLC, the car DLC, a DLC with parts only, one that cannot be opened, the same truck
// in two archives (its configurations merged) and the game's own names from locale.scs.
RR_TEST(GameVehicles_ScanGameVehicles) {
    std::map<std::string, std::string> extra = {
        // a second archive with more configurations of the same truck, one already known
        {"def/vehicle/truck_company/peterbilt_389_c.sii", Config("truck", "peterbilt.389", "sleeper", "long")},
        {"def/vehicle/truck_company/peterbilt_389_a.sii", Config("truck", "peterbilt.389", "duty", "short")},
    };
    std::map<std::string, std::string> parts = {{"def/vehicle/truck/peterbilt.389/accessory/mirror/shape1.sii", "SiiNunit { }"}};
    std::map<std::string, std::map<std::string, std::string>> devices = {
        {"G:/game/def.scs", {{"def/vehicle/truck/fallback.sii", "SiiNunit { }"}}},
        {"G:/game/dlc_peterbilt_389.scs", TruckDlc()},
        {"G:/game/dlc_rt_ford.scs", CarDlc()},
        {"G:/game/dlc_extra.scs", extra},
        {"G:/game/dlc_parts.scs", parts},
        {"G:/game/locale.scs", {{"locale/common.sui", CommonSui()}}},
    };
    const DeviceOpener open = [&](const std::string& device, std::string& why) -> std::unique_ptr<ModArchive> {
        const auto it = devices.find(device);
        if (it == devices.end()) {
            why = "cannot open (error 2)";
            return nullptr;
        }
        return Hash(it->second);
    };
    const std::vector<std::string> archives = {"G:/game/def.scs", "G:/game/dlc_extra.scs", "G:/game/dlc_parts.scs", "G:/game/dlc_gone.scs",
                                               "G:/game/dlc_peterbilt_389.scs", "G:/game/dlc_rt_ford.scs"};
    const GameVehicleScan scan = ScanGameVehicles(archives, "G:/game/locale.scs", open);
    RR_CHECK_EQ(scan.archives.size(), std::size_t{6});
    RR_CHECK(scan.localeLoaded);
    RR_CHECK_EQ(scan.localeStrings, std::size_t{7});
    RR_CHECK_EQ(scan.Trucks(), 1);
    RR_CHECK_EQ(scan.Cars(), 2);
    // dlc_extra holds configurations of a truck it does not hold: dropped there (a configuration counts only with its truck in the
    // same archive), so the truck's own archive gives its 7
    RR_CHECK_EQ(scan.Configs(), 7 + 4);
    int failed = 0;
    for (const ArchiveScanInfo& a : scan.archives) failed += a.error.empty() ? 0 : 1;
    RR_CHECK_EQ(failed, 1);
    RR_CHECK(scan.archives[3].name == "dlc_gone.scs" && !scan.archives[3].error.empty());
    RR_CHECK(!scan.notes.empty() && scan.notes[0].find("dlc_gone.scs") != std::string::npos);
    const ModTruck* pb = Find(scan, "vehicle.peterbilt.389");
    RR_CHECK(pb != nullptr);
    if (pb) {
        RR_CHECK_EQ(pb->brand, std::string("Peterbilt"));
        RR_CHECK_EQ(pb->model, std::string("389"));
        RR_CHECK(!pb->car);
    }
    const ModTruck* must = Find(scan, "vehicle.ford.mustang_67");
    RR_CHECK(must != nullptr);
    if (must) {
        RR_CHECK(must->car);
        RR_CHECK_EQ(must->brand, std::string("Ford"));
        RR_CHECK_EQ(must->model, std::string("Mustang 1967"));
    }
    const ModTruck* f150 = Find(scan, "vehicle.ford.f150_23");
    RR_CHECK(f150 != nullptr && f150->model == "F150 2023");

    // without a locale archive: tidied keys, and the reason kept
    const GameVehicleScan bare = ScanGameVehicles({"G:/game/dlc_rt_ford.scs"}, "", open);
    RR_CHECK(!bare.localeLoaded);
    RR_CHECK(!bare.localeWhy.empty());
    const ModTruck* m2 = Find(bare, "vehicle.ford.mustang_67");
    RR_CHECK(m2 != nullptr);
    if (m2) {
        RR_CHECK_EQ(m2->brand, std::string("Ford"));
        RR_CHECK_EQ(m2->model, std::string("Mustang 1967")); // "ford_mustang_1967" with the brand dropped, tidied
    }
    // nothing found: an empty result, not a failure
    const GameVehicleScan nothing = ScanGameVehicles({"G:/game/def.scs", "G:/game/dlc_parts.scs"}, "", open);
    RR_CHECK(nothing.Empty());
    RR_CHECK(ScanGameVehicles({}, "", open).Empty());
}

// The same truck in two archives has its configurations merged once; two models the game names alike are told apart.
RR_TEST(GameVehicles_MergeAndTwins) {
    std::map<std::string, std::map<std::string, std::string>> devices;
    // base truck in the first archive with one configuration, an extra configuration of the same truck in the second archive
    // (the truck's own folder is there too, as a DLC that ships its own copy of the data would)
    devices["a.scs"] = {{"def/vehicle/truck/iveco.hiway/data.sii", Data("vehicle.iveco.hiway", "@@brand_iveco@@", "@@series_iveco_stralis@@")},
                        {"def/vehicle/truck_company/hiway_a.sii", Config("truck", "iveco.hiway", "high", "4x2")},
                        {"def/vehicle/truck/iveco.stralis/data.sii", Data("vehicle.iveco.stralis", "@@brand_iveco@@", "@@series_iveco_stralis@@")},
                        {"def/vehicle/truck_company/stralis_a.sii", Config("truck", "iveco.stralis", "high", "4x2")}};
    devices["b.scs"] = {{"def/vehicle/truck/iveco.hiway/data.sii", Data("vehicle.iveco.hiway", "@@brand_iveco@@", "@@series_iveco_stralis@@")},
                        {"def/vehicle/truck_company/hiway_a.sii", Config("truck", "iveco.hiway", "high", "4x2")},
                        {"def/vehicle/truck_company/hiway_b.sii", Config("truck", "iveco.hiway", "low", "6x2")}};
    devices["locale.scs"] = {{"locale/common.sui", "\tkey[]: \"brand_iveco\"\n\tval[]: \"Iveco\"\n\tkey[]: \"series_iveco_stralis\"\n\tval[]: \"Stralis\"\n"}};
    const DeviceOpener open = [&](const std::string& device, std::string&) -> std::unique_ptr<ModArchive> { return Hash(devices[device]); };
    const GameVehicleScan scan = ScanGameVehicles({"a.scs", "b.scs"}, "locale.scs", open);
    RR_CHECK_EQ(scan.vehicles.size(), std::size_t{2});
    const ModTruck* hiway = Find(scan, "vehicle.iveco.hiway");
    RR_CHECK(hiway != nullptr);
    if (hiway) {
        RR_CHECK_EQ(hiway->configs.size(), std::size_t{2}); // hiway_a once, hiway_b added
        RR_CHECK_EQ(hiway->model, std::string("Stralis (hiway)"));
    }
    const ModTruck* stralis = Find(scan, "vehicle.iveco.stralis");
    RR_CHECK(stralis != nullptr && stralis->model == "Stralis (stralis)");
}

// The brand map's American Truck Simulator entries (the game's own key for International is "intnational").
RR_TEST(GameVehicles_AtsBrandNames) {
    RR_CHECK_EQ(SiiBrandName("@@brand_intnational@@"), std::string("International"));
    RR_CHECK_EQ(SiiBrandName("@@brand_westernstar@@"), std::string("Western Star"));
    RR_CHECK_EQ(SiiBrandName("@@brand_ram@@"), std::string("RAM"));
    RR_CHECK_EQ(SiiBrandName("@@brand_kenworth@@"), std::string("Kenworth"));
    RR_CHECK_EQ(SiiBrandName("@@brand_freightliner@@"), std::string("Freightliner"));
    RR_CHECK_EQ(SiiBrandName("@@brand_ford@@"), std::string("Ford"));
}
