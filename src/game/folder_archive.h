#pragma once
// A mod mounted from a plain folder (a workshop item's "universal" or versioned sub folder: the game's log names the folder it
// chose). Files are opened shared (the game may hold them), only what is asked for is read: no walk of the whole tree.

#include <filesystem>
#include <memory>
#include <string>

#include "game/mod_archive.h"

namespace rr::game {

// nullptr, with the reason in `why`, when `root` is not a folder.
std::unique_ptr<ModArchive> OpenFolderArchive(const std::filesystem::path& root, std::string* why = nullptr);

} // namespace rr::game
