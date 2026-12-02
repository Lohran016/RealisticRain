#pragma once
// The engine's own glass panes of the player's vehicle, read from the game's memory.
//
// The games keep one `interior_glass_u` object per entry of `glass_panes[]` of the vehicle's interior definition (source file
// prism/eurotrucks/game/actors/interior_glass.cpp): where the pane lies in the interior model (the locator's placement), its
// size, and its wipers - each blade's two ends in pane metres, taken from the wiper's animated bone at every step of the game
// while the wiper animation plays, in rain or not. The game's own raindrops, their wiping and the constants of its raindrop
// draws all come from these objects; read here, they need no view of the pane, no rain and no camera.
//
// The chain (reverse-engineered on Euro Truck Simulator 2 1.62.3.3 and American Truck Simulator 1.62.2.2, identical in both):
//   game object (GameMemory's `core` global) -> +0x31b0 the player's interior renderer -> +0x20 its owner -> +0x98 an array of
//   pane pointers; a pane: +0x110 half size, +0x118 edge angle, +0x120 array of wipers (0x40 bytes each), +0x15cc placement
//   (position, a word, quaternion w x y z), +0x1618 the record of a window that opens (its closed placement at +0x4c; the
//   pane's own placement moves with the glass), +0x1e8c live drops.
// Offsets belong to a game version: every read is guarded, every pane checked (sim::PlausiblePane, a virtual table inside the
// game's image), and anything implausible turns the snapshot invalid - the callers then go by the game's draws as before.

#include <cstdint>

#include "simulation/cabin_frame.h"

namespace rr {

struct EngineGlassSnapshot {
    static constexpr int kMaxPanes = 32;
    bool valid = false;
    const char* why = "not read"; // when not valid
    int count = 0;
    std::uintptr_t owner = 0;     // identity of the vehicle's pane list (changes with the vehicle)
    sim::EnginePane pane[kMaxPanes];
};

// What the vehicle's definition says of each pane (its `glass_pane_data` units, in the panes' order): the locator's name and the
// paths of the textures the game shapes the pane's drops with. The engine keeps those as handles; the paths are read from the
// definition units the interior's accessory holds (owner -> +0x118 the vehicle -> +0x1f8 -> +0x38 its accessories -> each one's
// data unit at +0x38; the interior's data keeps `glass_panes` at +0x1128; a unit: +0x18 locator, +0x38 openable_window_bone,
// +0x78 mask_texture, +0x98 depth_texture, +0xb8 size). The data unit is told by its panes' sizes, which must be the engine
// panes' own; when none fits (another game version) the definitions are not known and the panes stand without them.
struct EngineGlassDefs {
    bool known = false;
    const char* why = "not read";
    std::uintptr_t owner = 0;
    int count = 0;
    struct Pane {
        char name[32] = {};  // its locator in the interior model ("f_head_w", "l_op_w", "left")
        char bone[32] = {};  // openable_window_bone (empty: the glass does not open)
        char mask[192] = {}; // mask_texture, a .tobj path in the game's file system (empty: none)
        char depth[192] = {}; // depth_texture
    } pane[EngineGlassSnapshot::kMaxPanes];
};

class EngineGlass {
public:
    // `coreGlobal`: address of the game's pointer to its game object; the game's image: where a pane's virtual table must lie.
    void SetGame(std::uintptr_t coreGlobal, std::uintptr_t imageBegin, std::uintptr_t imageEnd);
    bool Known() const { return coreGlobal_ != 0; }
    // Reads the panes as they are now (the caller's thread: the game's render or present thread, between two of its steps).
    void Read(EngineGlassSnapshot& out) const;
    // The definitions of the panes of a snapshot just read (its owner's): read once per vehicle, kept until another's are asked for.
    const EngineGlassDefs& Defs(const EngineGlassSnapshot& of);

private:
    std::uintptr_t coreGlobal_ = 0, imageBegin_ = 0, imageEnd_ = 0;
    EngineGlassDefs defs_;
};

} // namespace rr
