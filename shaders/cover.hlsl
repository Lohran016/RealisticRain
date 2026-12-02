// entries: cs:CSCoverProbe=cover_probe
// Does the rain still reach the glass? Probes the scene depth where new drops come from: around the direction the
// relative rain arrives from, projected on the screen, or - when that direction is off screen (steep rain while
// standing) - along the top of the world seen through the windshield. Near geometry there (a bridge deck, a tunnel
// ceiling, a canopy) instead of open sky means the truck is covered. 8x8 samples, one thread each.

cbuffer CoverCB : register(b0) {
    float4 g_depthParams; // x near, y far (0 = infinite), z reversed (1/0), w linear depth below which a surface covers
    float4 g_rainNdc;     // xy NDC of the direction the rain comes from, z that direction is on screen (1/0), w probe radius (NDC)
    float4 g_band;        // windshield rectangle on screen (uv x0 y0 x1 y1): its top probed when the direction is off screen
    uint4 g_size;         // xy depth buffer size
    float4 g_glassPlane;  // the windshield's plane in view space (x right, y up, z forward): dot(xyz, p) = w (w = 0: none)
    float4 g_view;        // x, y tan of the half field of view, z how far beyond the glass the truck's own parts reach (m)
    float4 g_right;       // the camera's axes in cabin space (y up): right,
    float4 g_up;          // up,
    float4 g_forward;     // forward
    float4 g_over;        // the top of the windshield (rain off screen): x sin of the least elevation of a sample's ray, y the
                          // least height of a covering surface above the eye (m), z its greatest horizontal distance (m); w the
                          // greatest horizontal distance when the rain's way is on screen (m; 0: none, as before 2026-11-17)
};

Texture2D<float> g_depth : register(t0);
RWByteAddressBuffer g_out : register(u0); // 0: samples on near geometry, 4: on open sky / far, 8: samples of the world,
                                           // 12: the nearest covering sample's 1 / depth (float bits: the log says how near)

float LinearDepth(float d) {
    float n = g_depthParams.x, f = g_depthParams.y;
    if (g_depthParams.z > 0.5f) return f > 0.0f ? f * n / (d * (f - n) + n) : n / max(d, 1e-7f);
    return f * n / max(f - d * (f - n), 1e-7f);
}

[numthreads(8, 8, 1)]
void CSCoverProbe(uint3 id : SV_DispatchThreadID) {
    float2 t = (float2(id.xy) + 0.5f) / 8.0f;
    float2 uv;
    if (g_rainNdc.z > 0.5f) {
        float2 ndc = g_rainNdc.xy + (t * 2.0f - 1.0f) * g_rainNdc.w;
        uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    } else {
        uv = float2(lerp(g_band.x, g_band.z, t.x), lerp(g_band.y, lerp(g_band.y, g_band.w, 0.35f), t.y));
    }
    if (any(uv < 0.0f) || any(uv > 1.0f)) return;
    float z = LinearDepth(g_depth.Load(int3(uint2(uv * float2(g_size.xy)), 0)));
    // The cabin (pillars, roof lining, dashboard) is drawn into a compressed depth range and reads as a few decimetres:
    // it hides the outside, it is not what the rain falls through.
    if (z < 1.0f) return;
    // Nor is the truck's own outside just beyond its glass (a sun visor over the windshield): a bridge or a canopy over the
    // cab lies metres beyond the glass.
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    if (g_glassPlane.w > 0.0f) {
        float denom = dot(g_glassPlane.xyz, float3(ndc.x * g_view.x, ndc.y * g_view.y, 1.0f));
        float zGlass = denom > 1e-4f ? g_glassPlane.w / denom : -1.0f;
        if (zGlass > 0.0f && z < zGlass + g_view.z) return;
    }
    bool near = z < g_depthParams.w;
    // (the ray of this sample per unit of view depth, in cabin space, y up)
    float3 dir = g_right.xyz * (ndc.x * g_view.x) + g_up.xyz * (ndc.y * g_view.y) + g_forward.xyz;
    if (g_rainNdc.z > 0.5f && g_over.w > 0.0f) {
        // The rain's way on the picture - it comes slantwise: the wind, and above all the truck's own speed, which brings it from
        // ahead. Only what lies over the truck covers it there too: a surface 1.5 m above the eye or more, at most g_over.w away on
        // the level (a bridge, a tunnel's ceiling, a canopy - farther than straight over the cab, the rain coming slantwise). The
        // user, 2026-11-17 in ATS: at about 100 km/h with the rain at 1.0 (the storm's wind on top) the probe looked a few degrees
        // above the horizon, took the trees and the ground ahead 8-9 m away for a roof ("covered - 64 of 64 samples ... nearest
        // 8.41 m") and no drop landed any more: "as gotas simplesmente pararam de cair por completo".
        float3 p = dir * z;
        near = near && p.y >= g_over.y && length(p.xz) <= g_over.w;
    }
    if (g_rainNdc.z < 0.5f) {
        // The rain falls steeply (the truck stands) and its way is off the picture: only what lies over the truck covers
        // it - a sample whose ray rises at least 20 deg, on a surface 1.5 m above the eye or more and at most 6 m away on
        // the level. The top of the DAF XF's windshield (Space Cab, Space Cab Plus, Super Space Cab) reaches 5-16 deg
        // only: its probe took the road and the wooded hill ahead, 8.6-10 m away, for a canopy, and the rain stopped while
        // the camera stood still (the user's reports, 2026-11-04: cover 1.00, no drops; s102: 34 of 56 samples "near").
        if (dir.y < g_over.x * length(dir)) return;
        float3 p = dir * z;
        near = near && p.y >= g_over.y && length(p.xz) <= g_over.z;
    }
    uint previous;
    g_out.InterlockedAdd(8, 1u, previous);
    g_out.InterlockedAdd(near ? 0 : 4, 1u, previous);
    if (near) g_out.InterlockedMax(12, asuint(1.0f / z), previous); // positive floats order as their bits
}
