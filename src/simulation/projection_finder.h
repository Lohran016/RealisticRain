#pragma once
// Recognises the game camera's perspective projection matrix inside constant-buffer data written by the game.
// The SDK exposes no camera data, and the interior FOV depends on per-truck definitions, the user's seat/FOV setting
// and speed-dependent zoom, so the plugin reads the projection the renderer actually uses. Matching is structural
// (zero pattern, w = +-z, plausible FOV/aspect/near), so it does not depend on any game-version specific offset.

#include <cstddef>
#include <string>

namespace rr::sim {

struct ProjectionInfo {
    bool valid = false;
    double tanHalfFovX = 0.0;
    double tanHalfFovY = 0.0;
    double nearPlane = 0.0;
    double farPlane = 0.0;   // 0 = infinite
    bool reversedZ = false;
    bool columnMajor = false;
};

// Decodes one 4x4 matrix (16 floats as stored). `expectedAspect` = backbuffer width/height (0 = do not check).
bool DecodeProjection(const float* m16, double expectedAspect, ProjectionInfo& out);

// Scans every 16-byte aligned position of a constant buffer. Returns the offset in floats of the first match or -1.
long long FindProjection(const float* data, std::size_t floatCount, double expectedAspect, ProjectionInfo& out);

// Diagnostics while no projection is found: up to `max` blocks of the data that look like a perspective matrix (|w| = 1,
// as stored or transposed), each with its 16 values and why it was not taken. Returns how many such blocks there were.
int ExplainProjectionCandidates(const float* data, std::size_t floatCount, double expectedAspect, int max, std::string& text);

// Linear view depth from a hardware depth value.
double LinearizeDepth(double d, const ProjectionInfo& p);

} // namespace rr::sim
