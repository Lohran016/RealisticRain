// entries: vs:VSTrail=splat_trail_vs ps:PSTrail=splat_trail_ps vs:VSHeight=splat_height_vs ps:PSHeight=splat_height_ps ps:PSResolveHeight=splat_resolve_ps
// Rasterises the drops into glass-space maps:
//  - trails: capsule from the frame's start position to the current one; adds film (um), clears micro droplets and
//    leaves the size of its droplets (mm) and the seed of their places (shaders/composite.hlsl draws them)
//  - height: a field around every drop (added up; two instances per drop: the drop and the lobe of water it absorbed),
//    stretched into a teardrop while sliding, with a slightly irregular contact line; the resolve pass turns the summed
//    field into the water surface (lone drops: spherical caps; drops close together: one body joined by a neck)
#include "common/sim_shared.hlsli"
#include "common/drop_physics.hlsli"
#include "common/random.hlsli"
#include "common/blade.hlsli"
#include "common/bspline.hlsli"
#include "common/sheet_surface.hlsli"
#include "common/sheet_tiles.hlsli"

cbuffer SimCB : register(b0) { SimConstants C; };
StructuredBuffer<Drop> g_drops : register(t0);

float4 GlassToClip(float2 p) { return float4(p.x / C.glass.x * 2.0f, p.y / C.glass.y * 2.0f - 1.0f, 0.0f, 1.0f); }

static const float2 kCorners[4] = {float2(-1, -1), float2(-1, 1), float2(1, -1), float2(1, 1)};

// ------------------------------------------------------------------ trails
struct TrailOut {
    float4 pos : SV_Position;
    float2 local : TEXCOORD0; // metres: x along the segment, y across
    float4 seg : TEXCOORD1;   // x segment length, y half width, z deposit (um), w droplets (mm)
    nointerpolation float seed : TEXCOORD2; // where this drop's droplets fall: a whole number, kept exactly by a half float;
                                            // -1: a drop that does not run on its own (it leaves the seed there as it was)
};

TrailOut VSTrail(uint vid : SV_VertexID, uint inst : SV_InstanceID) {
    TrailOut o = (TrailOut)0;
    o.pos = float4(2, 2, 2, 1); // degenerate (clipped) unless the drop moved
    Drop d = g_drops[inst];
    if ((d.flags & kDropAlive) == 0u || d.volume <= 0.0f || (d.flags & kDropSheet) != 0u) return o;
    float2 ab = d.pos - d.prevPos;
    float len = length(ab);
    if (len < 2e-5f || len > 0.2f) return o;
    float aMm = ContactRadiusMm(d.volume, C.force6.x);
    float halfW = aMm * 1e-3f * 0.8f;
    // Its receding edge leaves droplets in proportion to the drop (Bebber: 0.2-0.5 of its radius), a little larger the faster
    // it runs: the film it leaves thickens as speed^(2/3) (Landau-Levich) and a droplet gathers that film's volume, so its
    // radius goes as speed^(2/9). What a large body leaves is no larger: the edge is as thin. Only a drop running on its own
    // leaves them: water a blade carries or has just laid down only moves a little along the blade, and a whole line of it drew
    // the blade's outline on the glass in droplets.
    float speed = len / max(C.glass.z, 1e-4f);
    bool runs = (d.flags & kDropSliding) != 0u && (d.flags & kDropCarried) == 0u && d.lobe.w <= 0.0f;
    float droplets = runs ? C.drop0.w * min(aMm, 2.2f) * pow(clamp(speed / 0.1f, 0.05f, 4.0f), 0.22f) : 0.0f;
    float2 dir = ab / len;
    float2 perp = float2(-dir.y, dir.x);
    float2 c = kCorners[vid];
    float along = c.x < 0.0f ? -halfW : len + halfW;
    float across = c.y * halfW;
    float2 p = d.prevPos + dir * along + perp * across;
    o.pos = GlassToClip(p);
    o.local = float2(along, across);
    o.seg = float4(len, halfW, C.drop0.y, droplets);
    o.seed = runs ? (float)(rr_hash(d.flags >> 8) & 1023u) : -1.0f;
    return o;
}

// Blended by channel, dst * (1 - share) + value: the drop collects the share of the film and micro droplets in its path (the
// same share CSUpdate adds to its volume) and leaves its own thin deposit behind; it takes up the droplets in its way, all of
// them, and leaves its own, most at the rear corners of its contact line. Their seed is replaced outright wherever a running
// drop has passed, so that each drop's droplets fall in places of their own; the wipe record reads that change as a drop that
// took up the line a blade left there (shaders/fields.hlsl). Water a blade carries or has just laid down keeps the seed.
struct TrailTarget {
    float4 value : SV_Target0;
    float4 share : SV_Target1;
};

TrailTarget PSTrail(TrailOut i) {
    float dx = max(0.0f, max(-i.local.x, i.local.x - i.seg.x));
    float dist = length(float2(dx, i.local.y));
    float cover = 1.0f - smoothstep(0.55f * i.seg.y, i.seg.y, dist);
    float corners = 0.6f + 0.4f * smoothstep(0.2f, 0.8f, abs(i.local.y) / i.seg.y);
    TrailTarget o;
    o.value = float4(i.seg.z * cover, 0.0f, i.seg.w * cover * corners, max(i.seed, 0.0f));
    o.share = float4(C.drop2.z * cover, C.drop2.z * cover, cover, cover > 0.5f && i.seed >= 0.0f ? 1.0f : 0.0f);
    return o;
}

// ------------------------------------------------------------------ height
// Water bodies, not separate caps: every drop adds a smooth field around its contact line and the water surface lies
// where the summed field reaches the contact-line level. A lone drop keeps its exact spherical cap; two drops close to
// each other reach out and join through a neck of water, the way touching drops on glass flow into one body - the
// joined look of the reference look (overlapping splats, normals from a blurred level), here with a sharp contact line.
// Field of one drop at normalised radius s (1 = its contact line): (1 - s^2/R^2)^3, zero beyond R.
static const float kFieldReach = 2.0f;

float DropField(float s) {
    float u = saturate(1.0f - s * s / (kFieldReach * kFieldReach));
    return u * u * u;
}

struct HeightOut {
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;      // normalised drop coordinates (x along motion, y across)
    float4 shape : TEXCOORD1;  // x contact radius (mm), y contact angle (rad), w tail taper
    float4 contour : TEXCOORD2; // contact-line harmonics: x, z amplitudes of cos(2 phi), cos(3 phi); y, w their phases
    float3 star : TEXCOORD3;   // fingers of a splash on the contact line: amplitude, how many, phase
    float2 glass : TEXCOORD4;  // where on the glass (m)
    nointerpolation float4 sheet : TEXCOORD5; // a sheet: x height of its rim (mm), y its age (share of its life), zw where it
                                              // reads the noise of the glass; x = 0: a drop
    nointerpolation float3 cut : TEXCOORD6;   // a blade passing over the sheet: arm + 1 (0: none), stroke, its angle
    float3 sag : TEXCOORD7;    // xy where its load pulls (unit, in the drop's own axes), z the contact angle gained that way (rad)
};

// Value noise in 0..1, anchored to the glass.
float GlassNoise(float2 p, uint salt) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    int2 ii = int2(i) + int2(16384, 16384);
    float a = rr_unorm(rr_hash3((uint)ii.x, (uint)ii.y, salt));
    float b = rr_unorm(rr_hash3((uint)ii.x + 1u, (uint)ii.y, salt));
    float c = rr_unorm(rr_hash3((uint)ii.x, (uint)ii.y + 1u, salt));
    float d = rr_unorm(rr_hash3((uint)ii.x + 1u, (uint)ii.y + 1u, salt));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// A drop at rest is pinned at a few defects of the glass, so its contact line is not a circle: low harmonics of the
// contact radius with the drop's own phases (stable over its life). Larger drops touch more defects; a sliding drop's
// line is dragged smooth; a body that has just merged is irregular until it rounds up.
float4 ContactLineHarmonics(Drop d, float aMm, float stretch, float irregular) {
    uint seed = rr_hash(d.flags >> 8);
    float amp = (0.05f + 0.06f * saturate((aMm - 0.8f) / 2.0f)) * lerp(1.0f, 0.45f, saturate((stretch - 1.0f) * 4.0f)) *
                (1.0f + 0.6f * saturate(irregular * 2.0f));
    // A drop left flat by its impact lies on more of them.
    amp *= 1.0f + 0.8f * saturate((C.force6.x - DropTheta(d, C.force6.x)) / (0.5f * C.force6.x));
    if (d.flags & kDropCarried) amp *= 0.5f;
    float p2 = rr_unorm(seed) * 6.2831853f;
    float p3 = rr_unorm(rr_hash(seed + 0x9E37u)) * 6.2831853f;
    float split = 0.45f + 0.3f * rr_unorm(rr_hash(seed + 0x51EDu));
    return float4(amp * split, p2, amp * (1.0f - split), p3);
}

// The sheet a hard head-on impact leaves: at road speed a raindrop strikes a truck's upright glass at 25 m/s (Weber number
// about 18,000, the design notes) and flattens into a layer of a few hundredths of a millimetre with a
// thicker torn rim, not a bead. It opens within a frame or two and keeps creeping out, slower and slower.
HeightOut SheetVertex(Drop d, uint vid, uint inst) {
    HeightOut o = (HeightOut)0;
    o.pos = float4(2, 2, 2, 1);
    if ((inst & 1u) != 0u) { // one quad of the drop's two
        float life = saturate(d.age / kSheetLife);
        float radius = d.sheet.x * (1.0f - exp(-d.age / 0.012f)) * (0.8f + 0.35f * sqrt(life));
        float m = length(d.mark);
        float2 dir = m > 1e-6f ? d.mark / m : float2(0.0f, -1.0f);
        float2 perp = float2(-dir.y, dir.x);
        float2 c = kCorners[vid] * 1.6f; // fingers reach past the mean rim
        float2 p = d.pos + dir * (c.x * radius * sqrt(1.0f + m)) + perp * (c.y * radius / sqrt(1.0f + m));
        o.pos = GlassToClip(p);
        o.q = c;
        o.glass = p;
        uint seed = rr_hash(d.flags >> 8);
        o.sheet = float4(max(d.sheet.y, 1e-4f), life, rr_unorm(seed) * 256.0f, rr_unorm(rr_hash(seed + 0x9E37u)) * 256.0f);
        o.star.x = radius;
        o.cut = float3(abs(d.star), d.star > 0.0f ? 1.0f : -1.0f, d.prevPos.x);
    }
    return o;
}

// Its shape travels with its water, in its own coordinates (q): spreading, the air stretching and thinning it and the holes
// opening all act on one body, whose fingers stay the same fingers. Read on the glass the pattern ran through the sheet as it
// grew and crept: it boiled, an animation rather than water. Detail finer than the height map's texels (radius star.x,
// texelM) is left out: moving over the texels it only flickers.
// Low everywhere: it thickens gently toward an edge that falls away, a layer of water and no ring. A taller rim is a strong lens.
float SheetHeight(HeightOut i, float texelM) {
    bool wiped = false;
    if (i.cut.x > 0.5f) {
        // The blade is passing: what it has gone over is gone.
        uint arm = (uint)(i.cut.x + 0.5f) - 1u;
        float4 wa = C.wiperA[arm];
        float rad, angHere;
        if (ArmPolar(i.glass, wa.xy, C.wiperD[arm].x, C.wiperP[arm], rad, angHere) && rad >= wa.w && rad <= wa.z) {
            float past = ArmPastBlade(i.glass, wa.xy, C.wiperD[arm].x, C.wiperP[arm], i.cut.z) * i.cut.y;
            wiped = abs(past) < 1.5707963f && past < 0.0f;
        }
    }
    float life = i.sheet.y;
    float2 off = i.sheet.zw;
    float coarse = GlassNoise(i.q * 2.1f + off, 11u);
    float fine = lerp(0.5f, GlassNoise(i.q * 6.5f + off, 23u), saturate(i.star.x / (6.5f * texelM) - 1.0f));
    float x = length(i.q) / (0.42f + 0.85f * coarse + 0.30f * fine); // 1: its edge
    float h = (0.35f + 0.65f * smoothstep(0.45f, 0.95f, x)) * saturate((1.0f - x) / 0.14f) * (0.55f + 0.9f * fine);
    // Holds, then dewets: holes open at its thinnest places and join until only strings of it are left.
    float holes = lerp(0.5f, GlassNoise(i.q * 4.5f + off.yx, 31u), saturate(i.star.x / (4.5f * texelM) - 1.0f));
    return wiped ? 0.0f : i.sheet.x * h * saturate((holes + 1.25f - 2.3f * life) / 0.2f);
}

// Two instances per drop: the drop itself and, after a merge, the lobe of the water it absorbed. The merged body keeps
// both footprints (its contact line stays pinned) and pulls round as the lobe decays (shaders/sim.hlsl): the share of
// the volume drawn in the lobe fades with the lobe's distance, and the rest sits where the mass centre stays put.
HeightOut VSHeight(uint vid : SV_VertexID, uint inst : SV_InstanceID) {
    HeightOut o = (HeightOut)0;
    o.pos = float4(2, 2, 2, 1);
    Drop d = g_drops[inst >> 1];
    if ((d.flags & kDropAlive) == 0u || d.volume <= 0.0f) return o;
    if ((d.flags & kDropSheet) != 0u) return SheetVertex(d, vid, inst);
    // Just landed: still the thin sheet of its impact, recoiling into its mark.
    float theta = DropTheta(d, C.force6.x);
    float recoil = 0.0f;
    if (d.theta > 0.0f && d.age < C.drop0.z) {
        recoil = 1.0f - d.age / C.drop0.z;
        theta = LandingAngle(theta, d.age, C.drop0.z);
    }
    // Water in bulk lies flat. A body of tens of microlitres has its contact line pinned far out and a thin flat middle, not the
    // bead its equilibrium angle would make: drawn as a thick lens with a rim at the angle of total reflection it reads as oil.
    if (C.drop0.z > 0.0f) theta = min(theta, lerp(theta, 0.55f * C.force6.x, sqrt(saturate((d.volume - 6.0f) / 40.0f))));
    float aFull = ContactRadiusMm(d.volume, theta) * 1e-3f;
    float sep = length(d.lobe.xy);
    float share = min(d.lobe.z * saturate(sep / (0.5f * aFull)), 0.9f);
    bool lobe = (inst & 1u) != 0u;
    if (lobe && (share < 0.02f || sep < 1e-5f)) return o;
    float volume = d.volume * (lobe ? share : 1.0f - share);
    float2 centre = lobe ? d.pos + d.lobe.xy : d.pos - d.lobe.xy * (share / (1.0f - share));
    float a = ContactRadiusMm(volume, theta) * 1e-3f;
    float s = max(d.stretch, 1.0f);
    float speed = length(d.vel);
    float2 dir = speed > 1e-4f ? d.vel / speed : float2(0.0f, -1.0f);
    // Area-preserving elongation: longer along the motion, narrower across - or, for water a wiper blade carries, along
    // the blade (the bow wave is a ridge, no tail).
    float2 footprint = d.morph + d.mark;
    float m = length(footprint);
    bool ridge = m > max(s - 1.0f, 0.02f);
    if (ridge) dir = footprint / m;
    float2 perp = float2(-dir.y, dir.x);
    // On steep glass a drop is not a symmetric dome: its weight (and the air) loads it, the contact line holds on both sides of the
    // angle range, steep on the side the load pulls to and shallow on the other, until it reaches the whole range and slides. Weight
    // grows with the volume and the holding force with the width: share (V / Vc)^(2/3), Vc about 9 uL on a dry windshield.
    float2 pull = C.force0.xy + C.force0.zw;
    float pullLen = length(pull);
    pull = pullLen > 0.1f ? pull / pullLen : float2(0.0f, -1.0f);
    float sagShare = (d.flags & kDropSliding) != 0u ? 1.0f : pow(saturate(volume / 9.0f), 0.667f) * saturate(pullLen / 9.8f);
    if (C.drop0.z <= 0.0f || ridge) sagShare = 0.0f;
    o.sag = float3(dot(pull, dir), dot(pull, perp), 0.26f * sagShare); // up to +-15 deg, half the 55/25 range
    float along = ridge ? a * sqrt(1.0f + m) : a * pow(s, 0.65f);
    float across = ridge ? a / sqrt(1.0f + m) : a / pow(s, 0.35f);
    float stretch = s;
    if (ridge) s = 1.0f;
    uint seed = rr_hash(d.flags >> 8);
    float fingers = d.star * (1.0f + 1.5f * recoil); // the sheet's rim is torn the most
    // The outline's phases are held on the glass. In the drop's own axes it turned with every change of its motion or mark: the
    // fingers of a fresh impact spun round as it settled.
    float heading = atan2(dir.y, dir.x);
    float fingerCount = 5.0f + floor(rr_unorm(rr_hash(seed + 0x2F3Bu)) * 5.0f);
    o.star = float3(fingers, fingerCount, rr_unorm(rr_hash(seed + 0x71C5u)) * 6.2831853f + fingerCount * heading);
    float2 c = kCorners[vid] * (kFieldReach * (1.2f + fingers)); // the field's reach around the irregular contact line
    float2 p = centre + dir * (c.x * along) + perp * (c.y * across);
    o.pos = GlassToClip(p);
    o.q = c;
    o.glass = p;
    // A mark thrown along the glass narrows behind it, like a drop sliding. shape.z: how far its contact line catches on the
    // glass's defects, more the longer the line.
    float catches = C.drop0.z > 0.0f ? 0.28f * saturate((a * 1000.0f - 1.2f) / 3.0f) : 0.0f;
    o.shape = float4(a * 1000.0f, theta, catches, max(saturate((s - 1.0f) * 0.6f), 0.35f * saturate(length(d.mark))));
    o.contour = ContactLineHarmonics(d, a * 1000.0f, stretch, d.lobe.z);
    o.contour.y += 2.0f * heading;
    o.contour.w += 3.0f * heading;
    return o;
}

// x: the summed field, y: field x contact radius (mm), z: field x contact angle (rad), w: height of the sheets (mm), all added
// up (PSResolveHeight turns them into the surface).
float4 PSHeight(HeightOut i) : SV_Target {
    float texelM = abs(ddx(i.glass.x));
    if (i.sheet.x > 0.0f) {
        float sheet = SheetHeight(i, texelM);
        if (sheet <= 0.0f) discard;
        return float4(0.0f, 0.0f, 0.0f, sheet);
    }
    float2 q = i.q;
    // Teardrop: the trailing half narrows (receding contact line drags behind a sliding drop).
    if (q.x < 0.0f) q.y /= max(1.0f - i.shape.w * saturate(-q.x) * 0.55f, 0.2f);
    // Scaled radially to the irregular contact line.
    float phi = atan2(q.y, q.x + 1e-7f);
    float contact = 1.0f + i.contour.x * cos(2.0f * phi + i.contour.y) + i.contour.z * cos(3.0f * phi + i.contour.w) +
                    i.star.x * cos(i.star.y * phi + i.star.z);
    // The defects stay on the glass: moving, the drop's outline catches on new ones and keeps changing.
    if (i.shape.z > 0.0f) contact += i.shape.z * (GlassNoise(i.glass * 340.0f, 7u) * 2.0f - 1.0f);
    float r = length(q) / contact;
    if (r >= kFieldReach) discard;
    float f = DropField(r);
    float theta = i.shape.y + i.sag.z * clamp(dot(q, i.sag.xy), -1.0f, 1.0f);
    return float4(f, f * i.shape.x, f * max(theta, 0.05f), 0.0f);
}

// The surface: where the summed field equals that of a lone drop at normalised radius s, the water has that drop's
// spherical-cap height, h(s) = a (sqrt(1/sin^2 - s^2) - cot), with a the field-weighted contact radius. Overlapping
// fields lift the surface into one body. Large bodies flatten into a puddle: gravity limits the thickness of water on a
// flat surface to 2 lc sin(theta/2) (capillary length lc = 2.7 mm).
Texture2D<float4> g_heightRaw : register(t1);
Texture2D<float4> g_sheet : register(t2); // the water sheet (shaders/sheet.hlsl): x depth (mm), yz its velocity (m/s)
StructuredBuffer<float4> g_sheetWaves : register(t3); // the waves' clock (shaders/sheet.hlsl CSSheetWaves): [0] x, y how far the roll waves
                                                       // and the ripples have run (mm), z, w their speeds (m/s); [1] x, y how far each ran
                                                       // this frame (mm), z the craters' clock and w the frame's sheet time (s)
// The greatest depth of each of the sheet's 16 x 16-cell tiles after this frame (mm, float bits; shaders/sheet.hlsl CSSheetEvents and
// CSSheetStep): where it is low the sheet draws nothing and its part of the resolve is skipped.
Texture2D<uint> g_sheetTileMax : register(t4);
SamplerState g_linearClamp : register(s0);             // the sheet read smooth

// The depth (mm) up to which a stretch of sheet cannot reach its contact line: within it the B-spline depth h_b is at most this, and its
// antialiasing ramp (its change across a texel, under 1.5 times this) leaves h_b <= h_e - ramp, so c_s = 0 exactly (common/sheet_surface.hlsli
// SheetContactCover; h_e 30 um). A tenth under the 10 um the bound gives, for the filtering's rounding.
static const float kSheetDryMm = 0.009f;

// The air's flow over the glass (common/drop_physics.hlsli AirVelocityAt), from the frame's constants.
DropForceParams AirForces() {
    DropForceParams f = (DropForceParams)0;
    f.glassSize = C.force1.xy;
    f.stagnation = C.force1.zw;
    f.faceExtent = C.force2.xy;
    f.airTangential = C.force2.zw;
    f.airSpeed = C.force3.x;
    f.edgeSpeedMax = C.force3.y;
    f.blFactor = C.force3.z;
    f.attachedBlend = C.force3.w;
    return f;
}

static const uint kSheetWaveSalt = 0x2C1B3C6Du;   // the waves' pattern (the same on every pane: their glass coordinates differ)
static const uint kSheetImpactSalt = 0x7A3D91C5u; // the craters' sites

// The water sheet's depth (mm, the cubic B-spline of its cells), its gradient (mm per mm, glass frame) and the deepest of the 4 x 4 cells
// the spline reads, at texture point uv of a sheet of `size` cells: four gathers of the cells' depths (common/sheet_surface.hlsli
// SheetSplineWeights, SheetSplineSlopes). The gradient is the spline's own, smooth across texels and quads.
struct SheetDepth {
    float h;
    float2 grad;
    float peak;
};
SheetDepth SheetDepthAt(float2 uv, float2 size) {
    float2 st = uv * size - 0.5f;
    float2 i = floor(st);
    float2 f = st - i;
    // The 2 x 2 blocks of texels i - 1 .. i + 2 along each axis: a gather's x, y, z, w are its block's (left, bottom), (right, bottom),
    // (right, top) and (left, top) texels (rows down the texture).
    float4 a = g_sheet.GatherRed(g_linearClamp, i / size);
    float4 b = g_sheet.GatherRed(g_linearClamp, (i + float2(2.0f, 0.0f)) / size);
    float4 c = g_sheet.GatherRed(g_linearClamp, (i + float2(0.0f, 2.0f)) / size);
    float4 d = g_sheet.GatherRed(g_linearClamp, (i + float2(2.0f, 2.0f)) / size);
    float4 r0 = float4(a.w, a.z, b.w, b.z), r1 = float4(a.x, a.y, b.x, b.y), r2 = float4(c.w, c.z, d.w, d.z), r3 = float4(c.x, c.y, d.x, d.y);
    float4 wx = SheetSplineWeights(f.x), wy = SheetSplineWeights(f.y), dx = SheetSplineSlopes(f.x), dy = SheetSplineSlopes(f.y);
    float4 rows = float4(dot(wx, r0), dot(wx, r1), dot(wx, r2), dot(wx, r3));
    float4 rowSlopes = float4(dot(dx, r0), dot(dx, r1), dot(dx, r2), dot(dx, r3));
    SheetDepth o;
    o.h = dot(wy, rows);
    // per texel along the texture's u and v; u runs with the glass's x over its width, v down its y
    o.grad = float2(dot(wy, rowSlopes) * size.x / (1000.0f * C.glass.x), -dot(dy, rows) * size.y / (1000.0f * C.glass.y));
    float4 top = max(max(a, b), max(c, d));
    o.peak = max(max(top.x, top.y), max(top.z, top.w));
    return o;
}

// What drives the sheet's waves at a point: the roll waves' and the ripples' amplitudes before the contact line's fade and the frame's
// exposure (mm), the share of the roll crests that stand, the crests' velocity (m/s: the film's kinematic waves', common/sheet_flux.hlsli
// SheetDriveFlow, without the spray's push) and the air's skin friction (Pa), on depth hb (mm) under the air outside the boundary layer
// `airOuter` (m/s) and the frame's gravity.
struct SheetWaveState {
    float roll;
    float ripple;
    float take;
    float2 c;
    float shear;
};
float2 SheetOuterAir(float2 gM, DropForceParams fp) { return AirVelocityAt(gM, fp) / max(fp.blFactor, 0.05f); }
SheetWaveState SheetWaveStateAt(float hb, float2 airOuter, float2 gravity) {
    SheetDrive drive = SheetDriveFlow(1e-3f * hb, airOuter, gravity);
    SheetWaveState s;
    s.shear = length(SheetAirShear(airOuter));
    float speed = length(drive.u);
    float rollDrive = SheetRollDrive(hb, speed, s.shear, length(drive.c));
    s.roll = SheetRollAmplitude(hb, rollDrive, kSheetWaveEdgeMm);
    s.ripple = SheetRippleAmplitude(hb, speed, length(airOuter), rollDrive, kSheetWaveEdgeMm);
    s.take = SheetRollTake(rollDrive);
    s.c = drive.c;
    return s;
}
// The air's own change over the glass in the crests' bound: its share of the amplitude and of the take per mm through the drive (its skin
// friction changes by at most a pascal over half a metre of a windshield: the drive's smoothstep, 1.15 per pascal at its steepest, moves by
// under 2.3e-3 per mm; with margin).
static const float kSheetAirDriveGrad = 3e-3f;
// How fast the crests' direction turns with the air (rad per mm): the waves' velocity c (m/s) on depth hM (m) changes as the air outside the
// boundary layer `air` changes along the glass by dAir (m/s per mm), through its skin friction: c = h (2a + 3b h), a = C_f rho_air |U| U
// wf / (4 mu) (common/sheet_flux.hlsli SheetDriveFlow), so dc = h wf C_f rho_air / (2 mu) (|U| dU + U (U . dU) / |U|).
float SheetAirTurn(float2 c, float hM, float2 air, float2 dAir) {
    float he = min(hM, kSheetMobilityCap);
    float u = length(air);
    float k = he * SheetWaveFactor(he) * kSheetSkinFriction * kSheetAirDensity / (2.0f * kSheetViscosity);
    float2 dc = k * (u * dAir + (u > 1e-6f ? air * (dot(air, dAir) / u) : float2(0.0f, 0.0f)));
    return abs(c.x * dc.y - c.y * dc.x) / max(dot(c, c), 1e-8f);
}
// How fast a direction turns (rad per mm) where a vector goes from c0 to c1 over `step` (mm of depth or of glass) times `scale` (the
// depth's slope, or 1): |c0 x (c1 - c0)| / |c0|^2.
float SheetTurnGrad(float2 c0, float2 c1, float step, float scale) {
    float2 dc = c1 - c0;
    return abs(c0.x * dc.y - c0.y * dc.x) / max(dot(c0, c0), 1e-8f) / step * scale;
}
// The slope (per mm) of smoothstep(0, width, d) in d.
float SheetFadeSlope(float d, float width) {
    float t = saturate(d / width);
    return 6.0f * t * (1.0f - t) / width;
}

float4 PSResolveHeight(float4 pos : SV_Position) : SV_Target {
    float4 raw = g_heightRaw.Load(int3(pos.xy, 0));
    float field = raw.x;
    float aMm = raw.y / max(field, 1e-6f);
    // s^2 below zero where overlapping fields pass a lone drop's apex: the joined water stands higher there.
    float s2 = kFieldReach * kFieldReach * (1.0f - pow(max(field, 0.0f), 1.0f / 3.0f));
    float s = sqrt(max(s2, 0.0f));
    float aa = max(fwidth(s), 1e-4f);
    float cover = field > 1e-6f ? saturate((1.0f - s) / aa + 0.5f) : 0.0f;
    float theta = max(raw.z / max(field, 1e-6f), 0.02f); // field-weighted, as the radius
    float sinT = sin(theta);
    float h = max(aMm * (sqrt(max(1.0f / (sinT * sinT) - s2, 0.0f)) - cos(theta) / sinT), 0.0f);
    float puddle = 2.0f * 2.7f * sin(0.5f * theta);
    h /= sqrt(sqrt(1.0f + pow(h / puddle, 4.0f)));
    // A sheet adds its thin layer and counts as water, a wide flat one (radius: what the composite takes for its lens).
    float sheet = saturate(raw.w / 0.004f);

    // The flowing water sheet (shaders/sheet.hlsl; common/sheet_surface.hlsli), read as a cubic B-spline of its cells: its depth h_b
    // (mm) and velocity u_b (m/s), smooth at any zoom. Read bilinearly its 4.5 mm cells showed as facets in the refracted scene, and
    // anything cut off at a level drew their square outlines (code review M6).
    uint sw, sh, hw, hh;
    g_sheet.GetDimensions(sw, sh);
    g_heightRaw.GetDimensions(hw, hh);
    float cs = 0.0f, sheetMm = 0.0f, core = 0.0f; // the sheet's cover, its surface (mm) and its core
    // An empty sheet (most frames) is not bound: it costs nothing here.
    float2 uv = pos.xy / float2(hw, hh);
    float2 g = float2((uv.x - 0.5f) * C.glass.x, (1.0f - uv.y) * C.glass.y); // m, glass frame
    float2 texelMm = 1000.0f * C.glass.xy / float2(hw, hh);
    float deepest = 0.0f;
    float2 air0 = float2(0.0f, 0.0f), airX = float2(0.0f, 0.0f), airY = float2(0.0f, 0.0f);
    if (sw > 1u) {
        // The air outside the boundary layer (common/drop_physics.hlsli AirVelocityAt) and its change along the glass (m/s per mm): the
        // field is smooth over decimetres, so the pixels' derivatives (one texel apart, in the uniform flow before any branch on this
        // pixel's water) hold its gradient to a percent across a quad.
        air0 = SheetOuterAir(g, AirForces());
        airX = ddx_fine(air0) / texelMm.x;
        airY = -ddy_fine(air0) / texelMm.y;
        // Dry glass first: the B-spline reads the 4 x 4 cells around the pixel's. Where every tile those lie in (at most 2 x 2) is no
        // deeper than kSheetDryMm the sheet adds nothing (c_s = 0) and the pixel skips it: its own decision, as nothing below takes a
        // derivative (the depth's gradient is the spline's own, SheetDepthAt).
        uint tw, th;
        g_sheetTileMax.GetDimensions(tw, th);
        int2 i0 = int2(floor(uv * float2(sw, sh) - 0.5f));
        uint2 c0 = (uint2)clamp(i0 - 1, int2(0, 0), int2(sw, sh) - 1), c1 = (uint2)clamp(i0 + 2, int2(0, 0), int2(sw, sh) - 1);
        uint2 t0 = min(c0 / (uint)kSheetTile, uint2(tw, th) - 1u), t1 = min(c1 / (uint)kSheetTile, uint2(tw, th) - 1u);
        deepest = max(max(asfloat(g_sheetTileMax.Load(int3(t0.x, t0.y, 0))), asfloat(g_sheetTileMax.Load(int3(t1.x, t0.y, 0)))),
                      max(asfloat(g_sheetTileMax.Load(int3(t0.x, t1.y, 0))), asfloat(g_sheetTileMax.Load(int3(t1.x, t1.y, 0)))));
    }
    float rough = 0.0f; // the sheet's sub-texel slope spread (common/sheet_surface.hlsli SheetRoughness)
    [branch] if (deepest > kSheetDryMm) {
        // Its depth as the exact spline and the depth's gradient (mm per mm, glass frame), flattened to the most water stands on the glass
        // (common/sheet_surface.hlsli SheetFlatten, kSheetDrawCapMm: a running rivulet's head, under a puddle's height; the blades' bands
        // left at a stroke's end hold millimetres in a few cells, which no film on steep glass keeps). Its contact line, sub-texel: where
        // the smooth depth crosses h_e, antialiased over its change across a texel.
        SheetDepth sd = SheetDepthAt(uv, float2(sw, sh));
        float capMm = min(SheetPuddleMm(C.force6.x), kSheetDrawCapMm);
        float hRaw = max(sd.h, 0.0f);
        float hb = SheetFlatten(hRaw, capMm);
        float q = hRaw / capMm, q4 = q * q * q * q;
        float2 gradHb = sd.grad / pow(abs(1.0f + q4), 1.25f); // d(flatten)/dh = (1 + q^4)^(-5/4)
        cs = SheetContactCover(hb, abs(gradHb.x) * texelMm.x + abs(gradHb.y) * texelMm.y);
        [branch] if (cs > 0.0f) {
            // Its velocity u_b (m/s) and turbidity, the spline by four bilinear taps (common/bspline.hlsli).
            Cubic qc = CubicTaps(uv, float2(sw, sh));
            float4 v = qc.g0.y * (qc.g0.x * g_sheet.SampleLevel(g_linearClamp, float2(qc.p0.x, qc.p0.y), 0) + qc.g1.x * g_sheet.SampleLevel(g_linearClamp, float2(qc.p1.x, qc.p0.y), 0)) +
                       qc.g1.y * (qc.g0.x * g_sheet.SampleLevel(g_linearClamp, float2(qc.p0.x, qc.p1.y), 0) + qc.g1.x * g_sheet.SampleLevel(g_linearClamp, float2(qc.p1.x, qc.p1.y), 0));
            float2 ub = v.yz;
            float turbidity = saturate(v.w);
            // The rim, from the water behind the line - no deeper than the water the spline's cells hold (the review's R4S-2).
            float slope = length(gradHb);
            float d = SheetEdgeDistance(hb, slope);
            float rim = SheetRim(SheetDepthBehindAt(hb, slope, SheetFlatten(sd.peak, capMm)), d, SheetAdvancing(ub, gradHb));
            // The film's own drive (common/sheet_flux.hlsli SheetDriveFlow): its velocity and its kinematic waves' from the air outside
            // the boundary layer and gravity, without the spray's push, which pulsed with every axle and turned the crests from frame to
            // frame (the review's R2V2). The crests run across the waves' velocity; the roll waves grow - in height and in how many of
            // them stand - with the film's Reynolds number or the air's shear where they run; the ripples need the air or the humps.
            // How fast each of these changes along the glass bounds the crests' slope: the depth's part from the state a little deeper
            // times the spline's gradient - the pixels' derivatives of the water stepped every 2 x 2 quad (the review's R4S-4) -, and the
            // air's: the crests' direction through the waves' velocity (SheetAirTurn), their amplitude and take through the air's skin
            // friction (kSheetAirDriveGrad, a percent or two of the crests' own bound).
            float2 gravity = C.force0.xy + C.force0.zw;
            SheetWaveState s0 = SheetWaveStateAt(hb, air0, gravity);
            float dh = max(0.02f * hb, 0.001f);
            SheetWaveState sh1 = SheetWaveStateAt(hb + dh, air0, gravity);
            float fade = smoothstep(0.0f, kSheetWaveEdgeMm, d);
            float fadeGrad = SheetFadeSlope(d, kSheetWaveEdgeMm); // per mm: d is a distance (|grad d| = 1)
            float rollGrad = (abs(sh1.roll - s0.roll) / dh * slope + kSheetAirDriveGrad * s0.roll) * fade + s0.roll * fadeGrad;
            float rippleGrad = (abs(sh1.ripple - s0.ripple) / dh * slope + kSheetAirDriveGrad * s0.ripple) * fade + s0.ripple * fadeGrad;
            float takeGrad = abs(sh1.take - s0.take) / dh * slope + kSheetAirDriveGrad;
            float gradAngle = SheetTurnGrad(s0.c, sh1.c, dh, slope) + SheetAirTurn(s0.c, 1e-3f * hb, air0, airX) + SheetAirTurn(s0.c, 1e-3f * hb, air0, airY);
            // The waves' amplitudes at what a frame shows of each kind as its clock carried it this frame - the roll waves over as many
            // exposure samples as their step needs (the same for every pixel of the pass), each sample at what it keeps of them; the
            // ripples at what their true travel's exposure keeps (the review's R4S-1).
            float4 stepped = g_sheetWaves[1];
            uint rollSamples = SheetRollExposureSamples(stepped.x);
            float rollShown = SheetWaveSteady(stepped.x / (float)rollSamples, kSheetRollLengthMm);
            float rippleShown = SheetWaveSteady(stepped.y, kSheetRippleLengthMm);
            float rippleRaw = s0.ripple * fade; // the ripples before the frame's exposure
            SheetWaveInput wi;
            wi.g = 1000.0f * g;
            wi.u = s0.c;
            wi.ampRoll = rollShown * s0.roll * fade;
            wi.ampRipple = rippleShown * rippleRaw;
            wi.gradRoll = rollShown * rollGrad;
            wi.gradRipple = rippleShown * rippleGrad;
            wi.take = s0.take;
            wi.gradTake = takeGrad;
            wi.gradAngle = gradAngle;
            wi.travelRoll = 0.0f;
            wi.travelRipple = 0.0f;
            wi.salt = kSheetWaveSalt;
            SheetWaveOut limit = SheetWaveLimit(wi);
            // A fresh hit's craters and the marks of the drops that join the sheet (common/sheet_surface.hlsli SheetImpacts), where the
            // turbidity at their sites says impacts churn the water: their own cap.
            float ampImpact = SheetImpactAmplitude(hb, d);
            float impactScale = min(1.0f, kSheetImpactSlopeCap / max(ampImpact * kSheetImpactSlope, 1e-9f));
            // What draws: each kind only where its steepest slope refracts a third of a pixel or more (common/sheet_surface.hlsli
            // SheetDraws; the review's RV4-6), the ripples only on the roll humps' fronts.
            float turn = SheetWaveWeightGrad(gradAngle);
            float pxPerSlope = C.view.x;
            bool drawRoll = wi.ampRoll > 0.0f &&
                            SheetDraws(min(SheetCrestBound(kSheetRollKind, wi.ampRoll, wi.gradRoll, wi.gradTake, turn), limit.rollCap), pxPerSlope);
            bool drawRipple = wi.ampRipple > 0.0f &&
                              SheetDraws(min(SheetCrestBound(kSheetRippleKind, wi.ampRipple, wi.gradRipple, 0.0f, turn), limit.rippleCap), pxPerSlope);
            bool drawCraters = ampImpact > 0.0f && SheetDraws(impactScale * ampImpact * kSheetImpactSlope, pxPerSlope);
            // The waves and craters - not under a drop, whose lens (slopes of 0.3-1) hides their few hundredths of a millimetre: faded out
            // over the last tenth of the drop's cover, skipped where it is whole.
            float waves = 0.0f, window = 0.0f;
            float open = 1.0f - smoothstep(0.9f, 0.995f, cover);
            [branch] if (open > 0.0f && (drawRoll || drawCraters)) {
                float4 clock = g_sheetWaves[0];
                wi.travelRoll = clock.x;
                wi.travelRipple = clock.y;
                [branch] if (drawRoll) {
                    // (kSheetRollExposureMax = 2: the second sample under a branch, not a loop, which held twice the registers)
                    float2 roll = SheetRollWaves(wi, limit, SheetRollExposureTravel(clock.x, stepped.x, 0u, rollSamples));
                    window = roll.y;
                    [branch] if (rollSamples > 1u) roll.x += SheetRollWaves(wi, limit, SheetRollExposureTravel(clock.x, stepped.x, 1u, rollSamples)).x;
                    waves = roll.x / (float)rollSamples;
                    [branch] if (drawRipple && window > 0.0f) waves += SheetRippleWaves(wi, limit, window);
                }
                [branch] if (drawCraters) {
                    // Each of the 2 x 2 nearest impact sites decides from the turbidity at its own centre (the sheet cell holding it), the
                    // same for every pixel it reaches: a crater is whole or not (the review's RV3-4).
                    float2 base = SheetImpactBase(wi.g);
                    float4 siteTurb;
                    [unroll] for (int k = 0; k < 4; ++k) {
                        float2 centre = (base + float2((float)(k & 1), (float)(k >> 1)) + 0.5f) * kSheetImpactCellMm; // mm, glass frame
                        float2 at = float2(centre.x / (1000.0f * C.glass.x) + 0.5f, 1.0f - centre.y / (1000.0f * C.glass.y));
                        int2 cell = clamp(int2(floor(at * float2(sw, sh))), int2(0, 0), int2(sw, sh) - 1);
                        siteTurb[k] = g_sheet.Load(int3(cell, 0)).w;
                    }
                    if (any(siteTurb > kSheetImpactFrom))
                        waves += impactScale * ampImpact * SheetImpacts(wi.g, stepped.z, stepped.w, siteTurb, SheetImpactExposureSamples(stepped.w), kSheetImpactSalt);
                }
                waves *= open;
            }
            // What the surface cannot carry: the churn of the impacts (the turbidity), the air's short ripples and the drawn ripples the
            // frame does not show - the sheet's sub-texel roughness, which the composite turns into a spread of refracted directions.
            rough = SheetRoughness(SheetChurnSlope(turbidity, ampImpact), SheetFlowSlope(hb, s0.shear, d), SheetRippleFadedSlope(rippleRaw, rippleShown, window));
            sheetMm = cs * (hb + rim + waves);
            // Its core is the whole sheet with the distance to its contact line in it (common/sheet_surface.hlsli SheetLineCode, 0.5 at
            // the line and over): the composite's edge softness, which fades a drop's rim into the glass, leaves the sheet unfeathered (its
            // first 1.5 mm feathered to half was the review's V7), and draws the line's dark and bright bands in screen space from it
            // (R3S-5) where the water ends with a slope (SheetLineReach: none across a sheet drained flat to h_e).
            core = cs * SheetLineCode(SheetLineReach(d, slope));
        }
    }
    // Output (plan 5.2.5): the sheet's surface inside its contact line; it counts as water there, a body with the composite's 15 mm lens
    // radius (its own curvature takes over once resolved) and over it its sub-texel roughness (SheetLensCode), no feather at its edge.
    float body = max(sheet, cs);
    float radius = aMm * cover + (kSheetLensMm * body + (SheetLensCode(rough) - kSheetLensMm) * cs) * (1.0f - cover);
    return float4(h * cover + raw.w + sheetMm, max(cover, body), radius,
                  max(max(saturate(1.0f - s) * cover, sheet), core)); // w: depth into the body (edge softness)
}
