#include "game/folder_archive.h"

#include <algorithm>
#include <fstream>
#include <system_error>

namespace rr::game {
namespace {

std::filesystem::path FromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string ToUtf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

class FolderArchive final : public ModArchive {
public:
    explicit FolderArchive(std::filesystem::path root) : root_(std::move(root)) {}

    const char* Kind() const override { return "folder"; }
    std::size_t EntryCount() const override { return 0; }

    bool List(std::string_view dir, std::vector<ArchiveEntry>& out) override {
        out.clear();
        std::filesystem::path p;
        if (!Resolve(dir, p)) return false;
        std::error_code ec;
        std::filesystem::directory_iterator it(p, ec), end;
        if (ec) return false;
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            std::error_code dc;
            out.push_back({ToUtf8(it->path().filename()), it->is_directory(dc)});
        }
        std::sort(out.begin(), out.end(), [](const ArchiveEntry& a, const ArchiveEntry& b) { return LowerAscii(a.name) < LowerAscii(b.name); });
        return true;
    }

    bool Exists(std::string_view path) override {
        std::filesystem::path p;
        std::error_code ec;
        return Resolve(path, p) && std::filesystem::is_regular_file(p, ec);
    }

    ReadResult Read(std::string_view path, std::size_t cap) override {
        ReadResult r;
        std::filesystem::path p;
        std::error_code ec;
        if (!Resolve(path, p) || !std::filesystem::is_regular_file(p, ec)) return r;
        const std::uintmax_t size = std::filesystem::file_size(p, ec);
        if (ec) {
            r.status = ReadStatus::Corrupt;
            r.why = "size unknown";
            return r;
        }
        if (size > cap) {
            r.status = ReadStatus::TooBig;
            r.why = std::to_string(size) + " bytes";
            return r;
        }
        std::ifstream in(p, std::ios::binary); // MSVC opens it shared (_SH_DENYNO)
        r.data.resize(static_cast<std::size_t>(size));
        if (!in || (size && !in.read(r.data.data(), static_cast<std::streamsize>(size)))) {
            r.data.clear();
            r.status = ReadStatus::Corrupt;
            r.why = "cannot read the file";
            return r;
        }
        r.status = ReadStatus::Ok;
        return r;
    }

private:
    // The path inside the root; false for one that would leave it ("..").
    bool Resolve(std::string_view path, std::filesystem::path& out) const {
        const std::string norm = NormalizeArchivePath(path);
        std::size_t i = 0;
        while (i <= norm.size()) {
            std::size_t j = norm.find('/', i);
            if (j == std::string::npos) j = norm.size();
            if (norm.compare(i, j - i, "..") == 0 || norm.find(':') != std::string::npos) return false;
            i = j + 1;
        }
        out = norm.empty() ? root_ : root_ / FromUtf8(norm);
        return true;
    }

    std::filesystem::path root_;
};

} // namespace

std::unique_ptr<ModArchive> OpenFolderArchive(const std::filesystem::path& root, std::string* why) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        if (why) *why = "not a folder";
        return nullptr;
    }
    return std::make_unique<FolderArchive>(root);
}

} // namespace rr::game
