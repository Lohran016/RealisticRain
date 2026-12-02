#include "game/mod_device.h"

#include <windows.h>

#include <system_error>

#include "game/folder_archive.h"
#include "game/hashfs_archive.h"
#include "game/zip_archive.h"

namespace rr::game {

ByteSource FileSource(const std::filesystem::path& file, std::string* why) {
    ByteSource src;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (why) *why = "cannot open (error " + std::to_string(GetLastError()) + ")";
        return src;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0) {
        CloseHandle(h);
        if (why) *why = "size unknown";
        return src;
    }
    std::shared_ptr<void> handle(h, [](void* p) { CloseHandle(p); });
    src.size = static_cast<std::uint64_t>(size.QuadPart);
    const std::uint64_t total = src.size;
    src.read = [handle, total](std::uint64_t offset, void* dst, std::size_t bytes) {
        if (offset > total || bytes > total - offset) return false;
        auto* out = static_cast<char*>(dst);
        while (bytes > 0) {
            // a positional read: the OVERLAPPED's offset on a synchronous handle
            OVERLAPPED ov{};
            ov.Offset = static_cast<DWORD>(offset);
            ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
            const DWORD chunk = static_cast<DWORD>(bytes < (16u << 20) ? bytes : (16u << 20));
            DWORD got = 0;
            if (!ReadFile(handle.get(), out, chunk, &got, &ov) || got == 0) return false;
            out += got;
            offset += got;
            bytes -= got;
        }
        return true;
    };
    return src;
}

std::unique_ptr<ModArchive> OpenModDevice(const std::string& deviceUtf8, std::string& why) {
    const std::filesystem::path path(std::u8string(reinterpret_cast<const char8_t*>(deviceUtf8.data()), deviceUtf8.size()));
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) return OpenFolderArchive(path, &why);
    ByteSource src = FileSource(path, &why);
    if (!src.read) return nullptr;
    char magic[4] = {};
    if (src.size >= 4 && src.read(0, magic, 4) && magic[0] == 'S' && magic[1] == 'C' && magic[2] == 'S' && magic[3] == '#')
        return OpenHashFsArchive(std::move(src), &why);
    return OpenZipArchive(std::move(src), &why);
}

} // namespace rr::game
