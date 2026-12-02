#pragma once
// The vehicles of the running game itself: the brand groups of the test window's list (truck_window.cpp), found in the game's own
// archives (def.scs and the dlc_*.scs of its folder; src/game/game_vehicles.h) by a background thread once per game session, so
// neither the render thread nor the game's thread ever reads an archive: they ask for the scan and draw the last result.

#include <memory>

#include "game/game_vehicles.h"

namespace rr::dev {

// The scan's result; null until it ends (a scan that found nothing is a result with no vehicles).
std::shared_ptr<const game::GameVehicleScan> GameVehicles();
// Render thread, while the list is drawn: the first call starts the scan, later calls do nothing (once per session).
void PollGameVehicles();
bool GameVehiclesBusy();
bool GameVehiclesFaulted(); // the scan faulted: it is not tried again this session
// Ends the thread: RealisticRainDev's detach (never at static destruction, under the loader lock).
void StopGameVehicles();

} // namespace rr::dev
