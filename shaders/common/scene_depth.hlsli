#ifndef RR_SCENE_DEPTH_HLSLI
#define RR_SCENE_DEPTH_HLSLI
// The game's scene depth buffer to metric view depth. The cabin and the world are drawn with their own reversed, infinite
// projections (projection depth = near / view depth) into separate ranges of the viewport depth: the world into
// [worldMin, worldMax] (about [0.01, 0.9]), the cabin into [cabinMin, 1] (about [0.9, 1.0]); below worldMin is the sky
// (the design notes 5 and 6.6).
// Shared by the composite (shaders/composite.hlsl), the traffic probe (shaders/traffic.hlsl) and the unit tests.
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

// depth2 = (cabin near (m), cabin range start, world range start, world range end), nearWorld the world projection's near
// plane (m). The cabin is returned at its own metric depth, the sky as 1e9.
RR_FN float SceneViewDepth(float d, float nearWorld, float4 depth2) {
    if (d >= depth2.y) return depth2.x / max((d - depth2.y) / max(1.0f - depth2.y, 1e-4f), 1e-7f);
    if (d > depth2.z) return nearWorld / max((d - depth2.z) / max(depth2.w - depth2.z, 1e-4f), 1e-7f);
    return 1e9f;
}

// True for a depth value of the world: not the cabin, not the sky.
RR_FN bool SceneIsWorld(float d, float4 depth2) { return d < depth2.y && d > depth2.z; }

RR_NAMESPACE_END

#endif
