#pragma once
// A game mod's files as the game mounts them (a "device" of its mod pool: a ZIP archive, a HashFS archive or a plain folder),
// read only, for the developer tools' list of mod trucks (src/dev/mod_catalog.cpp). Paths are the game's: relative to the
// mod's root, '/' separated, no leading slash ("def/vehicle/truck/scania113/data.sii").
//
// The archive reads its file through a ByteSource, so the formats are tested on bytes in memory and the developer DLL reads
// the game's files with full sharing (the game keeps them open).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rr::game {

// `size` bytes at `offset` into `dst`; false when they are not all there. Called from one thread at a time.
using ByteReader = std::function<bool(std::uint64_t offset, void* dst, std::size_t size)>;

struct ByteSource {
    ByteReader read;
    std::uint64_t size = 0;
};

// Bytes in memory as a source (tests).
ByteSource MemorySource(std::shared_ptr<const std::string> bytes);

struct ArchiveEntry {
    std::string name; // as the archive spells it
    bool directory = false;
};

enum class ReadStatus {
    Ok,
    Missing,     // no such file
    TooBig,      // larger than the cap asked for
    Unsupported, // a compression or encryption this reader does not know
    Corrupt,     // the archive's data is broken
};

const char* ReadStatusName(ReadStatus status);

struct ReadResult {
    ReadStatus status = ReadStatus::Missing;
    std::string data;
    std::string why; // the detail behind a status other than Ok
    bool ok() const { return status == ReadStatus::Ok; }
};

// A texture the archive stores packed (HashFS v2 keeps a .tobj and its .dds as one entry): its largest mip as stored.
struct ArchiveImage {
    int width = 0, height = 0;
    unsigned format = 0;   // DXGI_FORMAT
    std::string pixels;    // rows of `width` pixels, no padding
};

class ModArchive {
public:
    virtual ~ModArchive() = default;
    // "zip", "hashfs v1", "hashfs v2" or "folder".
    virtual const char* Kind() const = 0;
    // The entries of the archive's table, as the game's log counts them ("[zipfs] x.zip: Created, 2085 entries"); 0 for a folder.
    virtual std::size_t EntryCount() const = 0;
    // The archive holds directory entries at all: false for a HashFS archive packed without them, which nothing can list.
    virtual bool Listable() const { return true; }
    // The names directly under the directory `dir` ("" the root), sorted by name; false when it is not there, or the archive
    // cannot list it (a HashFS archive packed without its directory entries).
    virtual bool List(std::string_view dir, std::vector<ArchiveEntry>& out) = 0;
    // A file's bytes, at most `cap` of them.
    virtual ReadResult Read(std::string_view path, std::size_t cap) = 0;
    // A file is there (not a directory).
    virtual bool Exists(std::string_view path) = 0;
    // A packed texture's largest mip (HashFS v2 only, 8-bit formats); false for anything else, `why` says what was wrong.
    virtual bool ReadImage(std::string_view path, ArchiveImage& out, std::string* why = nullptr) { (void)path; (void)out; (void)why; return false; }
};

// The game's spelling of a path: '\' to '/', no leading "/" or "./", no trailing '/', no empty parts.
std::string NormalizeArchivePath(std::string_view path);
// ASCII lower case (the game's paths are lower case; archives are looked up without regard to case where they allow it).
std::string LowerAscii(std::string_view text);
// "a/b" + "c" -> "a/b/c"; "" + "c" -> "c".
std::string JoinArchivePath(std::string_view dir, std::string_view name);

} // namespace rr::game
