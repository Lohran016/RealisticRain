#include "test_framework.h"

#include <string>

#include "game/game_log.h"

using namespace rr::game;

namespace {

// A made-up launch in the shape of the game's log: a profile with one mod, then the test profile chosen, the mod manager
// reading every mod (mounts without the "[mods] Active" line), the profile chosen again with two mods, and the mod manager's
// reading after the mod pool line.
const char kLog[] =
    "00:00:01.484 : [ufs] Home directory: 'C:/Users/Test/Documents/Euro Truck Simulator 2'.\n"
    "00:00:10.000 : Set profile finished: 'Other'\n"
    "00:00:10.010 : New profile selected: 'Other'\n"
    "00:00:12.000 : [mods] Active 1 mods (local: 1, workshop: 0)\n"
    "00:00:12.001 : [fs] device C:/Users/Test/Documents/Euro Truck Simulator 2/mod/old.scs mounted to mod pool.\n"
    "00:00:12.001 : [mod_package_manager] Mod \"Old\" has been mounted. (package_name: old, version: 1.0, source: User mods)\n"
    "00:00:12.002 : [ufs] mod pool: 1 packs, 10 files, 2 dirs\n"
    "00:00:20.000 : Set profile finished: 'RainTest'\n"
    "00:00:20.010 : New profile selected: 'RainTest'\n"
    "00:00:21.000 : [zipfs] a.zip: Created, 10 entries\n"
    "00:00:21.000 : [fs] device D:/Steam/steamapps/workshop/content/227300/3000000111/a.zip mounted to mod pool.\n"
    "00:00:21.000 : [zipfs] a.zip: Unmounted\n"
    "00:00:21.001 : [fs] device D:/Steam/steamapps/workshop/content/227300/222/universal mounted to mod pool.\n"
    "00:00:21.500 : [fs] device D:/Steam/steamapps/workshop/content/227300/3000000111/a.zip mounted to mod pool.\n"
    "00:00:21.500 : [mod_package_manager] Mod \"Truck A\" has been mounted. (package_name: mod_workshop_package.000000000000006F, version: 2.0, source: Steam Workshop)\n"
    "00:00:21.501 : <WARNING> [mods] No display_name defined in local_pack. Using package name instead.\n"
    "00:00:21.502 : [fs] device D:/Steam/steamapps/workshop/content/227300/222/universal mounted to mod pool.\n"
    "00:00:21.502 : [mod_package_manager] Mod \"Flares, HD\" has been mounted. (package_name: mod_workshop_package.00000000000000DE, version: 3.0, source: Steam Workshop)\n"
    "00:00:22.000 : Requested profile is already current profile.\n"
    "00:00:22.010 : New profile selected: 'RainTest'\n"
    "00:00:23.000 : [mods] Active 2 mods (local: 1, workshop: 1)\n"
    "00:00:23.000 : [mods] Active workshop mod ID 3000000111 (name: Truck A, version: 2.0, author: Someone)\n"
    "00:00:23.000 : [mods] Active local mod local_pack (name: Local Pack, version: 1.1, author: Me, Myself)\n"
    "00:00:23.010 : [zipfs] a.zip: Created, 10 entries\n"
    "00:00:23.010 : [fs] device D:/Steam/steamapps/workshop/content/227300/3000000111/a.zip mounted to mod pool.\n"
    "00:00:23.010 : [mod_package_manager] Mod \"Truck A\" has been mounted. (package_name: mod_workshop_package.000000000000006F, version: 2.0, source: Steam Workshop)\n"
    "00:00:23.011 : [fs] device C:/Users/Test/Documents/Euro Truck Simulator 2/mod/local pack.scs mounted to mod pool.\n"
    "00:00:23.011 : [mod_package_manager] Mod \"Local Pack\" has been mounted. (package_name: local_pack, version: 1.1, source: User mods)\n"
    "00:00:23.020 : [ufs] mod pool: 2 packs, 30 files, 5 dirs\n"
    "00:00:30.000 : [fs] device D:/Steam/steamapps/workshop/content/227300/333/b.zip mounted to mod pool.\n"
    "00:00:30.000 : [mod_package_manager] Mod \"Later\" has been mounted. (package_name: later, version: 1, source: User mods)\n";

} // namespace

RR_TEST(GameLog_LastProfileSelectionsMods) {
    const ModLogState st = ParseActiveMods(kLog);
    RR_CHECK(st.profileSelected);
    RR_CHECK_EQ(st.profile, std::string("RainTest"));
    RR_CHECK_EQ(st.declaredActive, 2);
    RR_CHECK_EQ(st.poolPacks, 2);
    RR_CHECK_EQ(st.poolFiles, 30);
    RR_CHECK_EQ(std::string(kLog).compare(st.selectionAt, 34, "00:00:22.010 : New profile selecte"), 0);
    RR_CHECK_EQ(st.mods.size(), std::size_t{2});
    if (st.mods.size() != 2) return;
    const ActiveMod& a = st.mods[0];
    RR_CHECK_EQ(a.device, std::string("D:/Steam/steamapps/workshop/content/227300/3000000111/a.zip"));
    RR_CHECK_EQ(a.name, std::string("Truck A"));
    RR_CHECK_EQ(a.package, std::string("mod_workshop_package.000000000000006F"));
    RR_CHECK_EQ(a.version, std::string("2.0"));
    RR_CHECK_EQ(a.source, std::string("Steam Workshop"));
    RR_CHECK_EQ(a.author, std::string("Someone"));
    RR_CHECK_EQ(a.workshopId, std::string("3000000111")); // ten digits
    const ActiveMod& b = st.mods[1];
    RR_CHECK_EQ(b.device, std::string("C:/Users/Test/Documents/Euro Truck Simulator 2/mod/local pack.scs"));
    RR_CHECK_EQ(b.name, std::string("Local Pack"));
    RR_CHECK_EQ(b.author, std::string("Me, Myself"));
    RR_CHECK(b.workshopId.empty());
}

// The profile chosen with no mod: the mod manager's mounts that follow are not its mods.
RR_TEST(GameLog_ModManagerReadingIsNotActive) {
    const std::string log = std::string(kLog).substr(0, std::string(kLog).find("00:00:22.000"));
    const ModLogState st = ParseActiveMods(log);
    RR_CHECK(st.profileSelected);
    RR_CHECK_EQ(st.profile, std::string("RainTest"));
    RR_CHECK_EQ(st.declaredActive, -1);
    RR_CHECK(st.mods.empty());
}

// Without the "[mods] Active" line, the mod pool line still tells how many of the last mounts are the profile's.
RR_TEST(GameLog_PoolLineWithoutActiveLine) {
    const std::string log =
        "00:00:01.000 : New profile selected: 'P'\r\n"
        "00:00:02.000 : [fs] device C:/m/x.scs mounted to mod pool.\r\n"
        "00:00:02.000 : [mod_package_manager] Mod \"X\" has been mounted. (package_name: x, version: 1, source: User mods)\r\n"
        "00:00:03.000 : [fs] device C:/m/y.zip mounted to mod pool.\r\n"
        "00:00:03.000 : [mod_package_manager] Mod \"Y\" has been mounted. (package_name: y, version: 2, source: User mods)\r\n"
        "00:00:03.001 : [ufs] mod pool: 1 packs, 4 files, 1 dirs\r\n";
    const ModLogState st = ParseActiveMods(log);
    RR_CHECK_EQ(st.profile, std::string("P"));
    RR_CHECK_EQ(st.poolPacks, 1);
    RR_CHECK_EQ(st.mods.size(), std::size_t{1});
    if (!st.mods.empty()) {
        RR_CHECK_EQ(st.mods[0].device, std::string("C:/m/y.zip")); // CRLF dropped
        RR_CHECK_EQ(st.mods[0].version, std::string("2"));
        RR_CHECK_EQ(st.mods[0].source, std::string("User mods"));
    }
}

RR_TEST(GameLog_NoProfileYet) {
    const ModLogState st = ParseActiveMods("00:00:00.100 : [ufs] core pool: 4 packs\n00:00:04.000 : [mod_package_manager] Requesting Steam Workshop content..\n");
    RR_CHECK(!st.profileSelected);
    RR_CHECK(st.mods.empty());
    RR_CHECK(!ParseActiveMods("").profileSelected);
    // a mount pair cut by the end of the log, and a duplicate device
    const ModLogState cut = ParseActiveMods(
        "New profile selected: 'P'\n[mods] Active 2 mods (local: 2, workshop: 0)\n[fs] device C:/a.scs mounted to mod pool.\n"
        "[mod_package_manager] Mod \"A\" has been mounted. (package_name: a, version: 1, source: User mods)\n"
        "[fs] device C:/a.scs mounted to mod pool.\n[mod_package_manager] Mod \"A\" has been mounted. (package_name: a, version: 1, source: User mods)\n"
        "[fs] device C:/b.scs mounted to mod pool.");
    RR_CHECK_EQ(cut.mods.size(), std::size_t{1});
    RR_CHECK_EQ(cut.poolPacks, -1);
}

// What an empty mod list means, for the window's message: nothing in the log shown as "no active mod" unless it says so.
RR_TEST(GameLog_WhyThereAreNoMods) {
    RR_CHECK(WhyNoMods(ParseActiveMods("")) == NoMods::NoProfile);
    // a profile chosen, then nothing that tells the mods: cannot tell (the game may still be loading)
    RR_CHECK(WhyNoMods(ParseActiveMods("00:00:01.000 : New profile selected: 'P'\n00:00:02.000 : something else\n")) == NoMods::Unknown);
    RR_CHECK(WhyNoMods(ParseActiveMods(std::string(kLog).substr(0, std::string(kLog).find("00:00:22.000")))) == NoMods::Unknown);
    // the log says there are none
    RR_CHECK(WhyNoMods(ParseActiveMods("New profile selected: 'P'\n[mods] Active 0 mods (local: 0, workshop: 0)\n[ufs] mod pool: 0 packs, 0 files, 0 dirs\n")) ==
             NoMods::None);
    RR_CHECK(WhyNoMods(ParseActiveMods("New profile selected: 'P'\n[ufs] mod pool: 0 packs, 0 files, 0 dirs\n")) == NoMods::None);
    // it says there are some, but no mount pair follows
    RR_CHECK(WhyNoMods(ParseActiveMods("New profile selected: 'P'\n[mods] Active 2 mods (local: 2, workshop: 0)\n[ufs] mod pool: 2 packs, 4 files, 1 dirs\n")) ==
             NoMods::MountsMissing);
    // mods found
    RR_CHECK(WhyNoMods(ParseActiveMods(kLog)) == NoMods::HasMods);
}
