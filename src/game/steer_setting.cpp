#include "game/steer_setting.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "game/game_log.h"

namespace rr::game {
namespace {

// A file read shared (the game writes it while it runs); at most `maxBytes` from its end.
std::string ReadShared(const std::filesystem::path& file, std::size_t maxBytes) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::string text;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0) {
        const long long from = size.QuadPart > static_cast<long long>(maxBytes) ? size.QuadPart - static_cast<long long>(maxBytes) : 0;
        LARGE_INTEGER pos{};
        pos.QuadPart = from;
        SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);
        text.resize(static_cast<std::size_t>(size.QuadPart - from));
        DWORD got = 0;
        if (!ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &got, nullptr)) got = 0;
        text.resize(got);
    }
    CloseHandle(h);
    return text;
}

// The quoted value of `uset <name> "<value>"` (or `set`), empty when absent.
bool CvarValue(std::string_view cfg, std::string_view name, std::string& value) {
    std::size_t at = 0;
    bool found = false;
    while ((at = cfg.find(name, at)) != std::string_view::npos) {
        const std::size_t lineStart = cfg.rfind('\n', at) == std::string_view::npos ? 0 : cfg.rfind('\n', at) + 1;
        const std::string_view head = cfg.substr(lineStart, at - lineStart);
        const std::size_t end = at + name.size();
        const bool whole = end < cfg.size() && (cfg[end] == ' ' || cfg[end] == '\t');
        if (whole && (head.find("set") != std::string_view::npos)) {
            const std::size_t q1 = cfg.find('"', end), nl = cfg.find('\n', end);
            if (q1 != std::string_view::npos && (nl == std::string_view::npos || q1 < nl)) {
                const std::size_t q2 = cfg.find('"', q1 + 1);
                if (q2 != std::string_view::npos) {
                    value.assign(cfg.substr(q1 + 1, q2 - q1 - 1));
                    found = true; // (the last one counts)
                }
            }
        }
        at = end;
    }
    return found;
}

} // namespace

SteerSetting ParseSteerConfig(std::string_view cfg) {
    SteerSetting s;
    std::string v;
    if (CvarValue(cfg, "g_cam_steering", v)) {
        s.known = true;
        s.on = std::atof(v.c_str()) != 0.0;
    }
    if (CvarValue(cfg, "g_cam_steering_value", v)) s.value = std::atof(v.c_str());
    if (CvarValue(cfg, "g_cam_steering_reverse", v)) s.reverse = std::atof(v.c_str()) != 0.0;
    return s;
}

std::string ProfileFolderName(std::string_view profileName) {
    static const char* const kHex = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : profileName) {
        out += kHex[c >> 4];
        out += kHex[c & 15];
    }
    return out;
}

SteerSetting ReadSteerSetting(const std::filesystem::path& documentsGameDir) {
    if (documentsGameDir.empty()) return {};
    const std::string log = ReadShared(documentsGameDir / L"game.log.txt", 8u << 20);
    const ModLogState mods = ParseActiveMods(log);
    if (!mods.profileSelected || mods.profile.empty()) return {};
    const std::string folder = ProfileFolderName(mods.profile);
    for (const wchar_t* sub : {L"profiles", L"steam_profiles"}) {
        const std::filesystem::path file = documentsGameDir / sub / std::filesystem::path(folder) / L"config_local.cfg";
        std::error_code ec;
        if (!std::filesystem::exists(file, ec)) continue;
        SteerSetting s = ParseSteerConfig(ReadShared(file, 1u << 20));
        s.profile = mods.profile;
        s.file = file;
        return s;
    }
    return {};
}

} // namespace rr::game
