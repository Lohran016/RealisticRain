// entries: cs:CSSealDrops=seal_drops cs:CSSealField=seal_field cs:CSSealFxDrops=seal_fx_drops cs:CSSealFxMicro=seal_fx_micro
// A door window by the engine's own pane (composite.hlsl EngineDoorGlass) keeps its water on the CLOSED glass: nothing moves in
// the simulation, the composite draws each point of the glass where the glass stands now. What goes into the door therefore
// stayed as it was - drops, film, micro-droplets - and came back out with the glass: "as microgotas não estão sendo limpadas
// quando o vidro é abaixado e sobe novamente" (the user, 2026-11-14). A window's seal wipes the glass that passes it. Here the
// water of every point of the glass that opens which does not show in the window now is taken off, each frame the glass is
// down: it comes back out dry, as the condensation on its inside does (sim::CabinFog::SetGlassDrop).
//
// Which glass that is, by the game's own masks, as the composite tells it: a point c of the closed glass belongs to the glass
// that opens under its mask, or on the rim the mask leaves out round its outline where no mask tells glass that stands
// (DoorGlassRim); it stands now at c + travel, and shows there under the closed glass's outline or beside it within the rim -
// never below it: the outline's lower edge is the seal.
#include "common/sim_shared.hlsli"

cbuffer SealCB : register(b0) {
    float4 g_pane;   // xy the pane's size (m), zw the grid's size (texels)
    float4 g_mask;   // the mask of the glass that opens, on the pane (x from its middle, y up from its bottom, m): x its left, y its right,
                     // z its top, w its height
    float4 g_flip;   // x 1: the mask's u runs against the pane's x; y 1: its rows run up the glass; z 1: a mask of the glass that never
                     // opens is bound (t2), laid over the whole pane
    float4 g_travel; // where the glass stands from its closed place: x down (m), y along the window (m)
    uint4 g_count;   // x the drops' capacity; y 1: a water sheet - the water taken off is booked in its ledger
};

RWStructuredBuffer<Drop> g_drops : register(u0);
Texture2D<float4> g_fieldIn : register(t0);
Texture2D<float4> g_doorMask : register(t1);
Texture2D<float4> g_fixedMask : register(t2);
RWTexture2D<float4> g_fieldOut : register(u1);
RWByteAddressBuffer g_ledger : register(u2);
SamplerState g_linearClamp : register(s0);
#ifndef RR_SEAL_PIXEL // (no group memory in a pixel shader: seal_fx_ps.hlsl compiles this file's PSSealFxMap)
groupshared float gsLost[64];
#endif

static const float kRim = 0.008f;      // m: one step of the rim (composite.hlsl kDoorRim)
static const int kRimSteps = 4;        // (kDoorRimSteps)
// Along the pane the rim reaches as far as the composite's (kDoorRimStepsAlong: 10 steps, those past kRimSteps twice as long - 12.8
// cm): an American truck's mask ends well inside its clear glass toward the front pillar, the composite takes that strip for the glass
// that opens and rides it with the window, and the seal reached only 3.2 cm - the strip came back out wet (the round 13 review,
// 2026-11-17: the International 9900i, the Volvo VNL 2018 and VNR, the Freightliner Cascadia 2019).
static const int kRimStepsAlong = 10;
float RimReach(int r) { return kRim * (float)(r <= kRimSteps ? r : kRimSteps + 2 * (r - kRimSteps)); }
static const float kChannel = 0.055f;  // m: the band of glass straight above the mask, in its frame's channel while closed (kDoorChannel)

// The mask at pane point q with the glass closed: 1 the glass that opens, 0 none (composite.hlsl DoorMaskClosed).
float MaskAt(float2 q) {
    float2 uv = float2((q.x - g_mask.x) / max(g_mask.y - g_mask.x, 1e-3f), (g_mask.z - q.y) / max(g_mask.w, 1e-3f));
    if (g_flip.x > 0.5f) uv.x = 1.0f - uv.x;
    if (g_flip.y > 0.5f) uv.y = 1.0f - uv.y;
    if (any(uv < 0.0f) || any(uv > 1.0f)) return 0.0f;
    uv = clamp(uv, 0.004f, 0.996f);
    return g_doorMask.SampleLevel(g_linearClamp, uv, 0).r;
}

// The glass of the window that never opens (composite.hlsl FixedGlassAt): with no mask of it, all the glass beside the mask is.
float FixedAt(float2 q) {
    if (g_flip.z < 0.5f) return 1.0f;
    float2 uv = float2(q.x / max(g_pane.x, 1e-3f) + 0.5f, 1.0f - q.y / max(g_pane.y, 1e-3f));
    if (any(uv < 0.0f) || any(uv > 1.0f)) return 1.0f;
    return g_fixedMask.SampleLevel(g_linearClamp, uv, 0).r;
}

bool Opens(float2 c) {
    if (MaskAt(c) >= 0.5f) return true;
    if (FixedAt(c) >= 0.5f) return false;
    // (DoorGlassRim's reach: along the pane kRimStepsAlong steps, up and down kRimSteps - the glass is lowered whenever this runs; a loop
    // that stops at the first hit)
    [loop] for (int r = 1; r <= kRimStepsAlong; ++r) {
        float reach = RimReach(r);
        if (max(MaskAt(c + float2(reach, 0.0f)), MaskAt(c - float2(reach, 0.0f))) >= 0.5f) return true;
        if (r <= kRimSteps && max(MaskAt(c + float2(0.0f, reach)), MaskAt(c - float2(0.0f, reach))) >= 0.5f) return true;
    }
    // (and the band straight above the mask, which comes out of the frame's channel as the glass goes down: DoorGlassRim's)
    [loop] for (int s = 1; s <= 4; ++s)
        if (MaskAt(c - float2(0.0f, kChannel * 0.25f * (float)s)) >= 0.5f) return true;
    return false;
}

bool Shows(float2 q) {
    if (MaskAt(q) >= 0.5f) return true;
    [loop] for (int r = 1; r <= kRimStepsAlong; ++r) {
        float reach = RimReach(r);
        if (max(MaskAt(q + float2(reach, 0.0f)), MaskAt(q - float2(reach, 0.0f))) >= 0.5f) return true;
    }
    return false;
}

bool InDoor(float2 c) { return Opens(c) && !Shows(c + float2(g_travel.y, -g_travel.x)); }

[numthreads(64, 1, 1)]
void CSSealDrops(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count.x) return;
    Drop d = g_drops[id.x];
    if ((d.flags & kDropAlive) == 0u || !InDoor(d.pos)) return;
    d.pos.y = -1.0f; // below the pane: it leaves the glass in the next simulation step (as a drop a remap put off the pane)
    d.prevPos.y = -1.0f;
    g_drops[id.x] = d;
}

// A grid's cells of that glass come in dry - film, micro-droplets and their seed, a sheet cell's depth, velocity and turbidity, a
// hole map's cell; the others are copied as they are. A water sheet books what is taken in the ledger's word for a move
// (kLedgerRemapOut, nL), as the rows a followed glass takes into its door do (remap.hlsl CSShiftRows).
#ifndef RR_SEAL_PIXEL
[numthreads(8, 8, 1)]
void CSSealField(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    bool sheet = g_count.y != 0u;
    float lost = 0.0f;
    if (id.x < (uint)g_pane.z && id.y < (uint)g_pane.w) {
        float2 uv = (float2(id.xy) + 0.5f) / g_pane.zw;
        float2 c = float2((uv.x - 0.5f) * g_pane.x, (1.0f - uv.y) * g_pane.y);
        float4 was = g_fieldIn.Load(int3(id.xy, 0));
        bool gone = InDoor(c);
        if (gone && sheet) lost = max(was.x, 0.0f) * (g_pane.x * g_pane.y / (g_pane.z * g_pane.w) * 1e9f);
        g_fieldOut[id.xy] = gone ? float4(0.0f, 0.0f, 0.0f, 0.0f) : was;
    }
    gsLost[gi] = lost;
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u && sheet) {
        float sum = 0.0f;
        [loop] for (uint j = 0; j < 64u; ++j) sum += gsLost[j];
        if (sum > 0.0f) g_ledger.InterlockedAdd(4u * kLedgerRemapOut, (uint)(sum + 0.5f));
    }
}
#endif

// ---- The reference water (gfx::FxWater, shaders/fxw_*.hlsl), 2026-11-17 ------------------------------------------------------------
// The same seal on the reference water's own state - "essa chuva nova não está sendo limpada quando abaixa o vidro" (the user,
// 2026-11-17): it had none, and on a door window by the engine's pane all it held in the door came back out with the glass. Its drops,
// its trail (the water map's level 0), its thick water, a worn blade's traces and its micro map. The constants are SealCB's, with
// g_travel.z the metres of glass per atlas unit (hlsl::kFxUnitMetres) and g_count.x this water's drop capacity; pane point c as above.

struct FxDrop { // shaders/fxw_sim.hlsl
    float2 pos; // atlas units, x from the pane's left edge, y down from its top
    float2 vel;
    float life;
    float size;
    float seed;
    float carried;
    float grown;
    float stick;
    float wiper;
    float impact;
    float pushed;
    float spare;
};

RWStructuredBuffer<FxDrop> g_fxDrops : register(u3);
RWTexture2D<uint> g_fxMicro : register(u4); // common/fxw_micro.hlsli FxMicroPack
Texture2D<float4> g_fxMapIn : register(t3);

[numthreads(64, 1, 1)]
void CSSealFxDrops(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count.x) return;
    FxDrop d = g_fxDrops[id.x];
    if (d.life <= 0.0f) return;
    const float unit = g_travel.z;
    if (!InDoor(float2(d.pos.x * unit - 0.5f * g_pane.x, g_pane.y - d.pos.y * unit))) return;
    d.life = 0.0f; // (it leaves the glass, as a drop a remap put off the pane: fxw_water.hlsl CSFxRemapDrops)
    g_fxDrops[id.x] = d;
}

// One of its maps (the water map's level 0, the thick water, the traces), copied into its other texture without the texels of the glass
// in the door (the full-screen triangle of fxw_water.hlsl VSFxFull, the viewport the map's size).
struct SealFxFull {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};
float4 PSSealFxMap(SealFxFull i) : SV_Target {
    const float2 c = float2((i.uv.x - 0.5f) * g_pane.x, (1.0f - i.uv.y) * g_pane.y);
    return InDoor(c) ? float4(0.0f, 0.0f, 0.0f, 0.0f) : g_fxMapIn.Load(int3(int2(i.pos.xy), 0));
}

// The micro map, in place: a texel of the glass in the door comes in dry, under a new generation (its droplets are dealt anew when they
// come back, as the micro step's own clearing does).
[numthreads(8, 8, 1)]
void CSSealFxMicro(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    g_fxMicro.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    const uint v = g_fxMicro[id.xy];
    if ((v & ~(255u << 22u)) == 0u) return; // (nothing on it: no cover, no radius, no runner's mark)
    const float2 uv = (float2(id.xy) + 0.5f) / float2((float)w, (float)h);
    if (!InDoor(float2((uv.x - 0.5f) * g_pane.x, (1.0f - uv.y) * g_pane.y))) return;
    g_fxMicro[id.xy] = (((v >> 22u) + 1u) & 255u) << 22u;
}
