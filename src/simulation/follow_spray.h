#pragma once
// The water the vehicle AHEAD lifts off the road and throws onto my glass (2026-11-17, the user: "o spray afetando o vidro, dependendo
// do tamanho, velocidade e proximidade do veículo a frente, tendo uma opção de ligar e desligar nos gráficos"). The study and the physics
// behind every number: the design notes (from the session notes spray_study.md / spray_physics.md section 6). Pure functions,
// no graphics: tests/test_follow_spray.cpp.
//
// Its tyres sweep the water off the wheel tracks; a share of it rises - more the faster it goes ((v/25)^2, none under some 30 km/h) - into
// a cloud behind it as wide as its body and as high as its wake. Following at a gap, my glass meets that cloud aged tau = x / (0.85 v):
// spread wider and higher, its drops settling out by their size. The glass collects each size by its Stokes number against the air that
// carries the cloud around the cab: a truck's windshield takes few of the 50 um mist, most of the 150 um drops and nearly all the 0.25-1 mm
// ones. So the glass is wetted by the medium and the coarse drops; the visible mist passes round the cab (and stays the game's: no haze
// here). Three bins at the source: 50 um (15 %), 150 um (45 %), coarse 0.5 mm x 25 / v (40 %). Behind a semi at 90 km/h with a 1 s gap and
// 0.5 mm of water in the tracks: about 19 um/s on a truck's windshield, as much as a heavy rain's own [calculated; the absolute level is
// uncertain by about x3, the shapes - speed, distance, sizes, the wind's drift - are firm].

#include <vector>

namespace rr::sim {

enum class LeadKind : int { Car = 0, Van, Bus, Semi }; // (Bus: a coach or a rigid truck)
inline constexpr int kLeadKinds = 4;
const char* ToString(LeadKind kind);

struct LeadClassData {
    double emission; // K: the airborne water against a car's (wheel tracks, tyres, the body's wake)
    double width;    // B (m): the cloud's width at the start
    double height;   // H (m): its height at the start (the wake's)
};
LeadClassData LeadClassOf(LeadKind kind);

// A vehicle ahead, in my vehicle's frame.
struct LeadVehicle {
    LeadKind kind = LeadKind::Semi;
    double gap = 25.0;     // m from its rear to my windshield (> 0; alongside or behind it throws no plume at me)
    double speed = 25.0;   // m/s over the ground
    double lateral = 0.0;  // m: its centre line from mine, + to my right
    double weight = 1.0;   // 0..1: the host's fade in and out
};

// The glass band the cloud is averaged over (m above the road) and the glass's own length for the collection (L_g: 0.8 m a truck's, 0.5 m a car's).
struct GlassBand {
    double zLow = 1.7;
    double zHigh = 2.9;
    double length = 0.8;
};

struct FollowSprayArgs {
    double mySpeed = 25.0;     // m/s
    double roadWaterMm = 0.5;  // h_avail: the water in the wheel tracks the tyres can lift (mm): 1.5 x the film + a quarter of the texture's
    double crosswind = 0.0;    // m/s of wind across my way, + toward my right (it drifts the cloud)
    double strength = 1.0;     // [Visual] VehicleSpray, 0..2 (0: nothing)
    GlassBand glass;
};

inline constexpr int kSprayBins = 3; // fine, medium, coarse

// The cloud at my windshield from the vehicles ahead: the flux each bin brings to glass facing it squarely, on the cloud's axis and below
// its top (um/s = g/m^2 s), and where that holds: the profile over the glass is the host's (SprayHeightShare, SprayLateralShare).
struct FollowSpray {
    double flux[kSprayBins] = {0.0, 0.0, 0.0}; // um/s, Zp = 1 and on the axis
    double diameterUm[kSprayBins] = {50.0, 150.0, 500.0}; // the bins' drops (the coarse one by the lead's speed)
    double cloudTop = 0.0;    // m above the road: full below, falling over a quarter of it above (Zp)
    double axis = 0.0;        // m across my way where the cloud's centre passes (+ right): its lateral + the wind's drift
    double sigma = 1.0;       // m: the cloud's lateral spread
    double tau = 0.0;         // s: its age at my glass
    double relativeAir = 0.0; // m/s: the air carrying it into my glass (my speed less the wake's)
    LeadKind kind = LeadKind::Semi; // the vehicle that dominates
    double leadGap = 0.0, leadSpeed = 0.0; // (its gap and speed, for the logs)
    bool active = false;      // some water arrives
    double Total() const { return flux[0] + flux[1] + flux[2]; }
};

// The share of the cloud at a height z (m) under a cloud top hc (the formula's Zp).
double SprayHeightShare(double z, double cloudTop);
// Its mean over a band zLow..zHigh (m).
double SprayHeightMean(double zLow, double zHigh, double cloudTop);
// The share across: at `across` m from my way's centre line, against the axis (1 on it).
double SprayLateralShare(double across, double axis, double sigma);
// The flux a glass band takes (um/s, all bins): flux on the axis x the band's mean height share x the lateral share at `across`.
double SprayOnBand(const FollowSpray& s, const GlassBand& band, double across);

// The terminal velocity of a drop (m/s, d in m: Stokes below 60 um, Gunn & Kinzer above).
double SprayTerminalVelocity(double diameterM);
// The share of the drops of diameter d (m) a glass of length L (m) collects against air at U (m/s): Langmuir's form, (Stk / (Stk + 0.25))^2.
double CollectionEfficiency(double diameterM, double airSpeed, double glassLength);

// The vehicles ahead summed (the one with the most water sets the profile).
FollowSpray EvaluateFollowSpray(const std::vector<LeadVehicle>& leads, const FollowSprayArgs& args);

// What reaches the reference water's micro map from the fine and medium bins (sim::MicroRainInputs' units: a second): the coverage spots
// lay - k = sum 1.5 q s^2 / d, s = 2.5 the spot over the drop (spray_physics.md 7.2) -, the spots' mean radius (mm) and the arrivals that
// coarsen them, given the fluxes the pane takes.
struct SprayMicro {
    double deposit = 0.0;  // a second
    double radiusMm = 0.2;
    double coarsen = 0.0;  // a second
};
SprayMicro SprayMicroRates(double fineUmS, double mediumUmS);

// The coarse bin's drops tried a second on a pane of `areaM2` taking `coarseUmS` (the reference water's particles stand for many real
// ones; kSprayCandidatesPerUm sets how many - fitted by the bench's pictures), and their birth size (the reference water's 0..1.2 scale).
inline constexpr double kSprayCandidatesPerUm = 45.0; // a second, per um/s and m2 [fitted, rain_lab follow_*]
double SprayCoarseCandidates(double coarseUmS, double areaM2);
double SprayCoarseSize(double diameterUm);

// A slow pulsing of the source, 0.5..1.5 (the lead's tyres meet ruts, puddles and patches: a steady flow reads false) - smooth noise of
// 1-3 s at time t (s).
double SprayPulse(double t, unsigned seed);

} // namespace rr::sim
