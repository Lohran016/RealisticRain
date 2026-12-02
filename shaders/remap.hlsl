// entries: cs:CSRemapDrops=remap_drops cs:CSRemapField=remap_field cs:CSShiftRows=remap_shift
// Keeps the water where it is on the glass when the pane's measured geometry changes (calibration refinements while
// the driver looks around): drops and the film/micro-droplet field are moved from the old pane coordinates to the new
// ones. new = A old + b, with A and b from the old and new planes (A is close to the identity: the plane barely turns).
// A door window's water rides with its glass (src/graphics/rain_system.cpp ShiftWindowWater): drops by CSRemapDrops, the film
// field, the water sheet and its hole maps by whole rows (CSShiftRows: an exact copy, no blur).
#include "common/sim_shared.hlsli"

cbuffer RemapCB : register(b0) {
    float4 g_a;     // A row major: (a11, a12, a21, a22)
    float4 g_b;     // xy b (m), zw new pane size (m)
    float4 g_old;   // xy old pane size (m), zw field size (texels)
    uint4 g_count;  // x drop capacity; y 0 for a film field, or for a water sheet (shaders/sheet.hlsl) the float bits of the old
                    // cell's area over the new one's (its depth is water per area: the volume stays when the pane's size changes);
                    // CSShiftRows: z the rows to move down the glass (int bits; texture rows grow down the glass)
};

RWStructuredBuffer<Drop> g_drops : register(u0);
Texture2D<float4> g_fieldIn : register(t0);
RWTexture2D<float4> g_fieldOut : register(u1);
RWByteAddressBuffer g_ledger : register(u2); // a water sheet's ledger (common/sim_shared.hlsli): the water the move takes off the glass
SamplerState g_linearClamp : register(s0);
groupshared float gsLost[64];

float2 Rotate(float2 v) { return float2(dot(g_a.xy, v), dot(g_a.zw, v)); }

[numthreads(64, 1, 1)]
void CSRemapDrops(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count.x) return;
    Drop d = g_drops[id.x];
    if ((d.flags & kDropAlive) == 0u) return;
    d.pos = Rotate(d.pos) + g_b.xy;
    d.prevPos = Rotate(d.prevPos) + g_b.xy;
    d.vel = Rotate(d.vel);
    d.lobe.xy = Rotate(d.lobe.xy);
    g_drops[id.x] = d; // drops now outside the pane leave it in the next simulation step
}

// Each texel of the new field reads the old field at the same point of the glass (outside the old pane: dry). A water sheet's depth
// is scaled by the cells' area ratio, so a calibration that makes the pane 1 % larger does not make 1 % more water; and its cells
// whose water the move takes off the glass (a lowered window's glass sliding into the door, past the seal) book it as out in the
// ledger's own word for a remap (kLedgerRemapOut, nL: not over an edge, so not in word 11, the four edges' sum; the ledger is cleared
// after each frame's copy, so it lands in the next frame's reading).
[numthreads(8, 8, 1)]
void CSRemapField(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    bool sheet = g_count.y != 0u;
    float lost = 0.0f;
    if (id.x < (uint)g_old.z && id.y < (uint)g_old.w) {
        float2 uvNew = (float2(id.xy) + 0.5f) / g_old.zw;
        float2 gNew = float2((uvNew.x - 0.5f) * g_b.z, (1.0f - uvNew.y) * g_b.w);
        float2 q = gNew - g_b.xy;
        float det = g_a.x * g_a.w - g_a.y * g_a.z;
        float2 gOld = float2(g_a.w * q.x - g_a.y * q.y, -g_a.z * q.x + g_a.x * q.y) / det;
        float2 uvOld = float2(gOld.x / g_old.x + 0.5f, 1.0f - gOld.y / g_old.y);
        bool inside = all(uvOld >= 0.0f) && all(uvOld <= 1.0f);
        float4 moved = g_fieldIn.SampleLevel(g_linearClamp, uvOld, 0);
        moved.w = g_fieldIn.Load(int3(min(uint2(uvOld * g_old.zw), uint2(g_old.zw) - 1u), 0)).w; // a seed does not blend
        if (sheet) {
            moved.x *= asfloat(g_count.y);
            // This thread's own cell of the old sheet: where its centre goes on the new pane. Off it, its water leaves the glass.
            float2 gWas = float2((uvNew.x - 0.5f) * g_old.x, (1.0f - uvNew.y) * g_old.y);
            float2 gTo = Rotate(gWas) + g_b.xy;
            bool stays = abs(gTo.x) <= 0.5f * g_b.z && gTo.y >= 0.0f && gTo.y <= g_b.w;
            float cellNl = g_old.x * g_old.y / (g_old.z * g_old.w) * 1e9f; // nL of 1 mm on an old cell
            if (!stays) lost = max(g_fieldIn.Load(int3(id.xy, 0)).x, 0.0f) * cellNl;
        }
        g_fieldOut[id.xy] = inside ? moved : float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    gsLost[gi] = lost;
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u && sheet) {
        float sum = 0.0f;
        [loop] for (uint j = 0; j < 64u; ++j) sum += gsLost[j];
        if (sum > 0.0f) g_ledger.InterlockedAdd(4u * kLedgerRemapOut, (uint)(sum + 0.5f));
    }
}

// A grid's content moved down the glass by whole rows (z rows; up for a negative count): each texel takes the one k rows above it,
// unchanged - film, micro-droplets, the droplets' seed, a sheet cell's depth, velocity and turbidity -, and rows with nothing above
// them in the pane come in dry (a lowered glass's top shows glass that came from above the pane's top: none of it is water; a raised
// glass comes out of the door, dry). A water sheet's cells whose water the move takes off the pane (into the door past the seal, or
// above its top) book it as out in the ledger's own word for a move, kLedgerRemapOut (nL), as CSRemapField does.
[numthreads(8, 8, 1)]
void CSShiftRows(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    bool sheet = g_count.y != 0u;
    int rows = asint(g_count.z);
    float lost = 0.0f;
    if (id.x < (uint)g_old.z && id.y < (uint)g_old.w) {
        int from = (int)id.y - rows, to = (int)id.y + rows, h = (int)g_old.w;
        g_fieldOut[id.xy] = from >= 0 && from < h ? g_fieldIn.Load(int3(id.x, from, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        if (sheet && (to < 0 || to >= h)) lost = max(g_fieldIn.Load(int3(id.xy, 0)).x, 0.0f) * (g_old.x * g_old.y / (g_old.z * g_old.w) * 1e9f);
    }
    gsLost[gi] = lost;
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u && sheet) {
        float sum = 0.0f;
        [loop] for (uint j = 0; j < 64u; ++j) sum += gsLost[j];
        if (sum > 0.0f) g_ledger.InterlockedAdd(4u * kLedgerRemapOut, (uint)(sum + 0.5f));
    }
}
