#pragma once
// The trucks of the mods the game mounted for the profile in use: the "Mod" group of the test window's truck list
// (truck_window.cpp). Found in game.log.txt and the mods' own files (src/game/mod_trucks.h) by a background thread, so the
// render thread never reads a mod: it only asks for a scan and draws the last result.

#include <memory>

#include "game/mod_trucks.h"

namespace rr::dev {

// The last scan's result; null before the first one ends.
std::shared_ptr<const game::ModCatalog> ModTrucks();
// Render thread, while the list is drawn: the first call starts a scan; after it, the log is looked at every 5 s (on the
// thread) and the mods scanned again when the profile's mod set changed (a profile selected again). Cheap: it only hands
// work to the thread when it is idle.
void PollModTrucks();
// The next poll scans again whatever the log says (the Refresh button).
void RefreshModTrucks();
bool ModTrucksBusy();
bool ModTrucksFaulted(); // a scan faulted: the thread takes no more work this session
// Ends the thread: RealisticRainDev's detach (never at static destruction, under the loader lock).
void StopModTrucks();

} // namespace rr::dev
