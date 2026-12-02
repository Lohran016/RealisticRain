#ifndef RR_DROP_OPTICS_HLSLI
#define RR_DROP_OPTICS_HLSLI
// The view through water lying on the outside of a pane, as geometry: the ray from the eye crosses the glass and the water
// (flat faces, parallel to the pane) and leaves through the water's own surface into the air outside.
// Compiled by fxc for the composite (shaders/composite.hlsl WaterColor) AND by the C++ compiler for the unit tests
// (tests/test_drop_optics.cpp), so both run the same equations.
//
// The pane's frame: x along the pane's width (its u axis), y up the pane (its v axis), z out of the cabin (the pane's normal,
// away from the eye). A direction is given by its tangents: (x, y) per unit of z - (0, 0) looks straight through the pane.
//
// Until 2026-11-14 the composite took the surface's tilt alone for the angle of incidence - a ray along the pane's normal,
// whatever the view: rims, the reflection's shoulder and the dark edge of total reflection lay symmetric about each drop's
// axis. A windshield is seen some 30 degrees off its normal and a door window or a side monitor's glass at 40 to 70: there
// the ray inside the water leans up to 48 degrees (asin(1 / 1.333)) toward the far side, total reflection starts at a lower
// tilt on that side and at a higher one on the near side, and a drop shows its bright and dark sides where a real one does.
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kWaterIndex = 1.333f;

// The direction a view ray takes on leaving the water.
// `grad`: the water surface's slope in the pane's frame (m of height per m along x and y).
// `viewTan`: the view ray in the air inside the cabin, as tangents in the pane's frame.
// `outTan`: the ray in the air outside, as tangents (viewTan itself when the water is flat: the slab leaves no deviation).
// `cosI`: the cosine of the angle of incidence at the water's surface (for the reflection's share).
// Returns false when the ray does not leave the water there: total internal reflection (outTan = viewTan).
RR_FN bool RefractThroughWater(float2 grad, float2 viewTan, RR_OUT(float2) outTan, RR_OUT(float) cosI) {
    outTan = viewTan;
    // Into the glass and the water: the direction along the pane is kept, the sine of the angle to the normal divided by n.
    float t2 = dot(viewTan, viewTan);
    float sinW = sqrt(t2 / (1.0f + t2)) / kWaterIndex;
    float cosW = sqrt(1.0f - sinW * sinW);
    float2 along = viewTan * (t2 > 1e-12f ? sinW / sqrt(t2) : 0.0f);
    float3 d = float3(along.x, along.y, cosW);
    float3 n = normalize(float3(-grad.x, -grad.y, 1.0f)); // the surface's normal, out of the water
    cosI = dot(d, n);
    if (cosI <= 0.0f) return false; // (a slope the ray runs along: beyond what a height field's surface shows)
    float k = 1.0f - kWaterIndex * kWaterIndex * (1.0f - cosI * cosI);
    if (k <= 0.002f) return false; // (total reflection from a sine of 0.999 on, as the composite took it before)
    float3 r = d * kWaterIndex + n * (sqrt(k) - kWaterIndex * cosI);
    if (r.z <= 1e-3f) return false; // (leaving along the pane or back toward it)
    outTan = float2(r.x, r.y) / r.z;
    return true;
}

RR_NAMESPACE_END

#endif
