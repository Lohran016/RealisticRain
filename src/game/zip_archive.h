#pragma once
// ZIP archives as the game mounts them (a mod's .zip, or a .scs that is a ZIP): the central directory read once, the
// entries stored (method 0) or deflated (method 8). Zip64 records are read; split archives, encrypted entries and other
// methods are not (an entry so packed reads as Unsupported, the rest of the archive is still read).

#include <memory>
#include <string>

#include "game/mod_archive.h"

namespace rr::game {

// nullptr, with the reason in `why`, when `src` holds no readable ZIP central directory.
std::unique_ptr<ModArchive> OpenZipArchive(ByteSource src, std::string* why = nullptr);

} // namespace rr::game
