// entries: cs:CSSpawn=sim_spawn
// Places new drops (CPU impacts + drops emitted by the GPU last frame) into free slots of the particle buffer.
#include "common/sim_shared.hlsli"

cbuffer SimCB : register(b0) { SimConstants C; };
cbuffer CountsCB : register(b1) { uint4 Counts; }; // x free-list count, y GPU spawn count (both from CopyStructureCount)

RWStructuredBuffer<Drop> g_drops : register(u0);
ConsumeStructuredBuffer<uint> g_freeList : register(u1);
StructuredBuffer<SpawnRecord> g_cpuSpawns : register(t0);
StructuredBuffer<SpawnRecord> g_gpuSpawnsIn : register(t1);

[numthreads(64, 1, 1)]
void CSSpawn(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    uint cpuCount = C.counts.y;
    uint gpuCount = min(Counts.y, (uint)C.drop2.w);
    // Never consume more indices than the free list holds (Counts.x was copied right before this dispatch).
    if (i >= cpuCount + gpuCount || i >= Counts.x) return;
    SpawnRecord r;
    if (i < cpuCount) r = g_cpuSpawns[i];
    else r = g_gpuSpawnsIn[i - cpuCount];
    uint slot = g_freeList.Consume();
    if (slot >= C.counts.x) return;
    // Water a blade pushes (SpawnRecord.sheet.x < 0: the sheet's bow wave, shaders/sheet.hlsl CSSheetWipeEmit) is born carried by
    // that arm's blade and as fresh as carried water: the blade contact (shaders/sim.hlsl) takes it on, and a drop the blade does not
    // reach any more - born past the stroke's end - is laid with the line the stroke leaves there.
    bool carried = r.sheet.x < 0.0f;
    Drop d;
    d.pos = r.pos;
    d.vel = r.vel;
    d.prevPos = r.pos;
    d.volume = clamp(r.volume, C.drop1.x, C.drop1.y);
    d.age = 0.0f;
    d.flags = kDropAlive | (r.seed & 0xFFFFFF00u) | (i >= cpuCount ? kDropSecondary : 0u) | (r.sheet.x > 0.0f ? kDropSheet : 0u) |
              (carried ? kDropCarried | kDropBank | (SpawnCarrier(r.sheet.x) << kDropArmShift) : 0u);
    d.stretch = 1.0f;
    d.morph = float2(0.0f, 0.0f);
    d.lobe = float4(0.0f, 0.0f, 0.0f, carried ? kFreshBank : 0.0f);
    d.mark = r.mark;
    d.theta = r.theta;
    d.star = r.star;
    d.sheet = carried ? float2(0.0f, 0.0f) : r.sheet;
    g_drops[slot] = d;
}
