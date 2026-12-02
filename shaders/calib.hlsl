// entries: cs:CSCalibGrid=calib_grid
// Reduces the scene depth and the game glass buffer to small grids for the windshield calibration on the CPU.
// Depth: each cell keeps the minimum linear depth over a sparse 4x4 sample of its block, so thin cabin parts (pillars)
// survive. Glass: the mean inverse view depth of the covered samples and their mean position. Inverse depth is affine
// in screen space on a plane, so that pair is an exact point of the glass even where a pane covers only part of the
// block. The mean depth in the projection's [0, 1] range tells, with the view depth, which near plane the cabin uses.

cbuffer CalibCB : register(b0) {
    float4 g_depthParams; // x near, y far (0 = infinite), z reversed (1/0), w game glass bound (1/0)
    uint4 g_sizes;        // x source width, y source height, z grid width, w grid height
    float4 g_cabin;       // x the least viewport depth of the cabin's pass (it draws into [x, 1]), y 1: known (0: no share written)
};

Texture2D<float> g_depth : register(t0);
Texture2D<float2> g_glassIn : register(t1);     // x glass depth (projection [0,1]), y 1 / view depth (0 = no glass)
RWTexture2D<float2> g_grid : register(u0);      // x minimum linear scene depth (m), y mean glass projection depth
RWTexture2D<float4> g_glassGrid : register(u1); // x mean glass 1 / view depth, y covered share, zw mean sample position (px)
// The share of the cell's glass samples with the cabin behind them - the vehicle's own interior model, drawn into its own range of
// the viewport depth - rather than the outside: glass with the cabin behind it is the cabin's own (a bus's partition behind the
// driver, the glass toward its salon), and takes no rain (sim::GlassPane::cabinBehind).
RWTexture2D<float> g_cabinGrid : register(u2);

float LinearDepth(float d) {
    float n = g_depthParams.x, f = g_depthParams.y;
    if (g_depthParams.z > 0.5f) return f > 0.0f ? f * n / (d * (f - n) + n) : n / max(d, 1e-7f);
    return f * n / max(f - d * (f - n), 1e-7f);
}

[numthreads(8, 8, 1)]
void CSCalibGrid(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_sizes.z || id.y >= g_sizes.w) return;
    uint2 b0 = id.xy * g_sizes.xy / g_sizes.zw;
    uint2 b1 = max((id.xy + 1u) * g_sizes.xy / g_sizes.zw, b0 + 1u);
    uint2 stride = max((b1 - b0) / 4u, uint2(1u, 1u));
    bool glass = g_depthParams.w > 0.5f;
    float z = 1e9f, inv = 0.0f, proj = 0.0f, covered = 0.0f, total = 0.0f, cabinBehind = 0.0f;
    float2 pos = float2(0.0f, 0.0f);
    for (uint y = b0.y; y < b1.y; y += stride.y) {
        for (uint x = b0.x; x < b1.x; x += stride.x) {
            float d = g_depth.Load(int3(x, y, 0));
            z = min(z, LinearDepth(d));
            total += 1.0f;
            float2 gi = glass ? g_glassIn.Load(int3(x, y, 0)) : float2(0.0f, 0.0f);
            if (gi.y > 0.0f) {
                covered += 1.0f;
                cabinBehind += d >= g_cabin.x ? 1.0f : 0.0f;
                inv += gi.y;
                proj += gi.x;
                pos += float2(x + 0.5f, y + 0.5f);
            }
        }
    }
    float c = max(covered, 1.0f);
    g_grid[id.xy] = float2(z, proj / c);
    if (glass) g_glassGrid[id.xy] = float4(inv / c, covered / max(total, 1.0f), pos / c);
    if (glass && g_cabin.y > 0.5f) g_cabinGrid[id.xy] = cabinBehind / c;
}
