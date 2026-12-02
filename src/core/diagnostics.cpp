#include "core/diagnostics.h"

#include <bcrypt.h>
#include <psapi.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <sstream>
#include <string_view>
#include <vector>

#include "game/game_cfg.h"
#include "utils/log.h"

#if __has_include("build_id.h")
#include "build_id.h" // generated at build time (cmake/BuildId.cmake)
#endif
#ifndef RR_SOURCE_ID
#define RR_SOURCE_ID "unknown"
#define RR_GIT_COMMIT "unknown"
#define RR_GIT_CHANGES 0
#endif

namespace rr::diag {
namespace {

std::string ReadText(const std::filesystem::path& p, std::size_t maxBytes = 1u << 20) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string text(maxBytes, '\0');
    f.read(text.data(), static_cast<std::streamsize>(maxBytes));
    text.resize(static_cast<std::size_t>(f.gcount()));
    return text;
}

// The SHA-256 of a file, upper-case hex (empty when it cannot be read).
std::string FileSha256(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
            std::vector<char> buf(1u << 16);
            bool ok = true;
            while (ok && f) {
                f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const auto n = f.gcount();
                if (n > 0) ok = BCRYPT_SUCCESS(BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(n), 0));
            }
            UCHAR digest[32];
            if (ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0)))
                for (UCHAR b : digest) hex += std::format("{:02X}", b);
            BCryptDestroyHash(hash);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    return hex;
}

std::string ModulePath(HMODULE h) {
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(h, path, static_cast<DWORD>(std::size(path)));
    return n ? std::filesystem::path(std::wstring(path, n)).string() : std::string();
}

std::string FileVersion(const std::filesystem::path& p) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(p.c_str(), &handle);
    if (!size) return "?";
    std::vector<std::uint8_t> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(p.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info)
        return "?";
    return std::format("{}.{}.{}.{}", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS),
                       LOWORD(info->dwFileVersionLS));
}

std::string Trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

std::string Upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// An INI file as (section, key, value) lines; the lines before any section have the section "".
struct IniLine {
    std::string section, key, value;
};
std::vector<IniLine> ParseIni(const std::string& text) {
    std::vector<IniLine> out;
    std::string section;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = Trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;
        if (t.front() == '[' && t.back() == ']') {
            section = Trim(std::string_view(t).substr(1, t.size() - 2));
            continue;
        }
        const auto eq = t.find('=');
        if (eq == std::string::npos) continue;
        out.push_back({section, Trim(std::string_view(t).substr(0, eq)), Trim(std::string_view(t).substr(eq + 1))});
    }
    return out;
}

// A value fit for the log: no paths (a folder may carry a name), at most 48 characters.
bool PlainValue(std::string_view v) { return v.find('\\') == std::string_view::npos && v.find('/') == std::string_view::npos && v.find(':') == std::string_view::npos; }

} // namespace

std::string BuildIdentity(HMODULE pluginModule) {
    const std::string path = ModulePath(pluginModule);
    std::error_code ec;
    const auto size = path.empty() ? 0ull : static_cast<unsigned long long>(std::filesystem::file_size(path, ec));
    const std::string sha = path.empty() ? std::string() : FileSha256(path);
    const int changes = RR_GIT_CHANGES;
    return std::format("source {} (git {}{}), plugin file SHA-256 {} ({} bytes)", RR_SOURCE_ID, RR_GIT_COMMIT,
                       changes > 0 ? std::format(" + {} changed files", changes) : std::string(), sha.empty() ? std::string("?") : sha.substr(0, 16),
                       ec ? 0ull : size);
}

void LogGameRenderSettings(const std::filesystem::path& gameDocumentsDir) {
    if (gameDocumentsDir.empty()) {
        LogInfo("Game render settings: the Documents folder is unknown");
        return;
    }
    const auto file = gameDocumentsDir / L"config.cfg";
    const std::string text = ReadText(file);
    if (text.empty()) {
        LogInfo("Game render settings: {} not read (another home folder for the game, or none yet)", file.string());
        return;
    }
    // The settings that change how the game draws its frame - the plugin's way into it (r_device: Direct3D 11 or Vulkan;
    // r_scale: the scene's size; r_aa and r_dof: a separate final pass or none; mirrors: deferred views of their own;
    // r_multimon_mode: several views) - and the head tracking that moves the camera.
    static const char* const kKeys[] = {"r_device", "r_mode_width", "r_mode_height", "r_mode_refresh", "r_fullscreen", "r_fullscreen_borderless",
                                        "r_windowed_borderless", "r_vsync", "r_output", "r_adapter", "r_scale_x", "r_scale_y", "r_aa",
                                        "r_taa_luma_sharpen", "r_drr_strength", "r_dof", "r_ssao", "r_sunshafts", "r_deferred_mirrors",
                                        "r_mirror_scale_x", "r_mirror_scale_y", "r_mirror_group", "r_multimon_mode", "r_interior_raindrops",
                                        "r_interior_shadow", "r_peak_brightness", "g_tobii", "g_trackir"};
    std::string line;
    for (const char* k : kKeys) {
        const auto v = game::CfgValue(text, k);
        if (!v) continue;
        line += std::format(" {}={}", k, PlainValue(*v) ? *v : std::string("<path>"));
    }
    LogInfo("Game render settings (config.cfg as the game's last session left it):{}", line.empty() ? std::string(" none found") : line);
}

bool LogReShade() {
    static bool logged = false;
    if (logged) return true;
    std::vector<HMODULE> mods(1024);
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods.data(), static_cast<DWORD>(mods.size() * sizeof(HMODULE)), &needed)) return false;
    mods.resize(std::min<std::size_t>(mods.size(), needed / sizeof(HMODULE)));
    HMODULE reshade = nullptr;
    for (HMODULE h : mods)
        if (GetProcAddress(h, "ReShadeRegisterAddon")) {
            reshade = h;
            break;
        }
    if (!reshade) return false;
    logged = true;
    const std::filesystem::path file = ModulePath(reshade);
    std::string name = file.filename().string();
    std::string lower = name;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool proxy = lower == "dxgi.dll" || lower == "d3d11.dll" || lower == "dinput8.dll" || lower == "opengl32.dll" || lower == "d3d9.dll";
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    LogInfo("ReShade loaded: {} (version {}, {} bytes){}", file.string(), FileVersion(file), ec ? 0ull : static_cast<unsigned long long>(size),
            proxy ? std::format(" as the game's {}: the game's Direct3D objects are ReShade's wrappers (see the vtable lines), its effects draw into "
                                "the picture at Present, after the water drawn before the HUD",
                                name)
                  : std::string(" (an add-on loader or injected)"));
    // Its configuration beside it: ReShade.ini (older versions: <its file name>.ini).
    std::filesystem::path ini = file.parent_path() / L"ReShade.ini";
    std::string iniText = ReadText(ini);
    if (iniText.empty()) {
        ini = file;
        ini.replace_extension(L".ini");
        iniText = ReadText(ini);
    }
    if (iniText.empty()) {
        LogInfo("ReShade: no ReShade.ini beside it");
        return true;
    }
    const auto lines = ParseIni(iniText);
    // Its depth settings (the generic depth add-on: which depth buffer its effects read, copies of it before clears) and the
    // general switches that change what it draws.
    std::string depth;
    int depthCount = 0;
    std::string presetPath;
    std::string general;
    for (const IniLine& l : lines) {
        const std::string sec = Upper(l.section);
        if (sec == "GENERAL" && Upper(l.key) == "PRESETPATH") presetPath = l.value;
        if (sec.find("DEPTH") != std::string::npos && depthCount < 16) {
            depth += std::format(" {}={}", l.key, PlainValue(l.value) ? l.value.substr(0, 48) : std::string("<path>"));
            ++depthCount;
        }
        if (sec == "GENERAL" && (Upper(l.key) == "PERFORMANCEMODE" || Upper(l.key) == "EFFECTSENABLEDBYDEFAULT" || Upper(l.key) == "NOEFFECTCACHE"))
            general += std::format(" {}={}", l.key, l.value.substr(0, 16));
        if (sec == "ADDON" && Upper(l.key) == "DISABLEDADDONS") general += std::format(" DisabledAddons={}", PlainValue(l.value) ? l.value.substr(0, 80) : std::string("<path>"));
    }
    LogInfo("ReShade settings:{}{}", depth.empty() ? std::string(" no depth section") : " depth:" + depth, general);
    // The effects its active preset turns on ("Techniques=Name@File.fx,..."): which of them read the depth or blur the picture.
    if (!presetPath.empty()) {
        std::filesystem::path preset = std::filesystem::path(presetPath);
        if (preset.is_relative()) preset = ini.parent_path() / preset;
        const std::string presetText = ReadText(preset);
        std::string techniques;
        int count = 0;
        for (const IniLine& l : ParseIni(presetText)) {
            if (!l.section.empty() || Upper(l.key) != "TECHNIQUES") continue;
            std::istringstream in(l.value);
            std::string t;
            while (std::getline(in, t, ',')) {
                t = Trim(t);
                if (t.empty()) continue;
                if (count < 24) techniques += (count ? ", " : "") + t;
                ++count;
            }
        }
        LogInfo("ReShade preset: {}", presetText.empty() ? std::string("not read")
                                       : count == 0       ? std::string("no effect on")
                                                          : std::format("{} effects on: {}{}", count, techniques, count > 24 ? ", ..." : ""));
    }
    return true;
}

} // namespace rr::diag
