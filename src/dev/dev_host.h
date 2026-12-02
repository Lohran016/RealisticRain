#pragma once
// RealisticRainDev.dll (developer machines only; src/core/dev_api.h): the plugin's interface it was attached with, and
// logging through it into RealisticRainPlugin.log.

#include <format>
#include <sstream>
#include <string>

#include "core/dev_api.h"

namespace rr::dev {

// Null before RealisticRainDev_Attach and after detach.
const RRHostApi* Host();

template <class... Args>
void Log(int level, std::format_string<Args...> fmt, Args&&... args) {
    if (const RRHostApi* h = Host(); h && h->log) h->log(level, std::format(fmt, std::forward<Args>(args)...).c_str());
}
template <class... Args> void LogInfo(std::format_string<Args...> f, Args&&... a) { Log(1, f, std::forward<Args>(a)...); }
template <class... Args> void LogWarn(std::format_string<Args...> f, Args&&... a) { Log(2, f, std::forward<Args>(a)...); }
template <class... Args> void LogError(std::format_string<Args...> f, Args&&... a) { Log(3, f, std::forward<Args>(a)...); }

// The panel's language: the pt-BR text or the English one.
inline const char* Tr(const char* pt, const char* en) {
    const RRHostApi* h = Host();
    return h && h->portuguese && !h->portuguese() ? en : pt;
}

// The game's console command 'cheat' registered (cheat_command.cpp); game thread only.
bool EnableCheatCommand();

// Mouse input given to the game (mouse_input.cpp).
void InjectMotion(long dx, long dy);
void SetMotionPerRead(long counts); // the counts given per read and axis (40 as a real mouse; more while aiming)
bool MotionPending();               // motion injected and not yet given to the game
void InjectWheel(long counts);
void InjectButton(int button, unsigned ms);
bool MouseActive();
void MouseState(void* state, unsigned size);
unsigned MouseData(void* records, unsigned recordSize, unsigned count, unsigned capacity);

// The test window (truck_window.cpp): render thread, inside the plugin's ImGui frame.
void DrawTruckWindow(bool* open);
// Its tab shown from its next frame on (0 glass, 1 rain): the harness's dev_tab, for the test scripts' pictures of it.
void SelectTestTab(int tab);
// The truck switch (truck_window.cpp): asked on the render thread, the commands run on the game thread. `config` is a ready
// configuration of the game ("/def/vehicle/truck_company/<file>.sii"), for 'cheat load_truck <config> -k'.
bool SwitchTruck(const char* config);
// The same for a car configuration ("/def/vehicle/car_company/<file>.sii") of American Truck Simulator's Road Trip cars:
// 'cheat load_car <config> -k' (the command's name is in the game's executable; loading a car has not been tried).
bool SwitchCar(const char* config);
bool RestoreSaveTruck();
// The game's log (Documents\<the game's folder>\game.log.txt), read shared while the game writes it: its last `tail`
// bytes, all of it for 0 (truck_window.cpp). Any thread.
std::string ReadGameLog(long long tail);

// VR (vr_head.cpp): the harness's vr_head - the headset's pose the game reads from OpenVR turned and moved (SteamVR's null headset
// never moves); VrHeadRestore puts the compositor's table back (Detach).
bool VrHeadCommand(std::istringstream& args);
void VrHeadRestore();

} // namespace rr::dev
