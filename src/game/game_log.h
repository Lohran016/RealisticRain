#pragma once
// The mods the game mounted for the profile in use, read from its log (Documents\Euro Truck Simulator 2\game.log.txt, rewritten
// at every launch). What the log shows when a profile is selected:
//
//   New profile selected: 'RainTest'
//   [mods] Active 1 mods (local: 0, workshop: 1)
//   [mods] Active workshop mod ID 2625494762 (name: Scania 113H Topline - Quality3DMods, version: 3.5, author: Quality3D)
//   [fs] device C:/.../227300/2625494762/v3_5.zip mounted to mod pool.
//   [mod_package_manager] Mod "Scania 113H Topline - Quality3DMods" has been mounted. (package_name: ..., version: 3.5, source: Steam Workshop)
//   [ufs] mod pool: 1 packs, 1686 files, 400 dirs
//
// Only the block after the LAST profile selection counts (a profile selected again, after the mod manager changed its mods,
// mounts a new set). The mod manager also mounts every mod it knows, briefly, to read it: those mounts come without the
// "[mods] Active" line (or after the mod pool line) and are not the profile's mods. A mod is a "[fs] device ... mounted to mod
// pool." line paired with the "[mod_package_manager] Mod ... has been mounted." line that follows it.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rr::game {

struct ActiveMod {
    std::string device;     // what the game mounted, as the log spells it ("C:/Program Files (x86)/.../v3_5.zip"; UTF-8)
    std::string name;       // "Scania 113H Topline - Quality3DMods"
    std::string package;    // "mod_workshop_package.000000009C7DDEEA"
    std::string version;    // "3.5"
    std::string source;     // "Steam Workshop", "User mods"
    std::string author;     // from the "[mods] Active ... (name: ..., author: ...)" line; may be empty
    std::string workshopId; // "2625494762" for a workshop item; empty otherwise
};

struct ModLogState {
    bool profileSelected = false; // a "New profile selected" line is in the log
    std::string profile;          // its name
    std::size_t selectionAt = 0;  // its offset in the log: a later selection means another mod set
    int declaredActive = -1;      // "[mods] Active N mods" after it; -1 when absent (the profile has no mods)
    int poolPacks = -1;           // "[ufs] mod pool: N packs, M files": the mounting is over
    int poolFiles = -1;
    std::vector<ActiveMod> mods;  // in the order mounted, one per device
};

ModLogState ParseActiveMods(std::string_view log);

// What an empty `mods` means for a parsed log.
enum class NoMods {
    HasMods,       // `mods` is not empty
    NoProfile,     // no "New profile selected" line yet
    None,          // the log says the profile has no mods ("[mods] Active 0", or a mod pool of 0 packs)
    MountsMissing, // "[mods] Active N" with N > 0, but no mount line pair followed it (a log of another layout)
    Unknown,       // the block after the selection has neither the "[mods] Active" line nor the mod pool line: cannot tell
};

NoMods WhyNoMods(const ModLogState& state);

} // namespace rr::game
