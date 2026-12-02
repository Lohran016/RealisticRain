#pragma once
// The textures the games shape a vehicle's glass panes with, read from the games' own files (2026-11-14).
//
// Each pane of a vehicle's interior definition (`glass_pane_data`) may name a `mask_texture` - the glass's outline inside the
// pane's rectangle, the door glass that opens above all - and a `depth_texture` with a `depth_range` - how far the glass lies
// beyond the pane (a coach's curved windshield under a flat pane). The game's own raindrops are shaped by them, so they are
// what tells, for any vehicle of the game or of a mod, where its glass is - with no view of it and nothing learnt. The engine
// holds them as handles; their paths come from the definition units (telemetry/engine_glass.h), and the files from where the
// game takes them: the active mods' devices first (the last mounted before the others), then the game's own archives.
//
// Blocking file work, for a background thread; read only, opened shared (the game keeps its archives open). Never throws.

#include <filesystem>
#include <string>
#include <vector>

#include "game/game_texture.h"

namespace rr::game {

struct GlassMapRequest {
    std::string mask, depth; // .tobj paths as the definition gives them ("/vehicle/.../x_mask.tobj"); empty: none
};

struct GlassMapResult {
    GameImage mask, depth;       // empty (width 0) when not read
    std::string maskNote, depthNote; // the archive each came from, or why it was not read ("" when none was asked)
};

struct GlassMapSources {
    std::vector<std::string> devices; // archives and folders, the first one that holds a file gives it (UTF-8 paths)
    std::string note;                 // what the list was made from (the log)
};

// The devices the game takes a file from, in its order of precedence: the active mods of the game's log (`gameLog`, its
// game.log.txt; the last mounted first), then the archives of its root folder - those of vehicles first (base_vehicle.scs, the
// dlc archives), the others after them.
GlassMapSources ListGlassMapSources(const std::filesystem::path& gameRoot, const std::filesystem::path& gameLog);

// Reads every texture asked for. Archives are opened one after another and only as far as files are still missing.
std::vector<GlassMapResult> LoadGlassMaps(const std::vector<GlassMapRequest>& panes, const GlassMapSources& sources, std::string* summary = nullptr);

// A mask made smooth for drawing with. The games' masks are 64 to 256 texels a side and binary: the outline of a glass 0.4 m
// wide comes as stairs 3 to 6 mm high, which the game's own sparse drops never show and a veil over the whole glass does (a
// bilinear read rounds a stair's corners and keeps the stair). Each texel becomes `scale` x `scale`, and the picture is blurred
// by `sigma` of the ORIGINAL texels (the border's texels carried on past it): the half level is then a line without steps
// (under 0.06 of a texel from one column to the next, where the stairs step by a whole one) within 0.3 of a texel of the outline
// the stairs were cut from - what stays is the slow wave a binary mask of a slanted edge carries -, a straight edge stays
// where it was, and a corner comes out rounded by about sigma (tests/test_glass_mask.cpp). Empty when the mask is.
GameImage SmoothGlassMask(const GameImage& mask, int scale = 4, double sigma = 1.25);

} // namespace rr::game
