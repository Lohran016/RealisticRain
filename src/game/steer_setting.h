#pragma once
// The game's "steering camera rotation" option (Options > Gameplay; cvars g_cam_steering, g_cam_steering_value,
// g_cam_steering_reverse) of the profile in use, read from that profile's config_local.cfg - the profile named by the last
// "New profile selected" line of game.log.txt, its folder the hex of its name (profiles\ or steam_profiles\).
//
// With the option on the interior camera turns with the steering wheel and the telemetry's head offset does not show it (session
// s180a, 2026-11-13: the head at heading 0 while the game's camera stood 6.4 deg off at steering 0.16); players saw the water slide
// left and right on the glass. The plugin learns the turn from the game's own camera where its raindrops show it (RainSystem
// SteerCam); this tells it whether to turn at all, and by how much when there is no game rain to learn from.

#include <filesystem>
#include <string>
#include <string_view>

namespace rr::game {

struct SteerSetting {
    bool known = false;   // the profile's config_local.cfg was found and read
    bool on = false;      // g_cam_steering
    double value = 1.0;   // g_cam_steering_value
    bool reverse = true;  // g_cam_steering_reverse
    std::string profile;  // the profile's name (UTF-8)
    std::filesystem::path file;
};

// The cvars from a config_local.cfg's text (`uset g_cam_steering "1"` lines). `known` when g_cam_steering is in it.
SteerSetting ParseSteerConfig(std::string_view cfg);

// The folder name of a profile: the hex of its name's UTF-8 bytes, upper case ("RainTest" -> "5261696E54657374").
std::string ProfileFolderName(std::string_view profileName);

// Read for the profile in use, from the game's Documents folder (game.log.txt, then the profile's config_local.cfg).
SteerSetting ReadSteerSetting(const std::filesystem::path& documentsGameDir);

} // namespace rr::game
