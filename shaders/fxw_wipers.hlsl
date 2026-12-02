// entries: ps:PSFxWipers=fxw_wipers_ps cs:CSFxStrokes=fxw_strokes
// The blades of the frame as a map over the pane, for the "reference" water (Config::waterLook = Reference; rules:
// common/fxw_rules.hlsli): where a blade has passed since the frame before (its core), a narrow edge beside its rubber, the
// blade's velocity there, how far a point lies ahead of the rubber's line, and - a second target - what this pass of a worn rubber
// does there (common/fxw_wear.hlsli): the share of the water it removes, the film and the rivulets it leaves. The drops under the
// core are pushed ahead of the rubber (shaders/fxw_sim.hlsl), the trail under it is wiped (shaders/fxw_water.hlsl), both as much
// as the pass removes. The blades are the simulation's own arms - the game's blades followed by shaders/wiper.hlsl, a pantograph's
// included (common/arm_space.hlsli) - so that both waters are wiped by the same blade.
#include "common/sim_shared.hlsli"
#include "common/arm_space.hlsli"
#include "common/random.hlsli"
#include "common/streaks.hlsli"
#include "common/fxw_wear.hlsli"
#include "common/fxw_micro.hlsli"

cbuffer SimCB : register(b0) { SimConstants C; };
cbuffer FxWipersCB : register(b1) {
    float4 g_fpPane;  // x metres per atlas unit, y the frame's time step (s), z the time (s), w the time modulo kFxTracesPeriod (s)
    float4 g_fpBlade; // x the rubber's half width (m), y the edge's width beside it (m), z the share of the rubber's defect sites worn
                      // (BladeCondition::streakWear), w the map's texel (m)
    float4 g_fpWear0; // x the damage (0..1), y the film a pass leaves over a sound blade's (um), z more of it per unit of the edge's
                      // water (um), w the stick-slip's strength (chatter)
    float4 g_fpWear1; // x the rubber set to one side (0..1), y a torn piece (0..1), z the claws' low pressure (0..0.5), w the tip's lift
                      // at speed (m)
    float4 g_fpTip;   // per arm: what was taken off SimConstants::wiperA.z (m) - the whole rubber reaches wiperA.z plus this
    float4 g_fpWear2; // x the tip's miss at rest (m), y this pane's arms' salt (uint bits), z the modes on (bits, kFxWear*), w the LOD the
                      // edge's water is read at (some 15 mm)
    float4 g_fpWear3; // x the wear's share of the smear's film (BladeCondition::smearBeads), y the glass the rain wets (0..1: the residue's
                      // share is laid over it whole - FxSmearLaid), zw 0
};
StructuredBuffer<float4> g_wiperState : register(t0); // the game's blades tracked this frame (shaders/wiper.hlsl)
Texture2D<float4> g_fpWater : register(t1);           // the water map of the frame before: what the rubber meets (z trail, w drops)
StructuredBuffer<float4> g_fpStrokes : register(t2);  // the blades' strokes (CSFxStrokes below)
SamplerState g_fpLinear : register(s0);
RWStructuredBuffer<float4> g_fpStrokesOut : register(u0);

struct FullOut { // shaders/fxw_water.hlsl VSFxFull
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

struct BladesOut {
    float4 map : SV_Target0;     // xy the blade's velocity (atlas units a second, y down), z ahead of the rubber (atlas units), w cover
    float4 quality : SV_Target1; // x the share of the water this pass removes (1: a sound wipe, and wherever no rubber is), y the film it
                                 // lays (/ kFxFilmMostUm), z the rivulet water it lays, w 1: laid this frame (the rubber passed and moves on)
};

float TipCutOf(uint w) { return w == 0u ? g_fpTip.x : (w == 1u ? g_fpTip.y : (w == 2u ? g_fpTip.z : g_fpTip.w)); }

// The blade's turn this frame and whether it is in use (wb.z): the simulation's own arms (wiperB from the CPU) or the tracked game blades.
float ArmTurn(uint w, out float4 wb) {
    wb = C.wiperB[w];
    float step = wb.y - wb.x;
    if (wb.w > 0.5f) {
        float4 sweep = g_wiperState[4 + w];
        step = sweep.z;
        wb.xyz = float3(sweep.x, sweep.y, g_wiperState[w].z * sweep.w);
    }
    return step;
}

// ---- The strokes ------------------------------------------------------------------------------------------------------------------
// Per arm, what the worn rubber's modes need of the strokes (the classic water's CSWipeStrokes does not run with this one): [w] x the
// strokes so far (a reversal of the blade's turn starts the next; common/streaks.hlsli CountStroke), y the direction of the last (+1,
// -1; 0 none yet), z when the stroke began (s modulo kFxTracesPeriod), w the blade's angular speed at the middle of its sweep (rad/s,
// pi/2 times the mean of the stroke before); [4 + w] x the sweep's amplitude (rad, the stroke before's turn), y the turn and z the
// moving time of this stroke so far, w 0. Both kinds of drive (the review's must-fix 7: the simulation's own arms in the bench and
// with measured arms, the game's tracked blades otherwise). Cleared with the water (FxWater::Reset).
[numthreads(4, 1, 1)]
void CSFxStrokes(uint3 id : SV_DispatchThreadID) {
    const uint w = id.x;
    if (w >= 4u) return;
    float4 s = g_fpStrokesOut[w], a = g_fpStrokesOut[4u + w];
    float4 wb;
    float step = ArmTurn(w, wb);
    if (w >= min((uint)C.wiperC.x, 4u) || wb.z < 0.5f) step = 0.0f;
    const float4 was = s;
    s = CountStroke(s, step);
    if (s.x != was.x) {
        // (a new stroke: the one before gives the sweep and the speed)
        if (a.z > 0.05f && a.y > 0.2f) {
            a.x = clamp(a.y, 0.3f, 3.2f);
            s.w = 1.5707963f * a.y / a.z;
        }
        a.y = 0.0f;
        a.z = 0.0f;
        s.z = g_fpPane.w;
    } else if (was.y == 0.0f && s.y != 0.0f) {
        s.z = g_fpPane.w; // (the first stroke of all)
    }
    if (abs(step) >= 1e-4f) {
        a.y += abs(step);
        a.z += g_fpPane.y;
    }
    g_fpStrokesOut[w] = s;
    g_fpStrokesOut[4u + w] = a;
}

// ---- The map ----------------------------------------------------------------------------------------------------------------------

// What a worn rubber's pass does at a point under its rubber or beside it (the quality record): the share of the water it removes there,
// and - on the frame its line passes the point (`laying`: once a pass) - the film and the rivulets it lays. `g` the point (glass space),
// `ahead` how far the point lies before the rubber's line (m; negative: passed). (The way the blade moves there is taken from the arm's
// geometry here, not from the map's velocity: the map's own arithmetic stays as it was - a sound blade's drops are pushed exactly as
// before, C3)
float4 WornPass(uint w, float2 g, float rad, float angHere, float inner, float full, float park, bool laying, float stroke, float4 panto,
                float ahead) {
    const uint modes = asuint(g_fpWear2.z);
    const uint arm = asuint(g_fpWear2.y) + w;
    const uint truck = asuint(C.wiperE.y);
    const float4 st = g_fpStrokes[w], sw = g_fpStrokes[4u + w];
    const uint count = (uint)max(st.x, 0.0f);
    // (this frame's direction; a standing blade's: its last stroke's)
    const uint dir = stroke != 0.0f ? (stroke > 0.0f ? 1u : 0u) : (st.y > 0.0f ? 1u : 0u);
    const float amplitude = sw.x > 0.3f ? sw.x : kFxSweepDefault;
    const float peak = st.w > 0.05f ? st.w : kFxPeakSpeedDefault;
    const float u = FxSweepShare(angHere, park, amplitude);
    // The water the rubber meets: the water map of the frame before read ahead of its strip, where it has not wiped yet (the drops'
    // cover and the trail over some 15 mm). Read at the point itself it was the glass the rubber had just wiped, less on every frame
    // of the pass: one pass made many decisions (the round's review, 6th finding). A standing blade meets no water.
    float wetEdge = 0.0f;
    [branch] if (stroke != 0.0f) {
        // (the blade's way at the point: along its arm's circle - a pantograph's whole blade -, the way its angle turns this frame)
        const float2 rel = g - C.wiperA[w].xy;
        const float2 along = panto.x > 0.0f ? float2(-sin(angHere), cos(angHere)) : float2(-rel.y, rel.x) / max(length(rel), 1e-4f);
        const float2 p = g + along * (stroke * (g_fpBlade.x + kFxMetAhead - ahead));
        const float4 met = g_fpWater.SampleLevel(g_fpLinear, float2(p.x / C.glass.x + 0.5f, 1.0f - p.y / C.glass.y), g_fpWear2.w);
        wetEdge = FxWetEdge(met.w, met.z);
    }
    // R4: the tip lifts off (the wedge, wider over the upper sweep at speed). (The claws' low-pressure stretches: more film - its
    // profile -, the pass whole: the round's review, 3rd finding)
    float removed = (modes & kFxWearTip) != 0u ? FxTipPass(rad, full, FxTipMiss(g_fpWear2.x, g_fpWear1.w, u, full - inner)) : 1.0f;
    // R5: a torn piece wipes nothing
    const float tear = (modes & kFxWearTorn) != 0u ? g_fpWear1.y : 0.0f;
    const float tornAt = FxTornCentre(arm, truck, count, inner, full, tear), tornWidth = FxTornWidth(tear);
    removed *= FxTornPass(rad, tornAt, tornWidth, tear);
    // R3: the hops on near-dry glass, while the blade moves
    const uint bad = FxBadStroke(arm, truck);
    const float duty = (modes & kFxWearChatter) != 0u && stroke != 0.0f ? FxChatterDuty(g_fpWear0.w, wetEdge, dir, bad, g_fpWear1.x) : 0.0f;
    [branch] if (duty > 0.01f) {
        const float seg = clamp(floor((rad - inner) / max((full - inner) / kFxClaws, 1e-3f)), 0.0f, kFxClaws - 1.0f);
        const float jitter = rr_unorm(rr_hash3((uint)seg + 64u, arm, count));
        removed *= 1.0f - FxChatterSkip(u, amplitude, peak, FxChatterFreq(arm, truck), duty, jitter, FxChatterAlong(rad, arm, truck, count));
    }
    // What it lays where its line passed this frame
    float film = 0.0f, rivulets = 0.0f;
    [branch] if (laying) {
        if ((modes & kFxWearSmear) != 0u)
            film = FxSmearLaid(g_fpWear0.y, g_fpWear0.z, wetEdge, g_fpWear3.y, g_fpWear3.x, FxSmearDir(dir, bad, g_fpWear1.x), duty);
        if ((modes & kFxWearRivulets) != 0u) rivulets = FxStreakDeposit(arm, rad, count, dir, g_fpBlade.z, truck, g_fpBlade.w, wetEdge);
        rivulets = max(rivulets, FxTornRivulet(rad, tornAt, tornWidth, tear, wetEdge));
    }
    return float4(removed, saturate(film / kFxFilmMostUm), rivulets, laying ? 1.0f : 0.0f);
}

BladesOut PSFxWipers(FullOut i) {
    // (`precise`: the blades' map - where they pass, how far ahead, how fast - is computed exactly as written, whatever the code around
    // it. Without it fxc fused its products differently once the worn rubber's code beside it changed, and a sound blade - which runs
    // none of that code - pushed its drops a rounding apart: the drops' joining grew that into other pictures, C3 held only in the
    // statistics; the round's review, 2026-11-16)
    // The texel's point in glass space (m: x from the pane's middle, y up from its bottom).
    precise const float2 g = float2((i.uv.x - 0.5f) * C.glass.x, (1.0f - i.uv.y) * C.glass.y);
    precise float cover = 0.0f, ahead = 0.0f; // ahead: how far the point lies before the rubber's line of now (m; negative: passed)
    precise float2 velocity = 0.0f; // m/s, glass space
    float4 quality = float4(1.0f, 0.0f, 0.0f, 0.0f);
    const uint wipers = min((uint)C.wiperC.x, 4u);
    // (Residue 0 and wear 0: a sound blade - nothing of the worn modes runs)
    const bool worn = g_fpBlade.z > 0.0f || g_fpWear0.x > 0.0f || g_fpWear0.y > 0.0f || g_fpWear2.x > 0.0f || g_fpWear1.w > 0.0f;
    for (uint w = 0u; w < wipers; ++w) {
        float4 wa = C.wiperA[w];
        float4 wb;
        const float step = ArmTurn(w, wb); // the blade's turn in this frame
        if (wb.z < 0.5f) continue;
        const float offset = C.wiperD[w].x;
        const float4 panto = C.wiperP[w];
        // (the whole rubber: the tip a worn arm lifts is this pass's own wedge, soft-edged - the CPU cut it off the reach)
        precise const float full = wa.z + TipCutOf(w);
        precise float rad, angHere;
        if (!ArmPolar(g, wa.xy, offset, panto, rad, angHere)) continue;
        precise const float before = ArmPastBlade(g, wa.xy, offset, panto, wb.x);
        precise const float now = ArmPastBlade(g, wa.xy, offset, panto, wb.y);
        if (abs(before) > 1.5707963f || abs(now) > 1.5707963f) continue; // the far side of the pivot
        const float stroke = sign(step);
        const bool onBlade = rad >= wa.w && rad <= full;
        precise const float across = abs(now) * ArmSpeedRadius(panto, rad); // m from the rubber's line of now
        const bool swept = onBlade && stroke != 0.0f && before * stroke >= 0.0f && now * stroke <= 0.0f;
        const bool onRubber = onBlade && across <= g_fpBlade.x;
        const bool nearRubber = rad >= wa.w - g_fpBlade.y && rad <= full + g_fpBlade.y && across <= g_fpBlade.x + g_fpBlade.y;
        const float c = (swept || onRubber) ? 1.0f : (nearRubber ? 0.33f : 0.0f); // core, edge, none
        if (c > cover) {
            cover = c;
            ahead = now * stroke > 0.0f ? across : -across;
            velocity = ArmBladeVelocity(wa.xy, offset, panto, wb.y, clamp(rad, wa.w, full), step / max(g_fpPane.y, 1e-4f));
            quality = float4(1.0f, 0.0f, 0.0f, 0.0f);
            // (beside the rubber too: its edge wipes no more than the rubber does - in the tip's wedge, a torn piece's band and a hop the
            // trail stays there as well; the round's review, 7th finding. Laid only where the line passed this frame)
            [branch] if (worn)
                quality = WornPass(w, g, rad, angHere, wa.w, full, C.wiperD[w].z, swept, stroke, panto, ahead);
            // (w: the pass itself, on the frame the rubber's line passes the point - a sound blade's too -, fading out over the rubber's
            // last 2 cm: the micro map's droplets take it once a pass, as the classic's did (common/fxw_micro.hlsli FxMicroWipeEnds; the
            // worn traces count any w as laid: FxTracesGather))
            quality.w = swept ? max(FxMicroWipeEnds(rad, wa.w, full), 1.0f / 255.0f) : 0.0f;
        }
    }
    // (the atlas: units of g_fpPane.x metres, y down the glass. A float map: packed into 8 bits with a range of 2 units a second,
    // a fast stroke's tip - 2.5 units a second and more - was clipped, its drops were moved less than the blade moved and fell
    // behind it: "em velocidades mais altas acaba deixando algumas gotas para trás", the user, 2026-11-16)
    BladesOut o;
    precise const float4 map = float4(float2(velocity.x, -velocity.y) / g_fpPane.x, ahead / g_fpPane.x, cover);
    o.map = map;
    o.quality = quality;
    return o;
}
