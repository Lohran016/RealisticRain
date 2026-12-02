#include "ui/number_format.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace rr::ui {
namespace {
char g_decimal = ',', g_thousands = '.';
}

void SetNumberStyle(NumberStyle style) {
    g_decimal = style == NumberStyle::English ? '.' : ',';
    g_thousands = style == NumberStyle::English ? ',' : (style == NumberStyle::Space ? ' ' : '.');
}

const char* FormatFixed(char* out, std::size_t n, double v, int decimals, bool thousands) {
    if (!out || n == 0) return out;
    if (!std::isfinite(v)) {
        std::snprintf(out, n, "-");
        return out;
    }
    if (decimals < 0) decimals = 0;
    if (decimals > 6) decimals = 6;
    char tmp[64];
    std::snprintf(tmp, sizeof(tmp), "%.*f", decimals, v);
    const char* p = tmp;
    bool negative = false;
    if (*p == '-') {
        negative = true;
        ++p;
    }
    // "-0.00" -> "0.00"
    bool allZero = true;
    for (const char* q = p; *q; ++q)
        if (*q >= '1' && *q <= '9') allZero = false;
    if (allZero) negative = false;

    const char* dot = std::strchr(p, '.');
    const std::size_t intLen = dot ? static_cast<std::size_t>(dot - p) : std::strlen(p);
    std::size_t o = 0;
    auto put = [&](char ch) {
        if (o + 1 < n) out[o++] = ch;
    };
    if (negative) put('-');
    for (std::size_t i = 0; i < intLen; ++i) {
        put(p[i]);
        const std::size_t left = intLen - i - 1;
        if (thousands && left > 0 && left % 3 == 0) put(g_thousands);
    }
    if (dot) {
        put(g_decimal);
        for (const char* q = dot + 1; *q; ++q) put(*q);
    }
    out[o] = '\0';
    return out;
}

int DecimalsOf(const char* f) {
    if (!f) return 2;
    const char* dot = std::strchr(f, '.');
    if (!dot || dot[1] < '0' || dot[1] > '9') return std::strchr(f, 'f') ? 6 : 2;
    return dot[1] - '0';
}

} // namespace rr::ui
