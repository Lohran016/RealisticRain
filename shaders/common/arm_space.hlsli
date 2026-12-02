#ifndef RR_ARM_SPACE_HLSLI
#define RR_ARM_SPACE_HLSLI
// A wiper arm's space: at which arm angle, and where along its blade, the blade passes a point of the glass.
//
// A plain arm turns its blade with it: a point at radius r from the pivot lies under the blade, r along it, when the arm lies
// asin(offset / r) short of the point's own direction (the blade's line runs `offset` beside the arm's, left of its direction).
//
// A pantograph (2026-11-12; a parallel linkage, on coaches: the blade stays upright while the arm swings - the user: "ficando reta
// enquanto o corpo se move", and the water was wiped as by a plain wiper) keeps its blade's direction d (angle panto.y) while the
// blade's middle runs on a circle of radius R (panto.x) about the pivot. A point p = pivot + R dir(a) + s d lies under the blade with
// the arm at a = panto.y - asin(cross(p - pivot, d) / R), s along the blade from its middle. Its radius in this space is panto.z + s
// (panto.z > the blade's half length): the blade then reaches from its inner radius to its tip like a plain arm's, and the shaders'
// tests - the sweep from one angle to the next, the bins along the blade, its ends - hold for both. The arm's stroke stays within a
// quarter turn of the blade's direction (src/simulation/game_blades.cpp checks it), where asin's branch holds.
// panto.x 0: a plain arm. Shared by the shaders and the unit tests (tests/test_arm_space.cpp).
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

// The arm-space radius and the arm angle that bring the blade to glass point g; false where no position of the arm does (a
// pantograph's line never lies farther than R across its direction from the pivot; a plain arm's never nearer than |offset|).
RR_FN bool ArmPolar(float2 g, float2 pivot, float offset, float4 panto, RR_OUT(float) rad, RR_OUT(float) ang) {
    float2 rel = g - pivot;
    if (panto.x > 0.0f) {
        float2 d = float2(cos(panto.y), sin(panto.y));
        float sn = (rel.x * d.y - rel.y * d.x) / panto.x;
        if (abs(sn) >= 1.0f) {
            rad = -1.0f;
            ang = 0.0f;
            return false;
        }
        ang = panto.y - asin(sn);
        rad = panto.z + dot(rel - float2(cos(ang), sin(ang)) * panto.x, d);
        return true;
    }
    rad = length(rel);
    if (rad <= abs(offset)) {
        ang = 0.0f;
        return false;
    }
    ang = atan2(rel.y, rel.x) - asin(offset / rad);
    return true;
}

// The glass point at arm-space radius rad of the blade with its arm at angle ang: the inverse of ArmPolar.
RR_FN float2 ArmPoint(float2 pivot, float offset, float4 panto, float ang, float rad) {
    if (panto.x > 0.0f) return pivot + float2(cos(ang), sin(ang)) * panto.x + float2(cos(panto.y), sin(panto.y)) * (rad - panto.z);
    float a = ang + asin(clamp(offset / max(rad, 1e-4f), -1.0f, 1.0f));
    return pivot + float2(cos(a), sin(a)) * rad;
}

// The blade's direction (unit, from its inner end toward its tip) with its arm at angle ang.
RR_FN float2 ArmBladeDir(float4 panto, float ang) {
    float b = panto.x > 0.0f ? panto.y : ang;
    return float2(cos(b), sin(b));
}

// How far the blade moves at arm-space radius rad per radian the arm turns (m/rad): a plain arm's point runs on its radius, every
// point of a pantograph's blade with its middle.
RR_FN float ArmSpeedRadius(float4 panto, float rad) { return panto.x > 0.0f ? panto.x : rad; }

// The blade's own velocity (m/s) at arm-space radius rad, the arm at angle ang turning at omega (rad/s).
RR_FN float2 ArmBladeVelocity(float2 pivot, float offset, float4 panto, float ang, float rad, float omega) {
    if (panto.x > 0.0f) return float2(-sin(ang), cos(ang)) * (omega * panto.x);
    float2 r = ArmPoint(pivot, offset, panto, ang, rad) - pivot;
    return float2(-r.y, r.x) * omega;
}

// The angle (rad, in [-pi, pi)) by which point p lies past the blade with its arm at angle `blade` (positive: on the side the
// angle grows toward). A plain arm as it always was (points inside |offset| clamped); -pi where a pantograph's blade never comes.
RR_FN float ArmPastBlade(float2 p, float2 pivot, float offset, float4 panto, float blade) {
    float a = -3.14159265f; // (one exit: fxc)
    if (panto.x > 0.0f) {
        float rad, ang;
        if (ArmPolar(p, pivot, offset, panto, rad, ang)) a = ang - blade;
    } else {
        float2 rel = p - pivot;
        float rad = max(length(rel), 1e-4f);
        a = atan2(rel.y, rel.x) - asin(clamp(offset / rad, -1.0f, 1.0f)) - blade;
    }
    return a - 6.2831853f * floor((a + 3.14159265f) / 6.2831853f);
}

RR_NAMESPACE_END

#endif
