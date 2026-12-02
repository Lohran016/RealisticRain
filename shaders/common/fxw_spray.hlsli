#ifndef RR_FXW_SPRAY_HLSLI
#define RR_FXW_SPRAY_HLSLI
// The spray of the vehicle ahead on the reference water (2026-11-17; src/simulation/follow_spray.h, the design notes): how its
// cloud shares out over a pane. The CPU gives each pane the mean of what reaches it; here a point of the pane takes that mean times its share:
// by its height above the road under the cloud's top (full below it, a Gaussian fall over a quarter of it above - a car's cloud wets only a
// truck's lower glass up close) and across, by the cloud's lateral Gaussian against the pane's middle (a lead in the next lane, or a crosswind,
// wets the near side more). Shared with C++ (tests/test_follow_spray.cpp).
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

// The lateral share is held under this many times its value at the pane's middle (a cloud passing beside a pane: the near edge).
RR_CONST float kFxSprayLateralMost = 3.0f;

// The cloud's share at a height z (m above the road) under its top hc (follow_spray.h SprayHeightShare).
RR_FN float FxSprayHeight(float z, float hc) {
    if (hc <= 0.0f) return 0.0f;
    if (z <= hc) return 1.0f;
    const float e = (z - hc) / (0.25f * hc);
    return exp(-e * e);
}

// A point's share of the pane's mean: `down` 0 at the pane's top .. 1 at its bottom, `acrossM` metres from its middle along its x axis.
// band: x the pane's bottom above the road (m), y its top, z the cloud's top, w 1 / the band's mean of FxSprayHeight; lateral: x the cloud's
// axis (m from the pane's middle along its x axis), y its spread sigma (m), z the cap (kFxSprayLateralMost).
RR_FN float FxSprayShare(float down, float acrossM, float4 band, float4 lateral) {
    const float z = band.x + (1.0f - saturate(down)) * (band.y - band.x);
    const float s2 = 2.0f * max(lateral.y * lateral.y, 0.0025f);
    // exp(-((a - axis)^2 - axis^2) / 2 sigma^2): 1 at the pane's middle
    const float across = min(exp((2.0f * acrossM * lateral.x - acrossM * acrossM) / s2), max(lateral.z, 1.0f));
    return FxSprayHeight(z, band.z) * band.w * across;
}

RR_NAMESPACE_END

#endif
