// entries: cs:CSTrafficGrid=traffic_grid
// The traffic probe (src/simulation/traffic_tracker.h): the scene depth reduced to a grid of the nearest surface above the
// road per cell. Each cell takes a sparse 4x4 sample of its block and keeps the nearest sample whose point lies between
// kMinHeight and kMaxHeight above the road (the road itself, the cabin and the truck's own parts left out), so a vehicle's
// lower half is not hidden by the road just in front of it. The depth is decoded exactly as the composite does
// (common/scene_depth.hlsli): the world's own viewport range only; the cabin and the sky are left out.

#include "common/scene_depth.hlsli"

cbuffer TrafficCB : register(b0) {
    float4 g_depthParams; // x the world's near plane (m), y far (unused), z reversed (unused), w the cabin's joint above the road (m)
    uint4 g_sizes;        // x, y depth size; z, w grid size
    float4 g_view;        // x, y tan of the half field of view; z, w the nearest and farthest depth kept (m)
    float4 g_eye;         // xyz the eye (cabin space); w the least height above the road
    float4 g_right;       // the camera's axes in cabin space (y up)
    float4 g_up;
    float4 g_forward;     // w the greatest height above the road
    float4 g_depth2;      // the composite's depth2: cabin near (m), cabin range start, world range start, world range end
};

Texture2D<float> g_depth : register(t0);
RWTexture2D<float> g_grid : register(u0); // view depth (m), 0: nothing above the road in the cell

[numthreads(8, 8, 1)]
void CSTrafficGrid(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_sizes.z || id.y >= g_sizes.w) return;
    uint2 b0 = id.xy * g_sizes.xy / g_sizes.zw;
    uint2 b1 = max((id.xy + 1u) * g_sizes.xy / g_sizes.zw, b0 + 1u);
    uint2 stride = max((b1 - b0) / 4u, uint2(1u, 1u));
    float best = 0.0f;
    for (uint y = b0.y; y < b1.y; y += stride.y) {
        for (uint x = b0.x; x < b1.x; x += stride.x) {
            float d = g_depth.Load(int3(x, y, 0));
            if (!SceneIsWorld(d, g_depth2)) continue; // the cabin or the sky
            float z = SceneViewDepth(d, g_depthParams.x, g_depth2);
            if (z < g_view.z || z > g_view.w) continue;
            float2 ndc = float2((x + 0.5f) / g_sizes.x * 2.0f - 1.0f, 1.0f - (y + 0.5f) / g_sizes.y * 2.0f);
            float3 dir = g_right.xyz * (ndc.x * g_view.x) + g_up.xyz * (ndc.y * g_view.y) + g_forward.xyz;
            float h = g_eye.y + dir.y * z + g_depthParams.w; // above the road (the cabin's tilt left out)
            if (h < g_eye.w || h > g_forward.w) continue;
            if (best == 0.0f || z < best) best = z;
        }
    }
    g_grid[id.xy] = best;
}
