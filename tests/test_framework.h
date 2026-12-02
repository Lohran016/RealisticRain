#pragma once
// Tiny self-registering unit test framework (no third-party dependency, keeps the build reproducible offline).

#include <cmath>
#include <cstdio>
#include <format>
#include <string>
#include <vector>

namespace rrtest {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& Registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { Registry().push_back({name, fn}); }
};

inline int& FailureCount() {
    static int failures = 0;
    return failures;
}
inline int& CheckCount() {
    static int checks = 0;
    return checks;
}

inline void Fail(const char* file, int line, const std::string& message) {
    ++FailureCount();
    std::printf("    FAILED %s(%d): %s\n", file, line, message.c_str());
}

} // namespace rrtest

#define RR_TEST(name)                                                   \
    static void name();                                                 \
    static ::rrtest::Registrar name##_registrar(#name, &name);          \
    static void name()

#define RR_CHECK(cond)                                                                       \
    do {                                                                                     \
        ++::rrtest::CheckCount();                                                            \
        if (!(cond)) ::rrtest::Fail(__FILE__, __LINE__, "CHECK(" #cond ")");                 \
    } while (0)

#define RR_CHECK_EQ(a, b)                                                                                     \
    do {                                                                                                      \
        ++::rrtest::CheckCount();                                                                             \
        const auto& rr_a_ = (a);                                                                              \
        const auto& rr_b_ = (b);                                                                              \
        if (!(rr_a_ == rr_b_)) ::rrtest::Fail(__FILE__, __LINE__, std::format("CHECK_EQ({}, {})", #a, #b));   \
    } while (0)

#define RR_CHECK_NEAR(a, b, eps)                                                                              \
    do {                                                                                                      \
        ++::rrtest::CheckCount();                                                                             \
        const double rr_a_ = static_cast<double>(a);                                                          \
        const double rr_b_ = static_cast<double>(b);                                                          \
        if (!(std::fabs(rr_a_ - rr_b_) <= (eps)))                                                             \
            ::rrtest::Fail(__FILE__, __LINE__,                                                                \
                           std::format("CHECK_NEAR({}, {}, {}) -> {} vs {}", #a, #b, #eps, rr_a_, rr_b_));    \
    } while (0)

#define RR_CHECK_RANGE(v, lo, hi)                                                                             \
    do {                                                                                                      \
        ++::rrtest::CheckCount();                                                                             \
        const double rr_v_ = static_cast<double>(v);                                                          \
        if (!(rr_v_ >= (lo) && rr_v_ <= (hi)))                                                                \
            ::rrtest::Fail(__FILE__, __LINE__, std::format("CHECK_RANGE({}) = {} not in [{}, {}]", #v, rr_v_, \
                                                           static_cast<double>(lo), static_cast<double>(hi))); \
    } while (0)
