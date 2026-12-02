#include "simulation/projection_finder.h"

#include <cmath>
#include <format>

namespace rr::sim {
namespace {

bool Near0(float v, float eps = 1e-5f) { return std::fabs(v) <= eps; }

// m is row-major: clip = view_row_vector * M (D3D convention); element (r, c) = m[r * 4 + c].
thread_local const char* g_why = nullptr; // diagnostics only (ExplainProjectionCandidates): why the last decode failed (per thread: two callers since 2026-11-16)

bool Reject(const char* why) {
    g_why = why;
    return false;
}

bool DecodeRowMajor(const float* m, double aspect, ProjectionInfo& out) {
    const float xs = m[0], ys = m[5];
    const float w = m[11]; // view z -> clip w
    if (!(std::fabs(w) == 1.0f) || !Near0(m[15], 1e-6f)) return Reject("w or m33");
    if (!(xs > 0.15f && xs < 10.0f && ys > 0.15f && ys < 10.0f)) return Reject("scale out of range");
    if (!Near0(m[1]) || !Near0(m[2]) || !Near0(m[3]) || !Near0(m[4]) || !Near0(m[6]) || !Near0(m[7]) || !Near0(m[12]) || !Near0(m[13])) return Reject("off-diagonal terms");
    if (std::fabs(m[8]) > 0.02f || std::fabs(m[9]) > 0.02f) return Reject("off-axis terms above 0.02"); // sub-pixel TAA/DLSS jitter only
    const double a = m[10] * w, b = m[14];
    ProjectionInfo p;
    p.tanHalfFovX = 1.0 / xs;
    p.tanHalfFovY = 1.0 / ys;
    if (b > 0.0) {
        // Reversed Z: z_ndc = a + b / z, with a = -n/(f-n) (0 for an infinite far plane) and b = f n / (f - n).
        if (a > 1e-3 || a < -0.5) return Reject("reversed-Z depth terms");
        p.reversedZ = true;
        p.nearPlane = b / (1.0 - a);
        p.farPlane = a < -1e-9 ? -b / a : 0.0;
    } else if (b < 0.0) {
        // Standard Z: a = f/(f-n), b = -f n/(f-n).
        if (a < 0.5 || a > 1.5) return Reject("standard depth terms");
        p.reversedZ = false;
        p.nearPlane = -b / a;
        p.farPlane = a > 1.0 + 1e-9 ? b / (1.0 - a) : 0.0;
    } else {
        return Reject("no depth term");
    }
    if (!(p.nearPlane > 0.003 && p.nearPlane < 5.0)) return Reject("near plane out of range");
    const double fovY = 2.0 * std::atan(p.tanHalfFovY) * 57.29577951308232;
    if (fovY < 15.0 || fovY > 130.0) return Reject("FOV out of range");
    if (aspect > 0.0) {
        const double a2 = p.tanHalfFovX / p.tanHalfFovY;
        if (std::fabs(a2 - aspect) > 0.05 * aspect) return Reject("aspect differs from the picture's");
    }
    p.valid = true;
    out = p;
    return true;
}

} // namespace

bool DecodeProjection(const float* m, double aspect, ProjectionInfo& out) {
    if (DecodeRowMajor(m, aspect, out)) {
        out.columnMajor = false;
        return true;
    }
    float t[16];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) t[r * 4 + c] = m[c * 4 + r];
    if (DecodeRowMajor(t, aspect, out)) {
        out.columnMajor = true;
        return true;
    }
    return false;
}

long long FindProjection(const float* data, std::size_t count, double aspect, ProjectionInfo& out) {
    for (std::size_t i = 0; i + 16 <= count; i += 4) {
        // Cheap pre-filter: a projection has an exact +-1 for w and a positive diagonal.
        const float* m = data + i;
        const bool maybeRow = std::fabs(m[11]) == 1.0f && m[0] > 0.0f && m[5] > 0.0f;
        const bool maybeCol = std::fabs(m[14]) == 1.0f && m[0] > 0.0f && m[5] > 0.0f;
        if ((maybeRow || maybeCol) && DecodeProjection(m, aspect, out)) return static_cast<long long>(i);
    }
    return -1;
}

int ExplainProjectionCandidates(const float* data, std::size_t count, double aspect, int max, std::string& text) {
    int found = 0;
    for (std::size_t i = 0; i + 16 <= count; i += 4) {
        const float* m = data + i;
        if (!(std::fabs(m[11]) == 1.0f || std::fabs(m[14]) == 1.0f)) continue;
        // Only what has a projection's scale on its diagonal: interface and other matrices with a +-1 there are noise.
        if (!(m[0] > 0.15f && m[0] < 10.0f && m[5] > 0.15f && m[5] < 10.0f)) continue;
        ProjectionInfo p;
        g_why = "transposed form";
        const bool row = std::fabs(m[11]) == 1.0f;
        float t[16];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) t[r * 4 + c] = m[c * 4 + r];
        if (row ? DecodeRowMajor(m, aspect, p) : DecodeRowMajor(t, aspect, p)) continue;
        if (found++ >= max) continue;
        text += std::format(" [at {} {}: {} |", i, row ? "row" : "col", g_why ? g_why : "?");
        for (int k = 0; k < 16; ++k) text += std::format(" {:.4g}", m[k]);
        text += "]";
    }
    return found;
}

double LinearizeDepth(double d, const ProjectionInfo& p) {
    const double n = p.nearPlane;
    if (p.reversedZ) {
        if (p.farPlane <= 0.0) return d > 1e-12 ? n / d : 1e9;
        const double f = p.farPlane;
        return f * n / (d * (f - n) + n);
    }
    const double f = p.farPlane > 0.0 ? p.farPlane : 1e7;
    return f * n / (f - d * (f - n));
}

} // namespace rr::sim
