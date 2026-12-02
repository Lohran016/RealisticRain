#ifndef RR_BSPLINE_HLSLI
#define RR_BSPLINE_HLSLI
// Cubic B-spline sampling of a texture by four bilinear taps, shared by shaders/composite.hlsl (the film, the blurred scene) and
// shaders/splat.hlsl (the water sheet into the water surface). Compiled by the C++ compiler for the unit tests too
// (tests/test_sheet_surface.cpp), which check it against the spline itself.
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

// Cubic B-spline weights by four bilinear taps placed between the texels, so that the hardware blend produces them: maps
// stored in texels a few pixels wide read smooth instead of showing the grid. Bilinear shows it as steps along an edge and
// as diamonds on anything a texel or two across.
struct Cubic {
    float2 p0, p1; // the two columns and rows to read (texture coordinates)
    float2 g0, g1; // their weights
};

RR_FN Cubic CubicTaps(float2 uv, float2 size) {
    float2 st = uv * size - 0.5f;
    float2 i = floor(st);
    float2 f = st - i;
    float2 f2 = f * f, f3 = f2 * f;
    float2 w0 = (1.0f - 3.0f * f + 3.0f * f2 - f3) / 6.0f;
    float2 w1 = (4.0f - 6.0f * f2 + 3.0f * f3) / 6.0f;
    float2 w3 = f3 / 6.0f;
    float2 w2 = 1.0f - w0 - w1 - w3;
    Cubic c;
    c.g0 = w0 + w1;
    c.g1 = w2 + w3;
    c.p0 = (i - 0.5f + w1 / c.g0) / size; // between texels i-1 and i, at the ratio w1 : w0
    c.p1 = (i + 1.5f + w3 / c.g1) / size; // between texels i+1 and i+2, at the ratio w3 : w2
    return c;
}

RR_NAMESPACE_END

#endif
