#pragma once
// A mod's device as the game's log names it ("C:/.../227300/2625494762/v3_5.zip", a .scs, or a folder), opened read only.
// The game keeps its archives open: files are opened with full sharing (read, write, delete), never locked. Windows only.

#include <filesystem>
#include <memory>
#include <string>

#include "game/mod_archive.h"

namespace rr::game {

// A file read at offsets through a shared handle (closed when the last copy of the source goes); a source without a reader,
// with the reason in `why`, when it cannot be opened.
ByteSource FileSource(const std::filesystem::path& file, std::string* why = nullptr);

// A folder, a HashFS archive (magic "SCS#") or a ZIP archive; nullptr with `why`.
std::unique_ptr<ModArchive> OpenModDevice(const std::string& deviceUtf8, std::string& why);

} // namespace rr::game
