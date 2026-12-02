#include "utils/log.h"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <share.h>

#include <windows.h>

#include "utils/privacy.h"

namespace rr {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;
std::filesystem::path g_path;
std::uint64_t g_maxBytes = 4ull << 20;
std::uint64_t g_written = 0;
std::string g_profile; // the player's profile folder (UTF-8): written as %USERPROFILE% (utils/privacy.h)

std::string ProfileFolder() {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return {};
    char utf8[3072];
    const int len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
    return len > 0 ? std::string(utf8, static_cast<std::size_t>(len)) : std::string();
}

void OpenFile(const wchar_t* mode) {
    g_file = _wfsopen(g_path.c_str(), mode, _SH_DENYWR);
    g_written = 0;
    if (g_file) {
        _fseeki64(g_file, 0, SEEK_END);
        g_written = static_cast<std::uint64_t>(_ftelli64(g_file));
    }
}

void RotateIfNeeded() {
    if (!g_file || g_written < g_maxBytes) return;
    std::fclose(g_file);
    g_file = nullptr;
    std::error_code ec;
    auto old = g_path;
    old += L".old";
    std::filesystem::remove(old, ec);
    std::filesystem::rename(g_path, old, ec);
    OpenFile(L"w");
}

} // namespace

const char* LogLevelName(LogLevel level) {
    switch (level) {
    case LogLevel::Error: return "ERROR";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Info: return "INFO";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Trace: return "TRACE";
    }
    return "?";
}

bool ParseLogLevel(std::string_view text, LogLevel& out) {
    auto eq = [&](std::string_view b) {
        if (text.size() != b.size()) return false;
        for (size_t i = 0; i < b.size(); ++i)
            if (std::toupper(static_cast<unsigned char>(text[i])) != b[i]) return false;
        return true;
    };
    if (eq("ERROR")) out = LogLevel::Error;
    else if (eq("WARN") || eq("WARNING")) out = LogLevel::Warn;
    else if (eq("INFO")) out = LogLevel::Info;
    else if (eq("DEBUG")) out = LogLevel::Debug;
    else if (eq("TRACE")) out = LogLevel::Trace;
    else return false;
    return true;
}

bool Log::Init(const std::filesystem::path& file, LogLevel level, std::uint64_t maxBytes) {
    std::lock_guard lock(g_mutex);
    if (g_file) std::fclose(g_file);
    g_path = file;
    g_maxBytes = maxBytes;
    g_profile = ProfileFolder();
    // Each game session starts a fresh log; the previous one is kept as .old for troubleshooting.
    std::error_code ec;
    if (std::filesystem::exists(g_path, ec)) {
        auto old = g_path;
        old += L".old";
        std::filesystem::remove(old, ec);
        std::filesystem::rename(g_path, old, ec);
    }
    OpenFile(L"w");
    SetLevel(level);
    return g_file != nullptr;
}

void Log::Shutdown() {
    std::lock_guard lock(g_mutex);
    if (g_file) {
        std::fflush(g_file);
        std::fclose(g_file);
        g_file = nullptr;
    }
}

const std::filesystem::path& Log::Path() { return g_path; }

std::string Log::Sanitize(std::string_view text) {
    // (cheap for the lines without a path: the profile folder starts with a drive)
    if (g_profile.empty() || text.find(':') == std::string_view::npos) return std::string(text);
    return ReplaceUserProfile(text, g_profile);
}

void Log::Write(LogLevel level, std::string_view rawMessage) {
    const std::string clean = Sanitize(rawMessage);
    const std::string_view message = clean;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char prefix[64];
    const int n = std::snprintf(prefix, sizeof(prefix), "%04u-%02u-%02u %02u:%02u:%02u.%03u [%-5s] [%5lu] ",
                                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                                LogLevelName(level), GetCurrentThreadId());
    {
        std::lock_guard lock(g_mutex);
        if (g_file) {
            std::fwrite(prefix, 1, static_cast<size_t>(n), g_file);
            std::fwrite(message.data(), 1, message.size(), g_file);
            std::fputc('\n', g_file);
            std::fflush(g_file);
            g_written += static_cast<std::uint64_t>(n) + message.size() + 1;
            RotateIfNeeded();
        }
    }
    if (level <= LogLevel::Warn) {
        if (LogSink sink = sink_.load(std::memory_order_relaxed)) {
            std::string line = "[RealisticRain] ";
            line.append(message);
            sink(level, line.c_str());
        }
    }
}

bool LogThrottle::Allow() {
    const auto now = std::chrono::steady_clock::now();
    if (first_ || std::chrono::duration<double>(now - last_).count() >= interval_) {
        first_ = false;
        last_ = now;
        return true;
    }
    ++suppressed_;
    return false;
}

} // namespace rr
