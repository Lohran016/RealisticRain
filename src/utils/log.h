#pragma once
// Thread-safe, size-capped file logger with levels (ERROR, WARN, INFO, DEBUG, TRACE).
// Messages at WARN or above are also forwarded to an optional sink (the SCS SDK log, so they
// appear in the game's own game.log.txt).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace rr {

enum class LogLevel : int { Error = 0, Warn = 1, Info = 2, Debug = 3, Trace = 4 };

const char* LogLevelName(LogLevel level);
bool ParseLogLevel(std::string_view text, LogLevel& out);

using LogSink = void (*)(LogLevel level, const char* message);

class Log {
public:
    // maxBytes: when the file grows beyond this it is rotated to <name>.old (one generation kept).
    static bool Init(const std::filesystem::path& file, LogLevel level, std::uint64_t maxBytes = 4ull << 20);
    static void Shutdown();
    static void SetLevel(LogLevel level) { level_.store(static_cast<int>(level), std::memory_order_relaxed); }
    static LogLevel Level() { return static_cast<LogLevel>(level_.load(std::memory_order_relaxed)); }
    static bool Enabled(LogLevel level) { return static_cast<int>(level) <= level_.load(std::memory_order_relaxed); }
    static void SetSink(LogSink sink) { sink_.store(sink, std::memory_order_relaxed); }
    static void Write(LogLevel level, std::string_view message); // (sanitized: Sanitize)
    static const std::filesystem::path& Path();
    // `text` with the player's profile folder written as %USERPROFILE% (utils/privacy.h): every line of the log goes through it,
    // and the other files a player may send (the frame capture, the report) should too.
    static std::string Sanitize(std::string_view text);

private:
    static inline std::atomic<int> level_{static_cast<int>(LogLevel::Info)};
    static inline std::atomic<LogSink> sink_{nullptr};
};

template <class... Args>
void LogAt(LogLevel level, std::format_string<Args...> fmt, Args&&... args) {
    if (Log::Enabled(level)) Log::Write(level, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args> void LogError(std::format_string<Args...> f, Args&&... a) { LogAt(LogLevel::Error, f, std::forward<Args>(a)...); }
template <class... Args> void LogWarn(std::format_string<Args...> f, Args&&... a) { LogAt(LogLevel::Warn, f, std::forward<Args>(a)...); }
template <class... Args> void LogInfo(std::format_string<Args...> f, Args&&... a) { LogAt(LogLevel::Info, f, std::forward<Args>(a)...); }
template <class... Args> void LogDebug(std::format_string<Args...> f, Args&&... a) { LogAt(LogLevel::Debug, f, std::forward<Args>(a)...); }
template <class... Args> void LogTrace(std::format_string<Args...> f, Args&&... a) { LogAt(LogLevel::Trace, f, std::forward<Args>(a)...); }

// Rate limiter for messages that could otherwise fire every frame.
class LogThrottle {
public:
    explicit LogThrottle(double intervalSeconds) : interval_(intervalSeconds) {}
    bool Allow();
    std::uint32_t Suppressed() const { return suppressed_; }

private:
    double interval_;
    std::chrono::steady_clock::time_point last_{};
    bool first_ = true;
    std::uint32_t suppressed_ = 0;
};

} // namespace rr
