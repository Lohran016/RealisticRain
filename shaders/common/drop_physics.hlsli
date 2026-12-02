#ifndef RR_DROP_PHYSICS_HLSLI
#define RR_DROP_PHYSICS_HLSLI
// Physics of a single water drop sitting on / sliding along the windshield.
// Compiled by fxc for the GPU update pass AND by the C++ compiler for the CPU reference used in unit tests,
// so both sides always run the same equations.
//
// Glass space: u = metres to the right of the windshield centre line, v = metres up along the glass from its
// bottom edge. Forces in newtons, volumes in microlitres (1 uL = 1 mm^3 = 1e-9 m^3).
//
// Calibrated overdamped model (see docs/PHYSICS.md for sources):
//   F      = F_gravity + F_inertial + F_wind (+ extra)                   in-plane driving force
//   F_wind = c_w * rho_air * u_loc^2 * h * w   along the local airflow    (White & Schmucker 2021, c_w = k_s/14.5)
//   F_ret  = k_s * gamma * w * dcos * pin * (1 - g_rewet * wet) * (1 - vib)   (Furmidge retention, Li et al. 2023)
//   pinned drop starts when |F| > F_ret, a moving drop stops when |F| < r_dyn * F_ret      (Kaneda stick-slip)
//   U      = (|F| - r_dyn * F_ret) / (beta * w * eta)                    (kinetic drop friction, Li et al. 2023)
//   velocity relaxes toward U * F/|F| with time constant tau (~0.02 s); exact exponential -> any dt is stable.
// Airflow over a flat cab-over front is a bluff-body stagnation flow: speed grows from ~0 at the stagnation point
// to ~1.2x the relative air speed at the A-pillars/top edge (potential flow broadside onto a disc).
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

RR_CONST float kRhoWater = 998.0f;     // kg/m^3
RR_CONST float kEtaWater = 1.0e-3f;    // Pa s
RR_CONST float kCapillaryLength = 2.73e-3f; // m
RR_CONST float kPiF = 3.14159265f;
// Effective wetted width of a trail in contact radii: the trail splat (half width 0.8 a, smooth edge from 55 %)
// integrates to 1.24 a across, and the drop's deposit/sweep-up uses the same width so water is conserved.
RR_CONST float kTrailWidth = 1.24f;

struct DropForceParams {
    float2 gravity;          // m/s^2, gravity projected on the glass plane (includes truck pitch/roll)
    float2 inertial;         // m/s^2, pseudo-acceleration (-vehicle acceleration) projected on the glass
    float2 glassSize;        // (width, height) in metres, used to normalise positions for the airflow proxy
    float2 stagnation;       // stagnation point in normalised glass coords (x in [-1,1], y in [0,1])
    float2 faceExtent;       // (half-width, height above stagnation) of the cab face in normalised glass units
    float2 airTangential;    // m/s, tangential relative wind (crosswind, rake) that adds uniformly
    float airSpeed;          // m/s, head-on relative air speed (component into the glass, >= 0)
    float edgeSpeedMax;      // cap of the local/free-stream speed ratio at the edges (~1.2)
    float blFactor;          // boundary-layer factor applied to the local speed (0.5..1)
    float attachedBlend;     // 0 = flat cab front (stagnation), 1 = attached up-flow (steeply raked glass)
    float surfaceTension;    // N/m
    float retentionK;        // k_s (static retention coefficient)
    float hysteresis;        // cos(theta_receding) - cos(theta_advancing)
    float windDragK;         // c_w
    float frictionBeta;      // beta, kinetic friction constant (56..216 for water)
    float stopRatio;         // r_dyn, dynamic/static retention ratio
    float rewetGain;         // retention reduction on fully wet tracks
    float vibration;         // retention reduction from road/engine vibration (0..0.3)
    float contactAngle;      // radians, equilibrium angle used for the cap geometry
    float relaxTime;         // s, velocity relaxation time constant
    float maxSpeed;          // m/s, clamp
};

// ---- spherical-cap geometry
RR_FN float CapShapeFactor(float theta) {
    float c = cos(theta);
    float s = sin(theta);
    return (kPiF / 3.0f) * (2.0f - 3.0f * c + c * c * c) / (s * s * s);
}
// Contact radius in millimetres for a volume in microlitres.
RR_FN float ContactRadiusMm(float volumeUl, float theta) {
    return pow(abs(max(volumeUl, 0.0f) / CapShapeFactor(theta)), 1.0f / 3.0f);
}
// Apex height in millimetres, saturating at the puddle height 2 l_c sin(theta/2) for large drops.
RR_FN float CapHeightMm(float radiusMm, float theta) {
    return min(radiusMm * tan(0.5f * theta), 2.0f * kCapillaryLength * 1e3f * sin(0.5f * theta));
}

// ---- landing
// A drop spreads into a thin lamella in a millisecond or two and recoils as far as its contact line lets it: in reality less
// than one frame, a mark that is simply there. `duration` stretches the recoil over a few frames so that it reads. The
// contact angle alone carries it: through ContactRadiusMm the volume stays the same at every moment.
RR_CONST float kLamellaAngle = 0.087f; // rad, about 5 deg
RR_FN float LandingAngle(float theta, float age, float duration) {
    if (!(duration > 0.0f) || age >= duration) return theta;
    float t = max(age, 0.0f) / duration;
    return lerp(min(kLamellaAngle, theta), theta, t * t * (3.0f - 2.0f * t));
}

// ---- airflow proxy over the windshield (returns m/s, direction along the glass)
RR_FN float2 AirVelocityAt(float2 p, DropForceParams fp) {
    float2 n = float2(p.x / max(0.5f * fp.glassSize.x, 0.1f), p.y / max(fp.glassSize.y, 0.1f));
    float2 d = (n - fp.stagnation) / max(fp.faceExtent, float2(0.05f, 0.05f));
    float xi = length(d);
    float ratio = min(fp.edgeSpeedMax, (2.0f / kPiF) * xi / sqrt(max(1.0f - xi * xi, 1e-3f)));
    // Gradient of xi in metres: outward from the stagnation point.
    float2 g = float2(d.x / (max(fp.faceExtent.x, 0.05f) * max(0.5f * fp.glassSize.x, 0.1f)),
                      d.y / (max(fp.faceExtent.y, 0.05f) * max(fp.glassSize.y, 0.1f)));
    float gl = length(g);
    float2 dir = gl > 1e-6f ? g / gl : float2(0.0f, 1.0f);
    float2 stagnationFlow = dir * (fp.airSpeed * ratio);
    float2 attachedFlow = float2(0.0f, fp.airSpeed * 0.85f);
    return (lerp(stagnationFlow, attachedFlow, fp.attachedBlend) + fp.airTangential) * fp.blFactor;
}

struct DropStepInput {
    float2 position;   // m
    float2 velocity;   // m/s
    float volumeUl;    // uL
    float pinNoise;    // multiplicative retention variation of the glass at this point (1 +- noise)
    float wetness;     // 0 = dry glass, 1 = fully wet track under the drop
    float2 extraForce; // N (wiper push, capillary pull toward wet tracks, ...)
    bool sliding;      // drop state from the previous step
};

struct DropStepResult {
    float2 velocity;
    bool sliding;
    float drivingForce; // |F| in N (diagnostics)
    float retention;    // static retention F_ret in N (diagnostics)
};

RR_FN float RetentionForce(float aMm, float pinNoise, float wetness, DropForceParams fp) {
    float w = 2.0f * aMm * 1e-3f;
    return fp.retentionK * fp.surfaceTension * w * fp.hysteresis * max(pinNoise, 0.05f) *
           (1.0f - fp.rewetGain * saturate(wetness)) * (1.0f - fp.vibration);
}

RR_FN float2 DrivingForce(float2 position, float volumeUl, float aMm, float hMm, float2 extraForce, DropForceParams fp) {
    float mass = kRhoWater * volumeUl * 1e-9f;
    float2 air = AirVelocityAt(position, fp);
    float airSpeed = length(air);
    float2 wind = float2(0.0f, 0.0f);
    if (airSpeed > 1e-4f)
        wind = air * (fp.windDragK * 1.204f * airSpeed * (hMm * 1e-3f) * (2.0f * aMm * 1e-3f));
    return mass * (fp.gravity + fp.inertial) + wind + extraForce;
}

// ---- a drop the air loads before it lets go (the design notes 5.0, the reference video's streaks: at speed the drops
// are teardrops along the air's flow, at rest round beads). Until 2026-11-16 only a drop that already slid was drawn longer; one
// the air pushed against its hold stayed a round bead to the moment it ran. Its contact line gives first: the share of its hold
// (the static retention, with its pinning and wetness) the air's drag takes is its load, and from a fifth of the hold it leans
// downstream, to the stretch of a fast runner at nine tenths. Gravity is left out on purpose: a parked drop stays round.
RR_CONST float kAirStretchMax = 1.6f; // the most the air lengthens a held drop (the speed term's own cap)
RR_CONST float kAirLoadOnset = 0.2f;
RR_CONST float kAirLoadFull = 0.9f;
RR_FN float AirLoad(float2 position, float volumeUl, float retentionN, DropForceParams fp) {
    float aMm = ContactRadiusMm(volumeUl, fp.contactAngle);
    float hMm = CapHeightMm(aMm, fp.contactAngle);
    float airSpeed = length(AirVelocityAt(position, fp));
    float wind = fp.windDragK * 1.204f * airSpeed * airSpeed * (hMm * 1e-3f) * (2.0f * aMm * 1e-3f); // DrivingForce's wind term, N
    return wind / max(retentionN, 1e-12f);
}
RR_FN float AirLoadStretch(float load) { return 1.0f + kAirStretchMax * smoothstep(kAirLoadOnset, kAirLoadFull, load); }

// ---- the tail of a stretched drop, as it is drawn (shaders/splat.hlsl). The drawn body was an oval at most 3.7 radii long with
// a rear half only half as wide: no streak. The rear half is drawn `TailLength` times longer and tapers to a point.
RR_CONST float kTailGain = 1.25f;   // tail length (in the body's own half lengths) per unit of stretch above 1 ...
RR_CONST float kTailMax = 2.0f;     // ... to this
RR_CONST float kTailNarrow = 0.8f;  // how far the tail narrows toward its end (the body without a tail: 0.55)
RR_FN float TailLength(float stretch) { return min(kTailGain * max(stretch - 1.0f, 0.0f), kTailMax); }
// A point of the drop's own frame (x along its heading, 1 at the contact line ahead) taken back to the round body it is drawn
// from: behind the middle x is compressed by 1 + tail, then the width narrows by `narrow` times the teardrop share w, never under
// `floorW`. With tail 0, narrow 0.55 and floorW 0.2 this is the body as it was drawn until then.
RR_FN float2 TailWarp(float2 q, float tail, float w, float narrow, float floorW) {
    if (q.x < 0.0f) {
        q.x /= 1.0f + tail;
        q.y /= max(1.0f - w * saturate(-q.x) * narrow, floorW);
    }
    return q;
}

RR_FN DropStepResult StepDrop(DropStepInput d, DropForceParams fp, float dt) {
    DropStepResult r;
    float theta = fp.contactAngle;
    float aMm = ContactRadiusMm(d.volumeUl, theta);
    float hMm = CapHeightMm(aMm, theta);
    float2 force = DrivingForce(d.position, d.volumeUl, aMm, hMm, d.extraForce, fp);
    float f = length(force);
    float ret = RetentionForce(aMm, d.pinNoise, d.wetness, fp);
    r.drivingForce = f;
    r.retention = ret;

    bool sliding = d.sliding ? (f > fp.stopRatio * ret) : (f > ret);
    float2 target = float2(0.0f, 0.0f);
    if (sliding) {
        float w = 2.0f * aMm * 1e-3f;
        float u = (f - fp.stopRatio * ret) / max(fp.frictionBeta * w * kEtaWater, 1e-12f);
        u = min(u, fp.maxSpeed);
        target = force * (u / max(f, 1e-12f));
    }
    // Exact exponential relaxation: frame-rate independent and stable for any dt.
    float k = 1.0f - exp(-dt / max(fp.relaxTime, 1e-4f));
    float2 v = lerp(d.velocity, target, k);
    if (!sliding && length(v) < 1e-4f) v = float2(0.0f, 0.0f);
    r.velocity = v;
    r.sliding = sliding;
    return r;
}

// Hu & Larson (2002): dm/dt = -pi a D c_s (1 - RH)(0.27 theta^2 + 1.30). `rateScale` folds in vapour diffusivity,
// saturation density, humidity, forced convection and the user's drying speed; volume loss is in uL/s per mm of
// contact radius.
RR_FN float EvaporateVolume(float volumeUl, float theta, float ratePerMm, float dt) {
    float aMm = ContactRadiusMm(volumeUl, theta);
    float shape = 0.27f * theta * theta + 1.30f;
    return max(0.0f, volumeUl - ratePerMm * shape * aMm * dt);
}

RR_NAMESPACE_END

#endif
