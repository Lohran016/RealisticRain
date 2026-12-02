#pragma once
// HashFS archives, the game's own .scs format (magic "SCS#", hash method "CITY"): entries keyed by the CityHash64 of their
// path, so a file is found by its path and a folder is listed only through its directory entry. Two versions:
//  - v1: a 20-byte header, a table of 32-byte entries (hash, offset, flags, crc, size, compressed size; flag 1 directory, 2
//    zlib); a directory's content is its names one per line, '*' in front of a sub folder.
//  - v2 (1.50 on): the entry table (16 bytes each: hash, metadata index, metadata count, flags) and the metadata table are
//    zlib-compressed; a plain file's or directory's metadata gives its sizes, compression and offset / 16; a directory's
//    content is a count, the names' lengths and the names, '/' in front of a sub folder.
// Archives packed without directory entries (some mods) cannot be listed: List fails, Read and Exists still work by path.
// Entries of other kinds (textures split in mips) and compression other than zlib read as Unsupported.

#include <memory>
#include <string>

#include "game/mod_archive.h"

namespace rr::game {

// nullptr, with the reason in `why`, when `src` is not a HashFS archive this reader knows.
std::unique_ptr<ModArchive> OpenHashFsArchive(ByteSource src, std::string* why = nullptr);

} // namespace rr::game
