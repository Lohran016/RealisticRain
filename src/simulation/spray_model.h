#pragma once
// The water a vehicle passing the other way throws at the cab in rain (the design notes). Its tyres sweep
// the water off the wheel tracks (tyre width x water depth x speed); about a percent of it rises as a fine mist (Sauter
// diameter ~40 um) that the vehicle's wake carries behind it in a cloud metres high, and some 15 % is thrown off as large
// ballistic drops (median ~1.2 mm) near the wheels. My cab, passing it, drives through the mist cloud beside its body and in
// its trail - at my speed plus the speed the air of the trail still has - and catches the splash where the gap is narrow;
// the bow pressure of a large vehicle pushes a gust across the glass. Numbers marked [meta] in the study are this project's
// estimates: the literature gives the mechanisms and their scaling, few values.
// Pure functions and small state, no graphics: tests/test_spray_model.cpp.

#include <vector>

#include "simulation/rain_model.h"
#include "utils/vec.h"

namespace rr::sim {

enum class VehicleKind : int { Car = 0, Van, Bus, Truck };
inline constexpr int kVehicleKinds = 4;
const char* ToString(VehicleKind kind);

struct VehicleClass {
    double length;     // m
    double width;      // m
    double height;     // m
    double tyreWidth;  // m of tread per wheel track
    double wetTracks;  // wheel tracks that meet water first (a tractor and trailer: 6; the axles behind follow in them)
    double openArches; // airborne share against a car's open wheel arches (1): a truck's mudflaps and skirts hold some back
};
VehicleClass ClassOf(VehicleKind kind);
// The kind from the height it shows above the road (m): a truck or bus stands over 2.7 m, a van over 1.9 m.
VehicleKind KindFromHeight(double heightM);

// The water on the road in the wheel tracks (mm). Gallaway's film above the texture (dense asphalt, texture depth 0.7 mm,
// drainage path 5 m, crossfall 2.5 %) builds and drains over minutes; the texture itself fills first, and the tracks
// (slight ruts) hold half again as much plus a tenth of the texture's water. It is the road around the truck, not a memory of
// the truck's own spot: a cover (a bridge, a tunnel) is the caller's, taken off the depth while it lasts.
class RoadWater {
public:
    static double GallawayMm(double rainRateMmH); // steady film above the texture
    void Step(double dt, double rainRateMmH);
    void Reset(double rainRateMmH); // straight to the steady state (a save loaded in the rain)
    // The texture's water is held by the asphalt: the tyres throw little of it (spray is near nil below 20-30 mm/h).
    double TrackDepthMm() const { return 1.5 * film_ + 0.1 * kTextureMm * texture_; }
    double FilmMm() const { return film_; }
    double TextureFill() const { return texture_; }
    static constexpr double kTextureMm = 0.7;

private:
    double film_ = 0.0;    // mm above the texture
    double texture_ = 0.0; // 0..1 of the texture filled
};

// Mist collected by the glass against the air that carries it around the cab: Stokes number 0.14 at 40 um, 33 m/s, 1.2 m
// [derived, plan 6.1]. The sheet's deposit applies it to the mist (the splash drops are caught whole).
inline constexpr double kMistCollection = 0.2;
// A slap: a bolus of road water thrown sideways by a close passing wheel on a deep road (plan 6.3).
inline constexpr int kMaxSlapsPerPass = 2;
inline constexpr int kMaxSlapsPerFrame = 4;
inline constexpr double kSlapMinMl = 5.0, kSlapMaxMl = 15.0;
// The turbidity (the air impacts entrain in the water, shaders/common/sheet_deposit.hlsli SprayTurbidity) a slap adds where it lands,
// and the rate at which the splash's flux churns clear water (1/s): dw/dt = (1 - w) SprayTurbiditySource(F_splash) - w /
// kTurbidityDecaySeconds. The mist adds water, not air.
inline constexpr double kSlapTurbidity = 0.6;
inline constexpr double kTurbidityDecaySeconds = 0.2;
double SprayTurbiditySource(double splashUmPerSecond); // 1/s: F / kSprayTurbidDepthUm (20 um)

// A vehicle passing the cab the other way.
struct OncomingPass {
    VehicleKind kind = VehicleKind::Car;
    double start = 0.0;      // s: when its front reaches my windshield
    double theirSpeed = 0.0; // m/s over the ground
    double gap = 2.0;        // m between the sides of the two bodies (> 0)
    int side = -1;           // -1 it passes on my left (right-hand traffic), +1 on my right
    int id = 0;              // stable while the pass lives: the track it came from; a test's vehicle has its own negative id
    unsigned seed = 0;       // the pass's own random seed (the deposit's pattern, its slaps); 0: taken from id and start
    bool synthetic = false;  // from a test command, not seen in the depth
};

// hash(id, start): start is taken to the millisecond. Never 0.
unsigned PassSeed(int id, double start);
// The seed the model uses for a pass: its own, or PassSeed(id, start) while it has none.
unsigned SeedOf(const OncomingPass& pass);
// When the pass's first water reaches the glass (s): its bow's mist, 3 m before the front.
double PassOnset(const OncomingPass& pass, double mySpeed);

// A slap of road water on the glass: the model says when, how much and from which axle; the host places it.
struct SprayWaterSlap {
    double volumeMl = 0.0; // 5-15
    double time = 0.0;     // s: when the axle passes the windshield
    int axle = 0;          // index in the vehicle's axles, front first
    int passId = 0;
    unsigned seed = 0;     // the pass's seed: placement and shape are the host's to draw from hash(seed, axle)
};

struct SprayAtCab {
    double mistLwc = 0.0;   // g/m^3 of the fine spray at my windshield (before the glass collects kMistCollection of it)
    double splashLwc = 0.0; // g/m^3 of the splash drops there
    Vec3 mistAir;           // the mist's velocity relative to my vehicle (vehicle space, m/s)
    Vec3 splashVelocity;    // the splash drops' velocity relative to my vehicle
    Vec3 gust;              // the passing vehicle's air pulse, added to the air at the glass (vehicle space, m/s)
    int side = 0;           // where the water comes from: -1 left, +1 right, 0 none
    // What the sheet's deposit needs, of the pass that dominates now (the one that sets `side`):
    double sweepSpeed = 0.0;    // m/s: lateral speed of the hit across the glass (flux-weighted |x| of the two velocities)
    double onset = 0.0;         // s: PassOnset of that pass (its first nonzero dose); 0 with no pass
    unsigned passSeed = 0;      // that pass's seed
    int passId = 0;
    // The momentum the water brings: the stress (Pa) a surface facing the flow takes, 1e-3 x sum LWC |v| v over the parts (mist
    // x kMistCollection). The host projects it on each pane: tau = rho F v_t (plan 6.5).
    Vec3 momentum;
    // The flux the glass facing the flow collects (um/s = g/m^2 s), and the turbidity rate its splash part feeds (plan 6.6; 1/s).
    double fluxUmPerSecond = 0.0;
    double turbiditySource = 0.0;
    // This frame's slaps (EvaluateSpray with a frame time only).
    SprayWaterSlap slaps[kMaxSlapsPerFrame];
    int slapCount = 0;
};

struct SprayTuning {
    double fineShare = 0.008;    // of the swept water rising as mist at 22 m/s [research 3.2: 0.01], growing with v^2.5
    double splashShare = 0.15;   // thrown as ballistic drops at 22 m/s, growing with v
    double splashReach = 0.012;  // of the splash still dense at my windshield's height across the gap [meta, set on rain_lab]
    double trailSeconds = 4.0;   // a truck's trail's mist decays over this age [research: 3-6 s], a car's in 2.7 s
    double windshieldHeight = 2.0; // m above the road, the lower half of a truck's windshield
    double farSideShield = 0.3;  // of the far wheel track's splash that the body lets through [plan 6.3, review L8]
    double gustRange = 2.0;      // m: the air pulse falls as exp(-gap / gustRange) [review L7]
};

// Drop size distributions of the two parts, exponential, scaled to a liquid water content (g/m^3).
DropSizeDistribution MistDsd(double lwc);
DropSizeDistribution SplashDsd(double lwc);

// Everything the passes do to the cab over the frame (t - dt, t] (my speed and the water in the wheel tracks now; strength: the
// user's TrafficSpray, 0..2). The axles' splash pulses and the air pulse are averaged over the frame (erf), so a slow frame
// does not miss an axle; dt = 0 samples the instant t and gives no slaps. Each slap fires in the one frame that holds its
// axle's passing; the pass's start moves a little as the traffic tracker refines it, so a host that must not lay one twice
// remembers (passId, axle).
SprayAtCab EvaluateSpray(const std::vector<OncomingPass>& passes, double t, double mySpeed, double trackDepthMm, double strength,
                         const SprayTuning& tuning = {}, double dt = 0.0);

// When a pass is over and can be forgotten (s after its start).
double PassDuration(const OncomingPass& pass, double mySpeed, const SprayTuning& tuning = {});

// ---- the hit: what the spray lays on a pane of glass (plan 6.1-6.5; the shader side is shaders/common/sheet_deposit.hlsli)
// Routing, one destination per part of the water: the mist the glass collects (kMistCollection of it: most follows the air around
// the cab) and every splash drop go to the water sheet as one flux; the splash drops within their particle budget also land as
// impact sheets (the host's GenerateImpacts, at their own dose: at most 1/G of the sheet's splash water counted twice); the rest of
// the splash is in the flux, not the film.
//
// The dose gain G: the sheet's flux is G times what the glass collects in the model. The model's pass of rain_lab's spray_truck_80
// (heavy rain, 80 + 80 km/h, 1.15 m between the bodies, the 0.55 mm a steady 31 mm/h leaves in the wheel tracks) lays about 5 um
// over the windshield at G = 1, the literature's doses are 9-20 g/m^2 (the design notes), drivers describe a wall
// of water. G is set on rain_lab so that the pass lays 0.10-0.15 mm on average over the windshield, about 0.2 mm over its near half:
// a deliberate stylisation [calibrated, rain_lab]. The dose follows the road's water: a road only texture-wet (0.07 mm: light rain,
// or the first minute of heavy rain) gives an eighth of it.
inline constexpr double kSprayDoseGain = 27.0;

struct SprayOnPane {
    double fluxUmPerSecond = 0.0;   // what the pane collects, its mean over the glass (um/s = g/m^2 s, the gain in)
    double mistUmPerSecond = 0.0;   // the mist's part of it ...
    double splashUmPerSecond = 0.0; // ... and the splash's
    Vec2 way;                       // the water's velocity along the glass, flux-weighted over the parts (m/s; glass u, v)
    Vec2 splashWay;                 // the splash's alone (the slaps are thrown with it)
    double sweepSpeed = 0.0;        // m/s: how fast the hit crosses the glass from its near edge (flux-weighted |u| of the parts)
    Vec2 shear;                     // Pa (glass u, v): rho_w F v_t, the momentum of the water arriving, at most kSheetSprayShearCap
};
// mistAir, splashVel: the spray's velocities relative to the cab in the pane's space; n the glass's outward normal, u and v its
// axes (unit); gusts: the extra speed into the glass the turbulence gives where the pane faces the spray (m/s).
SprayOnPane SprayOnGlass(const SprayAtCab& spray, Vec3 mistAir, Vec3 splashVel, Vec3 n, Vec3 u, Vec3 v, double gusts,
                         double gain = kSprayDoseGain);

// A slap placed on a pane (plan 6.3): an ellipse 0.30-0.50 m long (longer the more water), 1.5-2 times as long as wide along the
// splash's way, its centre in the upper half of the near half (kept on the glass where it fits), all drawn from hash(seed, axle);
// its depth inside follows from its volume over its shape (common/sheet_deposit.hlsli SpraySlapShape: the rim and the torn edge),
// 0.05-0.20 mm.
struct SlapOnGlass {
    Vec2 centre;               // glass space (m): u from the centre line, v up from the bottom edge
    Vec2 dir;                  // its way along the glass (unit)
    double along = 0.0;        // semi-axes (m)
    double across = 0.0;
    double depthMm = 0.0;      // inside
    double volumeMl = 0.0;
    unsigned seed = 0;         // its torn edge
};
// width, height: the pane (m); nearSide -1 left, +1 right (0: the slap is not placed, depthMm 0); splashWay: the splash's velocity
// along the glass (SprayOnPane); cellM: the sheet's cell size (m), which the edge's coverage follows.
SlapOnGlass PlaceSlap(const SprayWaterSlap& slap, double width, double height, int nearSide, Vec2 splashWay, double cellM);

} // namespace rr::sim
