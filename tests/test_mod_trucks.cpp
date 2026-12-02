#include "test_framework.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "game/hashfs_archive.h"
#include "game/mod_trucks.h"
#include "game/zip_archive.h"
#include "mod_archive_builders.h"

using namespace rr::game;

namespace {

std::string TruckData(const char* id, const char* brand, const char* model) {
    return std::string("SiiNunit\n{\naccessory_truck_data : ") + id + "\n{\n\tinfo[]: \"" + brand + "\"\n\tinfo[]: \"" + model +
           "\"\n\tfallback[]: \"cabin|high.sii\"\n}\n}\n";
}

// A configuration of `folder` with the given cabin, chassis and an extra part.
std::string Config(const char* folder, const char* cabin, const char* chassis, const char* extra = nullptr) {
    std::string s = "SiiNunit\n{\nvehicle : .cfg.truck\n{\n\taccessories[]: .data\n\taccessories[]: .cab\n\taccessories[]: .chs\n";
    if (extra) s += "\taccessories[]: .extra\n";
    s += "}\n";
    s += std::string("vehicle_accessory : .data\n{\n\tdata_path: \"/def/vehicle/truck/") + folder + "/data.sii\"\n}\n";
    s += std::string("vehicle_accessory : .cab\n{\n\tdata_path: \"/def/vehicle/truck/") + folder + "/cabin/" + cabin + ".sii\"\n}\n";
    s += std::string("vehicle_accessory : .chs\n{\n\tdata_path: \"/def/vehicle/truck/") + folder + "/chassis/" + chassis + ".sii\"\n}\n";
    if (extra) s += std::string("vehicle_accessory : .extra\n{\n\tdata_path: \"") + extra + "\"\n}\n";
    return s + "}\n";
}

// A made-up mod: two trucks (one without a ready configuration), parts for a truck of the game, ready configurations in
// truck_dealer, truck_company and truck_used (one with a blank in its path), one of a truck of the game, one encrypted.
std::map<std::string, std::string> ModFiles() {
    return {
        {"manifest.sii", "SiiNunit\n{\nmod_package : .package_name\n{\n}\n}\n"},
        {"def/vehicle/truck/mod_truck/data.sii", TruckData("vehicle.mod_truck", "@@brand_scania@@", "Classic")},
        {"def/vehicle/truck/mod_truck/cabin/high.sii", "SiiNunit { }"},
        {"def/vehicle/truck/mod_truck/chassis/6x2.sii", "SiiNunit { }"},
        {"def/vehicle/truck/mod_truck/chassis/4x2.sii", "SiiNunit { }"},
        {"def/vehicle/truck/lonely/data.sii", TruckData("vehicle.lonely", "Tatra", "Phoenix")},
        {"def/vehicle/truck/scania.r/accessory/gps/shape1.sii", "SiiNunit { }"}, // parts for the game's truck: no truck
        {"def/vehicle/truck_dealer/test/mod_6x2.sii", Config("mod_truck", "high", "6x2")},
        {"def/vehicle/truck_company/mod_4x2.sii", Config("mod_truck", "high", "4x2", "/def/vehicle/truck/mod_truck/engine/missing.sii")},
        {"def/vehicle/truck_company/game_daf.sii", Config("daf.xf", "space", "4x2")},
        {"def/vehicle/truck_used/test/with space.sii", Config("mod_truck", "high", "6x2")},
        {"def/vehicle/truck_dealer/test/locked.sii", std::string("ScsC\x01\x02\x03\x04", 8)},
        {"vehicle/truck/mod_truck/cabin.pmd", std::string(5000, '\x02')},
    };
}

void CheckScan(const ModScan& scan, const char* kind) {
    RR_CHECK_EQ(scan.kind, std::string(kind));
    RR_CHECK_EQ(scan.trucks.size(), std::size_t{2});
    if (scan.trucks.size() != 2) return;
    // sorted by brand and model: "Scania Classic", "Tatra Phoenix"
    const ModTruck& t = scan.trucks[0];
    RR_CHECK_EQ(t.folder, std::string("mod_truck"));
    RR_CHECK_EQ(t.id, std::string("vehicle.mod_truck"));
    RR_CHECK_EQ(t.brand, std::string("Scania"));
    RR_CHECK_EQ(t.model, std::string("Classic"));
    RR_CHECK_EQ(t.configs.size(), std::size_t{3});
    if (t.configs.size() == 3) {
        // by cabin, chassis, path
        RR_CHECK_EQ(t.configs[0].path, std::string("/def/vehicle/truck_company/mod_4x2.sii"));
        RR_CHECK_EQ(t.configs[0].chassis, std::string("4x2"));
        RR_CHECK_EQ(t.configs[0].cabin, std::string("high"));
        RR_CHECK_EQ(t.configs[0].accessories, 4);
        RR_CHECK_EQ(t.configs[0].missingParts, 1);
        RR_CHECK(t.configs[0].loadable);
        RR_CHECK_EQ(t.configs[1].path, std::string("/def/vehicle/truck_dealer/test/mod_6x2.sii"));
        RR_CHECK_EQ(t.configs[1].missingParts, 0);
        RR_CHECK(t.configs[1].loadable);
        RR_CHECK_EQ(t.configs[2].path, std::string("/def/vehicle/truck_used/test/with space.sii"));
        RR_CHECK(!t.configs[2].loadable);
        RR_CHECK(t.configs[2].why.find("blank") != std::string::npos);
    }
    const ModTruck& lonely = scan.trucks[1];
    RR_CHECK_EQ(lonely.id, std::string("vehicle.lonely"));
    RR_CHECK_EQ(lonely.brand, std::string("Tatra"));
    RR_CHECK(lonely.configs.empty());
    RR_CHECK_EQ(scan.siiSkipped, 1); // the encrypted one
    RR_CHECK(!scan.notes.empty() && scan.notes[0].find("locked.sii") != std::string::npos);
}

ByteSource Source(std::string bytes) { return MemorySource(std::make_shared<const std::string>(std::move(bytes))); }

} // namespace

RR_TEST(ModTrucks_FoundInZipAndHashFs) {
    const auto files = ModFiles();
    std::vector<rrtest::ZipItem> items;
    bool deflate = false;
    for (const auto& [name, data] : files) items.push_back({name, data, deflate = !deflate}); // every other one deflated
    auto zip = OpenZipArchive(Source(rrtest::BuildZip(items)));
    RR_CHECK(zip != nullptr);
    if (zip) CheckScan(ScanModArchive(*zip), "zip");
    auto v1 = OpenHashFsArchive(Source(rrtest::BuildHashFsV1(files, true, true)));
    RR_CHECK(v1 != nullptr);
    if (v1) CheckScan(ScanModArchive(*v1), "hashfs v1");
    auto v2 = OpenHashFsArchive(Source(rrtest::BuildHashFsV2(files)));
    RR_CHECK(v2 != nullptr);
    if (v2) CheckScan(ScanModArchive(*v2), "hashfs v2");
}

// Mods without a truck: parts only, or a HashFS archive packed without directory entries (noted: it cannot be searched).
RR_TEST(ModTrucks_NoTruckMods) {
    const std::map<std::string, std::string> parts = {
        {"manifest.sii", "SiiNunit { }"},
        {"def/vehicle/truck/daf.xf/accessory/gps/shape1.sii", "SiiNunit { }"},
        {"def/vehicle/truck_company/game_daf.sii", Config("daf.xf", "space", "4x2")},
    };
    std::vector<rrtest::ZipItem> items;
    for (const auto& [name, data] : parts) items.push_back({name, data, false});
    auto zip = OpenZipArchive(Source(rrtest::BuildZip(items)));
    RR_CHECK(zip != nullptr);
    if (zip) {
        const ModScan scan = ScanModArchive(*zip);
        RR_CHECK(scan.trucks.empty());
        RR_CHECK(scan.notes.empty());
        RR_CHECK_EQ(scan.siiRead, 0); // configurations are read only for a mod with a truck
    }
    auto bare = OpenHashFsArchive(Source(rrtest::BuildHashFsV1(ModFiles(), false, false)));
    RR_CHECK(bare != nullptr);
    if (bare) {
        RR_CHECK(!bare->Listable());
        const ModScan scan = ScanModArchive(*bare);
        RR_CHECK(scan.trucks.empty());
        RR_CHECK_EQ(scan.notes.size(), std::size_t{1});
        RR_CHECK(!scan.notes.empty() && scan.notes[0].find("without directory entries") != std::string::npos);
    }
    // directory entries but no def folder (textures only): nothing to note
    std::string textures = rrtest::BuildHashFsV1({{"material/environment/rain.tobj", "tobj"}, {"material/environment/rain.dds", "dds"}});
    auto noDef = OpenHashFsArchive(Source(textures));
    RR_CHECK(noDef != nullptr);
    if (noDef) {
        RR_CHECK(noDef->Listable());
        const ModScan scan = ScanModArchive(*noDef);
        RR_CHECK(scan.trucks.empty());
        RR_CHECK(scan.notes.empty());
    }
}

RR_TEST(ModTrucks_CatalogFromTheLog) {
    ModLogState log;
    log.profileSelected = true;
    log.profile = "RainTest";
    log.mods = {{"mem:truck", "Truck Mod", "pkg.a", "1.0", "Steam Workshop", "Someone", "111"},
                {"mem:missing", "Gone", "pkg.b", "2", "User mods", "", ""},
                {"", "No Device", "pkg.c", "3", "User mods", "", ""}};
    const std::string zipBytes = [] {
        std::vector<rrtest::ZipItem> items;
        for (const auto& [name, data] : ModFiles()) items.push_back({name, data, false});
        return rrtest::BuildZip(items);
    }();
    int opened = 0;
    const ModCatalog cat = BuildModCatalog(log, [&](const std::string& device, std::string& why) -> std::unique_ptr<ModArchive> {
        ++opened;
        if (device == "mem:truck") return OpenZipArchive(Source(zipBytes), &why);
        why = "cannot open (error 2)";
        return nullptr;
    });
    RR_CHECK_EQ(opened, 2);
    RR_CHECK_EQ(cat.mods.size(), std::size_t{3});
    if (cat.mods.size() != 3) return;
    RR_CHECK(cat.mods[0].opened);
    RR_CHECK_EQ(cat.mods[0].scan.trucks.size(), std::size_t{2});
    RR_CHECK(!cat.mods[1].opened);
    RR_CHECK_EQ(cat.mods[1].openError, std::string("cannot open (error 2)"));
    RR_CHECK(!cat.mods[2].opened);
    RR_CHECK(!cat.mods[2].openError.empty());
    RR_CHECK_EQ(cat.Trucks(), 2);
    RR_CHECK_EQ(cat.Rows(), 4); // three configurations of mod_truck, one row for the truck without any
    RR_CHECK(cat.scanMs >= 0.0);
}

RR_TEST(ModTrucks_ConsoleSafePaths) {
    std::string why;
    RR_CHECK(ConsoleSafePath("/def/vehicle/truck_dealer/scania/s113.sii"));
    RR_CHECK(!ConsoleSafePath("/def/vehicle/truck_dealer/my truck.sii", &why));
    RR_CHECK(!ConsoleSafePath("/def/vehicle/a\"b.sii", &why));
    RR_CHECK(!ConsoleSafePath("/def/vehicle/a;quit.sii", &why));
    RR_CHECK(!ConsoleSafePath("def/vehicle/relative.sii", &why));
    RR_CHECK(!ConsoleSafePath("", &why));
}

namespace {

// An archive made of a table of folders; the folders named in `broken`, and those below them, cannot be listed (a damaged
// table, a directory entry a HashFS packer left out).
class StubArchive final : public ModArchive {
public:
    std::map<std::string, std::vector<ArchiveEntry>> dirs;
    std::vector<std::string> broken;
    const char* Kind() const override { return "stub"; }
    std::size_t EntryCount() const override { return dirs.size(); }
    bool List(std::string_view dir, std::vector<ArchiveEntry>& out) override {
        out.clear();
        const std::string key = NormalizeArchivePath(dir);
        for (const std::string& b : broken) // a folder that cannot be listed takes the ones below it along
            if (key == b || (key.size() > b.size() && key.compare(0, b.size(), b) == 0 && key[b.size()] == '/') || b.empty()) return false;
        const auto it = dirs.find(key);
        if (it == dirs.end()) return false;
        out = it->second;
        return true;
    }
    ReadResult Read(std::string_view, std::size_t) override { return {}; }
    bool Exists(std::string_view) override { return false; }
};

StubArchive TruckFolders() {
    StubArchive a;
    a.dirs[""] = {{"def", true}, {"manifest.sii", false}};
    a.dirs["def"] = {{"vehicle", true}};
    a.dirs["def/vehicle"] = {{"truck", true}};
    a.dirs["def/vehicle/truck"] = {};
    return a;
}

bool HasNote(const ModScan& scan, const char* part) {
    for (const std::string& n : scan.notes)
        if (n.find(part) != std::string::npos) return true;
    return false;
}

} // namespace

// A listable archive whose listing fails on the way to def/vehicle/truck gets a note naming the folder, when the folder above
// names it; one that simply has no such folder (a mod of sounds) gets none, and neither does one whose root does not list
// either (the game's own HashFS packs lack their root entry, so nothing proves a def folder is there).
RR_TEST(ModTrucks_ListingFailureOnTheWayIsNoted) {
    {
        StubArchive a = TruckFolders();
        const ModScan scan = ScanModArchive(a);
        RR_CHECK(scan.trucks.empty());
        RR_CHECK(scan.notes.empty());
    }
    for (const char* broken : {"def", "def/vehicle", "def/vehicle/truck"}) {
        StubArchive a = TruckFolders();
        a.broken.push_back(broken);
        const ModScan scan = ScanModArchive(a);
        RR_CHECK(scan.trucks.empty());
        RR_CHECK_EQ(scan.notes.size(), std::size_t{1});
        RR_CHECK(HasNote(scan, (std::string("cannot list ") + broken + ":").c_str()));
    }
    {   // nothing lists, the root included: no claim
        StubArchive a = TruckFolders();
        a.broken.push_back("");
        const ModScan scan = ScanModArchive(a);
        RR_CHECK(scan.trucks.empty());
        RR_CHECK(scan.notes.empty());
    }
    {   // a root without def
        StubArchive a;
        a.dirs[""] = {{"sound", true}};
        RR_CHECK(ScanModArchive(a).notes.empty());
    }
    {   // def without vehicle, vehicle without truck (parts in truck_dealer only)
        StubArchive a;
        a.dirs[""] = {{"def", true}};
        a.dirs["def"] = {{"camera", true}};
        RR_CHECK(ScanModArchive(a).notes.empty());
        a.dirs["def"] = {{"vehicle", true}};
        a.dirs["def/vehicle"] = {{"truck_dealer", true}};
        RR_CHECK(ScanModArchive(a).notes.empty());
    }
}

// Rows of one truck that would read alike are told apart by their folder.
RR_TEST(ModTrucks_ConfigLabelsTellEqualRowsApart) {
    auto config = [](const char* path, const char* cabin, const char* chassis) {
        ModTruckConfig c;
        c.path = path;
        c.cabin = cabin;
        c.chassis = chassis;
        return c;
    };
    ModTruck t;
    t.configs = {config("/def/vehicle/truck_company/a.sii", "high_roof", "4x2"),
                 config("/def/vehicle/truck_company/b.sii", "high_roof", "6x2"),
                 config("/def/vehicle/truck_dealer/test/c.sii", "low", "4x2")};
    std::vector<std::string> labels = ConfigLabels(t, "Brand Model");
    RR_CHECK_EQ(labels.size(), std::size_t{3});
    if (labels.size() == 3) {
        RR_CHECK_EQ(labels[0], std::string("Brand Model  \xC2\xB7  high roof  \xC2\xB7  4x2"));
        RR_CHECK_EQ(labels[1], std::string("Brand Model  \xC2\xB7  high roof  \xC2\xB7  6x2"));
        RR_CHECK_EQ(labels[2], std::string("Brand Model  \xC2\xB7  low"));
    }
    // the same cabin, chassis and file stem in two folders
    t.configs = {config("/def/vehicle/truck_company/same.sii", "low", "4x2"), config("/def/vehicle/truck_company_uk/same.sii", "low", "4x2"),
                 config("/def/vehicle/truck_dealer/other/x.sii", "high", "4x2")};
    labels = ConfigLabels(t, "B M");
    RR_CHECK_EQ(labels.size(), std::size_t{3});
    if (labels.size() == 3) {
        RR_CHECK_EQ(labels[0], std::string("B M  \xC2\xB7  low  \xC2\xB7  4x2  \xC2\xB7  same  \xC2\xB7  truck_company"));
        RR_CHECK_EQ(labels[1], std::string("B M  \xC2\xB7  low  \xC2\xB7  4x2  \xC2\xB7  same  \xC2\xB7  truck_company_uk"));
        RR_CHECK_EQ(labels[2], std::string("B M  \xC2\xB7  high"));
        RR_CHECK(labels[0] != labels[1]);
    }
}
