#pragma once
// What a player's log says about their setup at the start, beyond the plugin's own work: which build this is, the game's render
// settings, and ReShade when it is there. Lines a player's report needed and did not have (2026-11-12: a player's F3 report
// could only be reproduced once their render settings were read from their game.log; the build's code could not be told).
// Nothing personal: the game's render settings, file versions and names of graphics effects only; paths go through the log's
// %USERPROFILE% filter (utils/privacy.h).

#include <windows.h>

#include <filesystem>
#include <string>

namespace rr::diag {

// "source <id> (git <commit> + <n> changed files), plugin file SHA-256 <16 hex>": the build's identity. The file's hash is the one
// the test notes name builds by (Get-FileHash, its first 16 hex digits).
std::string BuildIdentity(HMODULE pluginModule);

// The render settings of the game's config.cfg (as the game's last session left them; the running game may differ until it
// ends): resolution, render scale, anti-aliasing, depth of field, SSAO, mirrors, multi-monitor, the game's own interior raindrops,
// head tracking. One line, or why the file could not be read.
void LogGameRenderSettings(const std::filesystem::path& gameDocumentsDir);

// ReShade, loaded under any file name (it exports ReShadeRegisterAddon): its file, version and the name it was loaded as (a dxgi
// or d3d11 proxy wraps the game's Direct3D objects: every call the game makes goes through it, and its effects draw into the
// picture at Present), the depth settings of its ReShade.ini and the effects its active preset turns on. Nothing when absent;
// true once it was found and logged (called again when the game's device is created, should it come later).
bool LogReShade();

} // namespace rr::diag
