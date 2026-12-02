// entries: cs:CSWiperTexels=wiper_texels cs:CSWiperAngles=wiper_angles cs:CSGameBlades=game_blades
// The game's own wiper blades, followed on the windshield from the contact map the composite records: what lies just
// outside the glass at each point of it. Contact that stays (the glass frame, a blade parked for a while) is learnt and
// ignored; the moving blades are found around each arm's pivot as the peak of an angular histogram, every frame, so the
// water is wiped where the real blade passes, without a read-back delay. The arms themselves (pivots, reach) are
// measured on the CPU from the moving contact (src/simulation/wiper_tracking.cpp). In the game's rain its own blades are
// read instead (CSGameBlades): exact, and seen even when the windshield is not.
#include "common/sim_shared.hlsli"
#include "common/arm_space.hlsli"

cbuffer WiperCB : register(b0) { WiperTrackConstants W; };

Buffer<float4> g_gameConstants : register(t0);     // the game's drop-draw constants copied this frame (CSGameBlades)
RWTexture2D<uint> g_contact : register(u0);        // bit0 glass seen, bit1 contact, bits 3-4 a thing in front of the glass: this
                                                   // frame's, cleared here; bits 5-7 the cabin's things, kept (CSWiperTexels)
RWTexture2D<float> g_static : register(u1);        // how often each texel shows contact (slow average)
RWByteAddressBuffer g_hist : register(u2);         // per arm, kBins angular bins of moving texels, then the texels seen
RWStructuredBuffer<float4> g_state : register(u3); // [8]: x moving blade texels, y those the arms explain, z the arms fed
                                                   // by the game's blades (bit per arm; bit 4 + arm: going on without a
                                                   // reading) (this frame);
                                                   // per arm: previous angle, angle (rad), tracked (1/0), glass texels seen
                                                   // in its reach (none: the blade cannot be seen, not that it stands still);
                                                   // then per arm (4 + arm) the sweep the simulation runs this frame: from,
                                                   // to (rad), one frame's turn (rad), valid (1/0); then per arm (9 + arm)
                                                   // the game's blade: angle, fed (1/0), where its sweep ended (rad), how
                                                   // far ahead along the stroke the blade seen in the depth is (rad; 9 none)
                                                   // then per arm (13 + arm) its turn rate at the last reading (rad/s),
                                                   // the frames since that reading, this frame's turn (rad) and whether
                                                   // the water is drawn next frame (W.drawn.z);
                                                   // then per arm (17 + arm) the lead's error: x how far this frame's blade
                                                   // lies from where the sweep of the frame before ended for it (rad), y 1:
                                                   // that sweep led and this one goes on from it
RWTexture2D<uint> g_moving : register(u4);         // this frame's texel state, read back: bit0 moving, bit1 contact, bit2 glass seen;
                                                   // bit3 a thing of the cabin stands in front of the glass, bit4 none does

static const uint kBins = 256;
static const uint kSlots = kBins + 1; // bins, then the seen count
// After the 4 arms' slots: this frame's moving blade texels (outside every arm's lever) and those the measured arms
// explain (within an arm's reach and stroke) - how much of the real blades the measured layout covers.
static const uint kCoverMoving = 4u * kSlots, kCoverExplained = 4u * kSlots + 1u;
static const float kPiW = 3.14159265f;

float WrapAngle(float a) { return a - 2.0f * kPiW * floor((a + kPiW) / (2.0f * kPiW)); } // [-pi, pi)

// The blade angle that puts arm a's blade at rel (from its pivot, r = |rel|): the blade lies beside the arm's line.
float BladeAngleAt(float2 rel, float r, uint a) { return WrapAngle(atan2(rel.y, rel.x) - asin(W.armD[a].x / r)); }

// Whether a blade angle lies within arm a's measured stroke (armD.z..armD.w, which may run across +-pi) plus a margin.
bool InStroke(float angle, uint a, float margin) {
    float mid = 0.5f * (W.armD[a].z + W.armD[a].w), half = 0.5f * (W.armD[a].w - W.armD[a].z);
    return abs(WrapAngle(angle - mid)) <= half + margin;
}

// Where the wall goes for a game blade at `angle` turning by `turn` (rate rad/s) this frame, the sweep having ended at
// `from`: where the blade is drawn when this water is - a frame's turn further on when that is next frame (W.drawn.z), and
// W.drawn.x along the stroke from the game's blade (the blade drawn lags it), fading out as the blade slows toward a
// reversal, where both stand still. Never back against the blade's turn: right after a reversal the faded offset would
// grow faster than the blade turns, and the wall would sweep on past the reversal.
float SweepEnd(float angle, float turn, float rate, float from) {
    float end = angle + W.drawn.z * turn + W.drawn.x * clamp(rate / max(W.drawn.y, 1e-3f), -1.0f, 1.0f);
    return (end - from) * turn < 0.0f ? from : end;
}

// A blade angle of arm a past its stroke (armD.z..armD.w: for arms fitted to the game's blades, the angles those reached),
// pulled back onto it on the angle's own branch (the stroke may run across +-pi). The sweep led a frame's turn on, and
// went on at the last rate through frames without a reading - through the reversal too: measured (s94, slow wipers) 2.4
// to 5 deg past the game's blade at the far end of the stroke and 7 to 10 at the park end, on the FH16 and the DAF 2021
// alike. The wall left its ridge of water that far past the blade where it stopped: about 4 cm off the FH16's blade by the
// pillar (the user's report, 2026-11-04).
// The stroke comes in as values (ArmStroke): indexed by the arm in the constant buffer, fxc 10.0.26100 compiled these
// reads in CSGameBlades with another register for the index - an angle's bits, once even before it set the register -
// and the read past the buffer's end gave 0 (s97-s99: the stroke started at 0 for every arm while the host sent -0.45
// and -1.82 deg). Read once per thread here, it re-read the buffer at each use all the same.
static const float kStrokeEndMargin = 0.005f; // rad (0.3 deg): the samples' extremes may miss the very end by that much
// Arm a's stroke without indexing the constant buffer by a register: one of four literal reads, chosen.
float2 ArmStroke(uint a) { return a == 0u ? W.armD[0].zw : (a == 1u ? W.armD[1].zw : (a == 2u ? W.armD[2].zw : W.armD[3].zw)); }
float OnStroke(float angle, float2 stroke) {
    if (stroke.y <= stroke.x + 0.1f) return angle; // no stroke known
    float mid = 0.5f * (stroke.x + stroke.y), half = 0.5f * (stroke.y - stroke.x) + kStrokeEndMargin;
    float d = WrapAngle(angle - mid);
    return angle + clamp(d, -half, half) - d;
}

// The blade drawn over the stroke (WiperTrackConstants::drawnMap, sim::DrawnBladeMap): what the wall adds to a game blade at `angle`,
// fixed in space - on the Volvo FH16 the ridge by the pillar lay ~75 px past the drawn blade while the bow wave hugged it mid-stroke
// (2026-11-13, sessions wb01-wb03). Read with literal indices only, as ArmStroke (fxc 10.0.26100 and register-indexed reads of this
// buffer), the bin then picked from a local array.
static const uint kDrawnBins = 16;
float PickArm(float4 v, uint a) { return a == 0u ? v.x : (a == 1u ? v.y : (a == 2u ? v.z : v.w)); }
float DrawnSpatial(uint a, float angle) {
    float lo = PickArm(W.drawnLo, a), hi = PickArm(W.drawnHi, a);
    if (PickArm(W.drawnUse, a) < 0.5f || hi <= lo + 0.1f) return 0.0f;
    float4 r0 = a == 0u ? W.drawnMap[0] : (a == 1u ? W.drawnMap[4] : (a == 2u ? W.drawnMap[8] : W.drawnMap[12]));
    float4 r1 = a == 0u ? W.drawnMap[1] : (a == 1u ? W.drawnMap[5] : (a == 2u ? W.drawnMap[9] : W.drawnMap[13]));
    float4 r2 = a == 0u ? W.drawnMap[2] : (a == 1u ? W.drawnMap[6] : (a == 2u ? W.drawnMap[10] : W.drawnMap[14]));
    float4 r3 = a == 0u ? W.drawnMap[3] : (a == 1u ? W.drawnMap[7] : (a == 2u ? W.drawnMap[11] : W.drawnMap[15]));
    float bins[kDrawnBins] = {r0.x, r0.y, r0.z, r0.w, r1.x, r1.y, r1.z, r1.w, r2.x, r2.y, r2.z, r2.w, r3.x, r3.y, r3.z, r3.w};
    float mid = 0.5f * (lo + hi);
    float t = clamp((mid + WrapAngle(angle - mid) - lo) / (hi - lo) * (float)kDrawnBins - 0.5f, 0.0f, (float)kDrawnBins - 1.0f);
    uint k0 = (uint)t, k1 = min(k0 + 1u, kDrawnBins - 1u);
    return lerp(bins[k0], bins[k1], t - (float)k0);
}
// A blade angle of the game's (on its stroke) as the wall's: where the blade is drawn.
float OnDrawn(uint a, float angle) { return angle + DrawnSpatial(a, angle); }
// SweepEnd for arm a with its table known: the lag along the stroke its own, the end clamped to the stroke (OnStroke) as the game's
// blade and then moved onto the drawn blade.
float SweepEndDrawn(uint a, float angle, float turn, float rate, float from, float2 stroke) {
    bool use = PickArm(W.drawnUse, a) > 0.5f;
    float along = use ? PickArm(W.drawnAlong, a) : W.drawn.x;
    float end = OnDrawn(a, OnStroke(angle + W.drawn.z * turn + along * clamp(rate / max(W.drawn.y, 1e-3f), -1.0f, 1.0f), stroke));
    return (end - from) * turn < 0.0f ? from : end;
}

// ------------------------------------------------------------------ CSWiperTexels: one thread per texel of the map
[numthreads(8, 8, 1)]
void CSWiperTexels(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)W.map.x || id.y >= (uint)W.map.y) return;
    uint bits = g_contact[id.xy];
    float s = g_static[id.xy];
    bool seen = (bits & 1u) != 0u, contact = (bits & 2u) != 0u;
    // The cabin's things standing in front of the glass (shaders/composite.hlsl CabinThingAt: the condensation's veil over a wiper
    // must not fall on them). The windshield's pass tells where something stands with no game glass in front of it - bit 8 away from
    // every wiper's line, bit 16 by one. Away from the wipers it is a thing of the cabin at once (a wiper is where the engine says);
    // by a wiper's line nothing is learnt, so a blade never passes for one. A texel is clear again once its glass has been seen
    // three frames running with nothing in front (kept in the map's own upper bits: 32 the thing, 64 and 128 that count) - one
    // frame alone would drop a thin rod whose pixels the pass's every-second-pixel record misses now and then as the head moves.
    bool frontFar = (bits & 8u) != 0u, frontNear = (bits & 16u) != 0u, thing = (bits & 32u) != 0u;
    uint clearRun = (bits >> 6) & 3u;
    if (frontFar) {
        thing = true;
        clearRun = 0u;
    } else if (seen && !frontNear) {
        clearRun = min(clearRun + 1u, 3u);
        if (clearRun == 3u) thing = false;
    }
    g_contact[id.xy] = (thing ? 32u : 0u) | (clearRun << 6);
    // A blade passes a point for a moment each stroke; the glass frame or a parked blade is there all the time.
    // A texel never seen since the map was cleared (< 0) is set by its first sight: contact there counts as still (0.6, a
    // blade passing then falls below 0.35 within 3 s). Started at 0, every contact first seen - an outside sun visor, a
    // kerb mirror, the frame at a new angle of the head - read as a passing blade for 3.5 s, and the composite squeezed
    // the water and the mist away over it (the user, 2026-11-04).
    bool unseen = s < 0.0f;
    bool moving = seen && contact && !unseen && s < 0.35f;
    if (seen) g_static[id.xy] = unseen ? (contact ? 0.6f : 0.0f) : lerp(s, contact ? 1.0f : 0.0f, W.map.z);
    g_moving[id.xy] = (moving ? 1u : 0u) | (contact ? 2u : 0u) | (seen ? 4u : 0u) | (thing ? 8u : 0u) | (!thing && clearRun == 3u ? 16u : 0u);
    if (!seen) return;
    float2 uv = (float2(id.xy) + 0.5f) / W.map.xy;
    float2 p = float2((uv.x - 0.5f) * W.glass.x, (1.0f - uv.y) * W.glass.y); // glass space, as GlassToTex in the composite
    uint arms = (uint)W.glass.z;
    if (moving) {
        bool lever = false, explained = false;
        [loop] for (uint a = 0; a < arms; ++a) {
            // (in the arm's space: a pantograph's blade keeps its direction - common/arm_space.hlsli)
            float r, ang;
            bool reaches = ArmPolar(p, W.arm[a].xy, W.armD[a].x, W.armP[a], r, ang);
            // the arm's own lever, between the pivot and the blade (a pantograph's arms: inside the circle its blade's middle runs on)
            lever = lever || (W.armP[a].x > 0.0f ? length(p - W.arm[a].xy) < W.armP[a].x - 0.03f && (!reaches || r < W.arm[a].w)
                                                 : length(p - W.arm[a].xy) < W.arm[a].w - 0.03f);
            bool knownStroke = W.armD[a].w > W.armD[a].z + 0.1f;
            explained = explained || (reaches && r >= W.arm[a].w - 0.03f && r <= W.arm[a].z + 0.03f &&
                                      (!knownStroke || InStroke(WrapAngle(ang), a, 0.25f)));
        }
        if (!lever) {
            g_hist.InterlockedAdd(kCoverMoving * 4u, 1u);
            if (explained) g_hist.InterlockedAdd(kCoverExplained * 4u, 1u);
        }
    }
    [loop] for (uint a = 0; a < arms; ++a) {
        float r, ang;
        if (!ArmPolar(p, W.arm[a].xy, W.armD[a].x, W.armP[a], r, ang) || r < W.arm[a].w || r > W.arm[a].z * 1.05f) continue;
        g_hist.InterlockedAdd((a * kSlots + kBins) * 4u, 1u);
        // An arm fed by the game's blades (last frame): only the blade's outer part, where its arm is not - the arm's metal lies on
        // the arm's line, the blade beside it (0.155 m on the Volvo FH16), and its texels, read as the blade, put the peak up to 12 deg
        // off the blade drawn (2026-11-13, sessions wb01-wb02: the right blade "+12 deg" while it lay within 2-3 of the wall in the
        // picture). The peak is then the blade alone (sim::DrawnBladeMap); the game gives the angle, the tracker only checks it.
        bool gameArm = (((uint)g_state[8].z >> a) & 1u) != 0u;
        if (!moving || (gameArm && r < lerp(W.arm[a].w, W.arm[a].z, 0.45f))) continue;
        uint bin = min((uint)((WrapAngle(ang) + kPiW) / (2.0f * kPiW) * kBins), kBins - 1u);
        g_hist.InterlockedAdd((a * kSlots + bin) * 4u, 1u);
    }
}

uint Hist(uint arm, int bin) { return g_hist.Load((arm * kSlots + ((uint)(bin + (int)kBins) & (kBins - 1u))) * 4u); } // kBins: a power of two

groupshared float4 gTracked[4];

// ------------------------------------------------------------------ CSWiperAngles: one thread per arm
// A blade followed last frame is looked for near its last angle only (a real blade moves at most maxStep in a frame):
// the band of a neighbouring arm, in this arm's reach too, cannot capture it. A blade lost for a frame (hidden, or
// too few texels) moves like its partner, the nearest arm of the same linkage: wipers on one motor turn together.
// Without a partner to follow, its last angle is kept for a moment (state z = kMissing, x = seconds since): found
// again near it, the blade's first stroke runs from there - the water it crossed meanwhile is pushed, not passed.
static const float kMissing = 0.25f;     // below 0.5: no blade this frame for the simulation
static const float kMissingFor = 0.4f;   // s
static const float kMaxBladeSpeed = 10.0f; // rad/s: faster than any real blade
// The peak of the histogram wanders by a bin or two from frame to frame (the blade's band is a few bins wide). At a high
// frame rate a frame's real turn is about as small as that, so the window a blade may move in also allows for it -
// without it a frame's sweep was dropped whenever turn plus noise passed the speed limit, and the drops it should have
// pushed stayed behind the blade.
static const float kAngleNoise = 0.1f;   // rad, about four bins
static const float kStrokeMargin = 0.25f; // rad beyond the measured stroke still accepted (the park angle may lie below
                                          // the glass, outside what was measured)
[numthreads(4, 1, 1)]
void CSWiperAngles(uint3 id : SV_DispatchThreadID) {
    uint a = id.x;
    uint arms = (uint)W.glass.z;
    float4 result = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 old = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 oldSweep = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float dt = max(W.glass.w, 1e-3f);
    float maxStep = min(0.5f, kMaxBladeSpeed * dt);
    if (a < arms) {
        old = g_state[a];
        oldSweep = g_state[4 + a];
        bool following = old.z > 0.5f;                     // tracked (or borrowed) last frame
        bool missing = old.z > 0.1f && old.z < 0.5f;       // lost a moment ago, its last angle kept
        float window = following ? maxStep + kAngleNoise : min(kMaxBladeSpeed * (old.x + dt) + kAngleNoise, 1.5f); // how far it can be from there
        // The stroke the arm was measured through, with a margin: a blade is never looked for, nor followed, outside it.
        bool knownStroke = W.armD[a].w > W.armD[a].z + 0.1f;
        float strokeLo = W.armD[a].z - kStrokeMargin, strokeHi = W.armD[a].w + kStrokeMargin;
        float binWidth0 = 2.0f * kPiW / kBins;
        int from = knownStroke ? (int)floor((strokeLo + kPiW) / binWidth0) : 0;
        int count = knownStroke ? (int)ceil((strokeHi - strokeLo) / binWidth0) + 1 : (int)kBins;
        if (following || missing) {
            float binWidth = 2.0f * kPiW / kBins;
            int reach = (int)ceil(window / binWidth) + 2;
            from = (int)floor((old.y + kPiW) / binWidth) - reach;
            count = 2 * reach + 1;
        }
        // The blade's band spans a few bins: the peak of three neighbouring bins, refined by a parabola through them.
        int best = from;
        uint bestCount = 0u;
        [loop] for (int k = 0; k < count; ++k) {
            int b = from + k;
            uint c = Hist(a, b - 1) + Hist(a, b) + Hist(a, b + 1);
            if (c > bestCount) {
                bestCount = c;
                best = b;
            }
        }
        float h0 = (float)Hist(a, best - 1), h1 = (float)Hist(a, best), h2 = (float)Hist(a, best + 1);
        float den = h0 - 2.0f * h1 + h2;
        float offset = abs(den) > 1e-3f ? clamp(0.5f * (h0 - h2) / den, -0.5f, 0.5f) : 0.0f;
        float angle = ((best + 0.5f + offset) / kBins) * 2.0f * kPiW - kPiW;
        angle -= 2.0f * kPiW * floor((angle + kPiW) / (2.0f * kPiW)); // [-pi, pi)
        bool tracked = (float)bestCount >= W.map.w;
        // The stroke since the last angle known: none for a step no real blade makes, nor after a longer loss.
        // (Taken the short way round from here: a stroke may run across +-pi.)
        float back = WrapAngle(old.y - angle);
        float prev = (following || missing) && abs(back) < window ? angle + back : angle;
        float seenTexels = (float)g_hist.Load((a * kSlots + kBins) * 4u);
        float lostFor = (missing ? old.x : 0.0f) + dt;
        if (tracked) result = float4(prev, angle, 1.0f, seenTexels);
        else if ((following || missing) && lostFor < kMissingFor) result = float4(lostFor, old.y, kMissing, seenTexels);
        else result = float4(old.y, old.y, 0.0f, seenTexels);
        [loop] for (uint s = 0; s < kSlots; ++s) g_hist.Store((a * kSlots + s) * 4u, 0u);
    }
    gTracked[a] = result;
    GroupMemoryBarrierWithGroupSync();
    if (a >= arms) return;
    int partner = (int)W.armD[a].y;
    if (result.z < 0.5f && old.z > 0.5f && partner >= 0 && partner < (int)arms && gTracked[partner].z > 0.9f) {
        // Followed until last frame and lost now: turn it as its partner turned (marked 0.75: borrowed, not seen).
        float4 p = gTracked[partner];
        result = float4(old.y, old.y + (p.y - p.x), 0.75f, result.w);
    }
    // Outside its measured stroke the blade is not where the arm can put it (a borrowed turn that drifted, a neighbour's
    // blade picked up): lost, and looked for over the whole stroke next frame.
    if (result.z > 0.5f && W.armD[a].w > W.armD[a].z + 0.1f && !InStroke(result.y, a, kStrokeMargin))
        result = float4(old.y, old.y, 0.0f, result.w);
    g_state[a] = result;
    // The sweep the simulation runs (shaders/sim.hlsl, fields.hlsl): the water is drawn next frame, when the blade is drawn
    // one frame's turn further, so the sweep leads by that turn; it starts where last frame's sweep ended, so a strip is
    // neither skipped nor swept twice. A stroke gathered over several frames (a blade found again) is swept whole but
    // leads by one frame's turn only, smoothed a little against the angle's frame-to-frame noise.
    float4 sweep = float4(result.y, result.y, 0.0f, 0.0f);
    if (result.z > 0.5f) {
        float dt = max(W.glass.w, 1e-3f);
        float maxTurn = min(0.5f, kMaxBladeSpeed * dt);
        float turn = clamp(result.y - result.x, -maxTurn, maxTurn);
        if (oldSweep.w > 0.5f) turn = lerp(oldSweep.z, turn, 0.6f);
        float sinceEnd = WrapAngle(oldSweep.y - result.y);
        bool continues = oldSweep.w > 0.5f && abs(sinceEnd) < maxTurn + kAngleNoise;
        // The blade measured is a frame before the one this water is drawn in, wherever it is composited: before the HUD
        // the water shows next frame; at Present the contact map read here was recorded at the previous Present.
        sweep = float4(continues ? result.y + sinceEnd : result.x, result.y + turn, turn, 1.0f);
    }
    g_state[4 + a] = sweep;
    if (a == 0) {
        g_state[8] = float4((float)g_hist.Load(kCoverMoving * 4u), (float)g_hist.Load(kCoverExplained * 4u), 0.0f, 0.0f);
        g_hist.Store(kCoverMoving * 4u, 0u);
        g_hist.Store(kCoverExplained * 4u, 0u);
    }
}

// ------------------------------------------------------------------ CSGameBlades: one thread per arm
// The game's own blades, as its windshield rain wipes with them, when the constants of its drop draws were copied this
// frame (run after CSWiperAngles, over the tracker's result). The arms were fitted to these blades (lane k is arm k,
// src/simulation/game_blades.h). Each lane is a blade segment on the game's flat pane - bottom end (c31, c32), vector to
// the top (c33, c34), pane metres - and the arm's angle is the one that puts its blade's line through the segment's
// middle. A lane the game leaves out (its blade did not move this frame: parked, or between strokes) keeps the blade
// where its sweep ended. The sweep leads by one frame's turn, as the tracker's does: the water is drawn next frame, when
// the blade is drawn that much further on.
// The game leaves its drop draws out now and then (measured: 35 % of the frames for 10 s, DAF 2021 at 4K, fast wipers).
// Without a reading the blade goes on as it went for up to kCoastFrames, and when a reading comes back the sweep goes
// on from where the last one ended, over whatever was skipped. Started over at the blade's new angle, the sweep had left
// the bow wave it carried as a line of drops in the blade's shape in the middle of the stroke.
static const uint kGameRegs = 64;       // registers copied per draw
static const uint kGameSlots = 10;      // draws copied a frame (RainSystem::Impl::kGameSlots)
static const float kCoastFrames = 6.0f; // frames a blade goes on without a reading
// A frame's turn is bounded by the frame's time - but the game moves its blades by the time of the frame BEFORE. After a long
// frame (a load, a hitch) the blade comes up to a tenth of a second's turn further in a frame of ordinary length: 0.17 to 0.31 rad
// in a frame of 6 ms on eleven trucks (session 164a, the frame after a stall; the game steps 0.1 s at most). Taken for a jump,
// the sweep started over at the blade - or at park, within 0.6 rad of it, and then ran against a blade on its way back - so the
// arc the blade had crossed stayed unwiped and the water it carried was left where the last sweep had ended: a line of drops in
// the blade's shape (the user: "a palheta simplesmente deixa gotas de chuva para trás"). At 60 frames a second a frame's
// bound still held such a turn; from about 100 up it did not. Up to kHitchTurn the sweep goes on from where it ended.
static const float kHitchTurn = 0.7f; // rad
static const float kStartRate = 2.0f; // rad/s: a blade leaving rest, at most (the slow stalk's blades run 1.5-3.3)
groupshared uint gFed;

[numthreads(4, 1, 1)]
void CSGameBlades(uint3 id : SV_DispatchThreadID) {
    uint a = id.x;
    if (a == 0) gFed = 0u;
    GroupMemoryBarrierWithGroupSync();
    uint arms = (uint)W.glass.z;
    uint copied = (uint)W.game.x;
    // The windshield's slot: copied this frame, holding the windshield pane's half size (the others are side windows').
    int base = -1;
    bool split = W.gameSplit.x > 0.5f; // a windshield in two halves: arm 0 on the left one, arm 1 on the right, one blade each
    if (!split) {
        [unroll] for (uint s = 0; s < kGameSlots; ++s) {
            float2 halfSize = g_gameConstants[s * kGameRegs + 22].xy;
            if (base < 0 && (copied & (1u << s)) != 0u && all(abs(halfSize - W.game.zw) < 0.005f)) base = (int)(s * kGameRegs);
        }
    } else if (a < 2u) {
        // The halves may have one size: with both drawn, the left one lies left in the view; one alone is the half whose
        // place in this frame's view it lies nearer to (until the right half is placed: the left one, when it lies near it).
        // The first two slots that hold a half's size.
        bool rightKnown = W.gameSplit.y > 0.5f;
        int s0 = -1, s1 = -1;
        [unroll] for (uint s = 0; s < kGameSlots; ++s) {
            float2 h = g_gameConstants[s * kGameRegs + 22].xy;
            bool m = (copied & (1u << s)) != 0u && (all(abs(h - W.game.zw) < 0.005f) || (rightKnown && all(abs(h - W.gameHalfB.xy) < 0.005f)));
            if (m && s0 < 0) s0 = (int)(s * kGameRegs);
            else if (m && s1 < 0) s1 = (int)(s * kGameRegs);
        }
        int left = -1, right = -1;
        if (s0 >= 0 && s1 >= 0) {
            bool zeroLeft = g_gameConstants[s0].w <= g_gameConstants[s1].w;
            left = zeroLeft ? s0 : s1;
            right = zeroLeft ? s1 : s0;
        } else if (s0 >= 0 && W.gameSplit.z > 0.5f) {
            float3 o = float3(g_gameConstants[s0].w, g_gameConstants[s0 + 1].w, g_gameConstants[s0 + 2].w);
            float3 dA = o - W.gameViewA.xyz, dB = o - W.gameViewB.xyz;
            bool isLeft = rightKnown ? dot(dA, dA) <= dot(dB, dB) : dot(dA, dA) < 0.09f;
            if (isLeft) left = s0;
            else if (rightKnown) right = s0;
        }
        base = a == 0u ? left : (rightKnown ? right : -1);
    }
    bool second = split && a == 1u; // this arm's blade is the right half's
    uint lane = split ? 0u : a;
    // The engine's own blades (W.engine.x): this arm's blade comes as its middle in glass space, exact and in every frame - the
    // blade of the picture just rendered, with its own offset beside the arm's line this frame (W.armD.x). The same sweep as
    // below runs on it: it leads by the blade's last step when the water is drawn next frame (W.drawn.z), with no lag onto
    // the blade drawn (W.drawn.x 0: that made up for the lane's 15 mm and its frame), on no stroke (a blade read is where it
    // is), and a blade that stands is read standing instead of being left out. The arm's table of the blade drawn is in use
    // here too (W.drawnUse, the host's DrawnTableOnEngine): the blade seen stands beside the engine's line, fixed in space.
    bool engine = W.engine.x > 0.5f;
    float4 engineBlade = a == 0u ? W.engineBlade[0] : (a == 1u ? W.engineBlade[1] : (a == 2u ? W.engineBlade[2] : W.engineBlade[3]));
    if (a < arms) {
        float2 strokeFit = ArmStroke(a);                       // the stroke the arm was fitted through (the first sweep's far end)
        float2 stroke = engine ? float2(0.0f, 0.0f) : strokeFit; // (OnStroke)
        float4 game = g_state[9 + a];    // angle, fed (1/0), where its sweep ended, the seen-vs-game check
        float4 motion = g_state[13 + a]; // x turn rate (rad/s) at the last reading, y frames since that reading
        float4 old = g_state[a];
        float dt = max(W.glass.w, 1e-3f);
        float maxTurn = min(0.5f, kMaxBladeSpeed * dt);
        bool recent = W.game.y > 0.5f && game.y > 0.5f; // fed last frame (read or going on)
        float2 start = float2(0.0f, 0.0f), dir = float2(0.0f, 0.0f);
        if (base >= 0) {
            float4 c31 = g_gameConstants[base + 31], c32 = g_gameConstants[base + 32];
            float4 c33 = g_gameConstants[base + 33], c34 = g_gameConstants[base + 34];
            start = float2(c31[lane], c32[lane]);
            dir = float2(c33[lane], c34[lane]);
        }
        uint fed = 0u; // 1 read (or standing), 2 going on without a reading
        if (engine ? engineBlade.z > 0.5f : (base >= 0 && dot(dir, dir) > 0.0025f)) {
            float2 mid = start + 0.5f * dir;
            float4 mapU = second ? W.gameMapU2 : W.gameMapU, mapV = second ? W.gameMapV2 : W.gameMapV;
            float2 g = engine ? engineBlade.xy : float2(dot(mapU.xy, mid) + mapU.z, dot(mapV.xy, mid) + mapV.z);
            float2 rel = g - W.arm[a].xy;
            float angle = BladeAngleAt(rel, max(length(rel), abs(W.armD[a].x) + 1e-4f), a);
            // The arms were fitted anew since the last reading (W.drawn.w = 2, that one frame): the angles kept from it are numbers
            // of the arms before - another pivot puts the same blade at another angle. Read against this frame's angle they made
            // the blade turn back for a frame, in the middle of a stroke: the sweep ran backward over the water it carried, which
            // then stayed behind it (session 163e: +0.009 rad against a turn of -0.018 a frame; lines of drops in the blade's shape
            // in the wiped glass). They are carried over by the difference between this angle and the one the blade was due at.
            if (W.drawn.w > 1.5f && recent) {
                float frames = motion.y + 1.0f;
                float shift = WrapAngle(angle - (game.x + clamp(motion.x * dt * frames, -frames * maxTurn, frames * maxTurn)));
                if (abs(shift) < 0.2f) {
                    game.x += shift;
                    game.z += shift;
                }
            }
            // Last frame's sweep goes on from where it ended (taken the short way round from this angle, so a stroke
            // across +-pi stays one short sweep), unless the blade cannot have got here since: a jump.
            float sinceEnd = abs(WrapAngle(game.z - angle));
            float frameReach = (motion.y + 1.0f) * maxTurn + kAngleNoise;
            bool continues = recent && sinceEnd < max(frameReach, kHitchTurn + kAngleNoise);
            // (further than this frame's time allows: the frame before was a long one - kHitchTurn. The turn over this frame's time
            // is no speed then: the rate stays the last one read.)
            bool hitch = continues && sinceEnd >= frameReach;
            float prev = continues ? game.x : angle;
            float rate = !continues ? 0.0f : ((motion.y > 0.5f || hitch) ? motion.x : WrapAngle(angle - prev) / dt);
            // The first reading after the blade stood (parked, or between strokes): the game steps it 3-4 deg in that one frame - read as
            // 6.6-7.8 rad/s, 1.6 the frames after (Volvo FH16, sessions wb02 and wb06). Taken as its speed, the frame's lead ran the
            // sweep 4 deg further on still, and the bow wave was flung up the glass by that speed as the blade left park ("quando a
            // palheta vai sair as gotinhas dão um pulinho pra cima", the user, 2026-11-13). The sweep still covers the step; the rate
            // that leads it and that the simulation drives the bow wave with is a blade's at most.
            if (continues && abs(motion.x) < 1e-6f && motion.y < 0.5f) rate = clamp(rate, -kStartRate, kStartRate);
            // The engine's blade turned back between the last frame and this one. The game turns its blades at full speed, so the
            // step read across the turn - out to the end and back - is anything from nothing to a whole step, and no speed: taken
            // for one, the lead of the next frame fell short of the blade by up to a step (1.2 deg at 116 frames a second, 3.3 at
            // 60: the blade drawn that far into water not yet wiped, for one frame at each end of every stroke - session e302: 6
            // to 16 such frames in 12 s on each of four vehicles). The blade goes back as fast as it came.
            bool turnedBack = engine && continues && !hitch && motion.y < 0.5f && abs(motion.x) > 0.3f && rate * motion.x < 0.0f && abs(rate) * dt > 2e-4f;
            if (turnedBack) rate = -motion.x;
            float turn = clamp(rate * dt, -maxTurn, maxTurn);
            // The first reading of a blade that stood at park: it has left park since the frame before (a degree or two at
            // 100 frames a second, 16 at 10 - session 142c), and its sweep starts there: begun at the blade's own angle, that
            // first sector by the park position kept its water for the whole first stroke.
            float fromPark = W.park[a];
            // Also the first reading with arms fitted in the middle of the blades' first stroke (W.drawn.w, that one frame): no arm
            // wiped while they were being fitted. The fitted stroke is the arc the blade has crossed: still going
            // out, it stands at that arc's far end and the sweep starts at park; already turned back (more than 0.1 rad inside the
            // far end), the sweep starts at the far end, and the blade wipes the rest on its way to park.
            bool catchUp = !continues && W.drawn.w > 0.5f && W.drawn.w < 1.5f;
            float farEnd = abs(WrapAngle(strokeFit.x - fromPark)) > abs(WrapAngle(strokeFit.y - fromPark)) ? strokeFit.x : strokeFit.y;
            float span = WrapAngle(farEnd - fromPark);
            bool turned = catchUp && abs(span) > 0.3f && WrapAngle(angle - fromPark) * sign(span) < abs(span) - 0.1f;
            float startAt = turned ? farEnd : fromPark;
            bool leftPark = !continues && (abs(WrapAngle(angle - fromPark)) < 0.6f || catchUp);
            // (a sweep that goes on starts where the last one ended, already on the drawn blade; a new one on the drawn blade too)
            float from = continues ? angle + WrapAngle(game.z - angle) : OnDrawn(a, OnStroke(leftPark ? angle + WrapAngle(startAt - angle) : angle, stroke));
            // Check: how far the blade seen in the depth this frame (the tracker's peak, just found near last frame's
            // angle) lies from the game's, along the stroke (positive: the blade seen is ahead). 9: not seen.
            // At Present the contact the tracker read was recorded at the previous Present: compared with the game's angle
            // of that frame. Not on the first reading after frames without one (its turn is the old one, maybe reversed).
            float seenAt = W.drawn.z > 0.5f ? angle : prev;
            float seenAhead = old.z > 0.9f && motion.y < 0.5f && !hitch && abs(turn) > 1e-5f ? WrapAngle(old.y - seenAt) * sign(turn) : 9.0f;
            float end = SweepEndDrawn(a, angle, turn, rate, from, stroke);
            // The engine's blade at the ends of its stroke. The game turns its blades back at full speed (their step is the same
            // up to the frame of the reversal), so the lead - the blade's last step again - ran the sweep one step past the point
            // where the blade turns: 1.65 deg at 120 frames a second, 3.3 at 60, and the ridge of carried water was laid that far
            // beyond the blade, 3 to 5 cm at its tip ("quando termina de levar a água no final do curso fica dessincronizado",
            // the user, 2026-11-14, the Iveco Stralis - the lanes' sweep was held to its stroke for this very reason, and the
            // engine's was not). The led end is held to the stroke this blade's own readings have reached (W.armD.zw: the fitted
            // stroke and the extremes read since), never short of the blade itself: a stroke known too short only costs the
            // lead near its end, a frame's turn of water that the next frame wipes.
            // With the arm's table of the blade drawn in use under the engine's blades (the blade is seen beside the engine's
            // line, W.drawnUse): the led angle is held to the stroke in the GAME's angles first,
            // and that is then moved onto the blade drawn - held after the move, the offset itself was cut off at both ends of
            // the stroke, where the ridge of carried water is left.
            if (engine && PickArm(W.drawnUse, a) > 0.5f) {
                float led = angle + W.drawn.z * turn;
                if (strokeFit.y > strokeFit.x + 0.1f && abs(turn) > 1e-6f) {
                    float held = OnStroke(led, strokeFit);
                    led = turn > 0.0f ? max(held, angle) : min(held, angle);
                }
                float moved = OnDrawn(a, led);
                end = (moved - from) * turn < 0.0f ? from : moved;
            } else if (engine && strokeFit.y > strokeFit.x + 0.1f && abs(turn) > 1e-6f) {
                float held = OnStroke(end, strokeFit);
                held = turn > 0.0f ? max(held, angle) : min(held, angle);
                end = (held - from) * turn < 0.0f ? from : held;
            }
            g_state[a] = float4(prev, angle, 1.0f, old.w);
            g_state[4 + a] = float4(from, end, end - from, 1.0f);
            g_state[9 + a] = float4(angle, 1.0f, end, seenAhead);
            g_state[13 + a] = float4(rate, 0.0f, turn, W.drawn.z); // the raw turn and the lead, for the offset's estimate
            // (the lead's error: this blade against where the sweep of the frame before ended for it - the blade one step on; y 1:
            // that sweep led and this one goes on from it, with a reading in both frames)
            // (z 1: the blade turned back in this frame - it lies short of the end the sweep was held to by what it has come back,
            // under a step, and the water was wiped to that end: no error of the lead)
            // (the blade where it is drawn - OnDrawn, the angle itself without a table - against the end, which was moved there)
            g_state[17 + a] = float4(WrapAngle(OnDrawn(a, angle) - game.z), continues && motion.w > 0.5f && !hitch && motion.y < 0.5f ? 1.0f : 0.0f,
                                     turnedBack ? 1.0f : 0.0f, 0.0f);
            fed = 1u;
        } else if (recent && (base >= 0 || abs(motion.x) < 1e-3f)) {
            // Standing still (the lane left out: parked, or between strokes; or no reading while it stood): no sweep,
            // the blade stays where the last one ended (no strip swept back).
            g_state[a] = float4(game.x, game.x, 1.0f, old.w);
            g_state[4 + a] = float4(game.z, game.z, 0.0f, 1.0f);
            g_state[9 + a] = float4(game.xyz, 9.0f);
            g_state[13 + a] = float4(0.0f, base >= 0 ? 0.0f : motion.y + 1.0f, 0.0f, 0.0f);
            g_state[17 + a] = float4(0.0f, 0.0f, 0.0f, 0.0f); // (no reading of a moving blade: nothing of the lead to count)
            fed = 1u;
        } else if (recent && motion.y < kCoastFrames) {
            // No reading this frame: the blade goes on as it went.
            float turn = clamp(motion.x * dt, -maxTurn, maxTurn);
            float angle = OnStroke(game.x + turn, stroke);
            float end = SweepEndDrawn(a, angle, turn, motion.x, game.z, stroke);
            g_state[a] = float4(game.x, angle, 1.0f, old.w);
            g_state[4 + a] = float4(game.z, end, end - game.z, 1.0f);
            g_state[9 + a] = float4(angle, 1.0f, end, 9.0f);
            g_state[13 + a] = float4(motion.x, motion.y + 1.0f, turn, W.drawn.z);
            g_state[17 + a] = float4(0.0f, 0.0f, 0.0f, 0.0f); // (the last reading's lead was counted in its own frame: not again)
            fed = 2u;
        }
        if (fed != 0u) InterlockedOr(gFed, fed == 2u ? (1u << a) | (16u << a) : (1u << a));
        else {
            g_state[9 + a] = float4(game.x, 0.0f, game.z, 9.0f); // the tracker's angle stands; a later feed starts over
            // A pane no tracker follows (the rear window's wiper, W.gameSplit.w): unread, its blade is not there and wipes nothing.
            if (W.gameSplit.w > 0.5f) {
                g_state[a] = float4(game.x, game.x, 0.0f, 0.0f);
                g_state[4 + a] = float4(game.z, game.z, 0.0f, 0.0f);
                g_state[13 + a] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (a == 0) {
        float4 cover = g_state[8];
        g_state[8] = float4(cover.x, cover.y, (float)gFed, cover.w);
    }
}
