#ifndef RR_BLADE_HLSLI
#define RR_BLADE_HLSLI
#include "common/arm_space.hlsli" // ArmPastBlade: the same for a pantograph's arm
// Angle (rad, in [-pi, pi)) by which point p lies past the line of a blade at angle `blade` around `pivot`, the blade
// lying `offset` metres beside its arm's line (positive: on the side the angle grows toward).
float PastBlade(float2 p, float2 pivot, float offset, float blade) {
    float2 rel = p - pivot;
    float rad = max(length(rel), 1e-4f);
    float a = atan2(rel.y, rel.x) - asin(clamp(offset / rad, -1.0f, 1.0f)) - blade;
    return a - 6.2831853f * floor((a + 3.14159265f) / 6.2831853f);
}
#endif
