#pragma once
// Round 11 of the reference water (2026-11-16; shaders/common/fxw_micro.hlsli): what the rain gives the reference water's drops
// and its micro map, on the CPU (no D3D, unit-tested: tests/test_micro_rain.cpp).
//  - The drops' birth sizes by the rain's rate (part A): the rain model's own flux-weighted size spectrum (rain_model.h
//    ComputeImpactStats: Marshall-Palmer blended into drizzle) turned into the table CSFxEmit draws from - drizzle mostly fine drops,
//    a storm adding a tail of large ones -, mapped so that moderate rain (7.5 mm/h, where the look was fitted) keeps today's draw.
//  - The micro map's inputs per pane (part B): the pane's own flux of the drops too small to be drops (under the particles' 0.7 mm),
//    the splash's fine ejecta, the storm floor, the impacts the new look does not draw, the drying - the classic look's micro field
//    rules (spawner.cpp microDepositPerSec x kMistRate, fields.hlsl) on the reference water's quantities.

#include <array>

#include "simulation/rain_model.h"

namespace rr::sim {

inline constexpr int kBirthSizeEntries = 16; // hlsl::kFxSizeEntries

// The share of the rain's particle drops (D >= the split, flux-weighted as GenerateImpacts samples them) under diameter `d` (mm), and its
// inverse: uniform inside each bin, as SampleImpactDiameter draws.
double ImpactCdfAt(const ImpactStats& s, double d);
double ImpactQuantile(const ImpactStats& s, double u);
// The reference water's birth size (0..1.8) of a raindrop of diameter `d` mm: 0.9 x the reference rain's share under it up to its
// `tailFrom` quantile, then the physical slope of a 45 degree cap at the look's 1.48 x diameter gain (0.623 a mm), at most 1.8.
double BirthSizeOfDiameter(const ImpactStats& reference, double d, double tailFrom);
// The table CSFxEmit draws a birth size from: entry i at the share hlsl::FxBirthU(i) of `now`'s drops (the rain's rate on level glass),
// sized against `reference` (moderate rain on level glass). With no rain: the uniform draw (0.9 u).
std::array<float, kBirthSizeEntries> BirthSizeTable(const ImpactStats& now, const ImpactStats& reference, double tailFrom = 0.98);
// The size a pick u (0..1) takes from a table, as CSFxEmit draws it (before the speed factor), and the draw's mean.
double BirthSizeAt(const std::array<float, kBirthSizeEntries>& table, double u);
double BirthSizeMean(const std::array<float, kBirthSizeEntries>& table);
// The share of the draw under `size` (the logs: how many fine drops, how many large).
double BirthSizeShareUnder(const std::array<float, kBirthSizeEntries>& table, double size);

// The share of a pane's particle impacts that splash (the Mundo parameter of each bin's normal speed past kSplashThresholdK, weighted by
// the bins' flux): spawner.cpp's rule.
double SplashShare(const ImpactStats& s);

struct MicroRainArgs {
    const ImpactStats* pane = nullptr;  // this pane's impacts (ComputeImpactStats of its slope, speed, wind, wake)
    const ImpactStats* level = nullptr; // the same rain on level glass in still air
    double floor = 0.0;          // the storm floor: the least share of level glass's rain the pane takes (round 8)
    double smallDroplets = 1.0;  // [Rain] SmallDroplets (0..2)
    double dropDensity = 1.0;    // [Rain] DropDensity (0..3)
    double trailDroplets = 1.0;  // [Rain] TrailDroplets (0..1)
    double evaporation = 0.15;   // [Rain] Evaporation (0..1)
    double humidity = 0.95;      // the air's (0.95 in rain, falling to 0.65 over ten minutes after it)
    double airSpeed = 0.0;       // m/s of the air relative to the cab (the wind and the speed): it dries them faster
    double open = 1.0;           // 1 - the cover (a roof, a tunnel)
    double candidates = 0.0;     // the reference water's drops tried a second on the pane
    double fineShare = 0.0;      // of them, the fine drops'
    double area = 1.0;           // m2 of the pane
    // (bench knobs, RR_FX_TUNE: mgain, filmlife, bead, beadr, overrun)
    double gain = 3.0;           // the classic's kMistRate
    double filmLife = 20.0;      // s: how long a splashing lamella's film keeps its glass wet
    double beadGain = 0.9;
    double beadRadius = 0.45;    // mm at TrailDroplets 1
    bool overrun = true;
};

struct MicroRainInputs {
    double depositRate = 0.0;  // a second: coverage laid on open glass (shaders FxMicroRates::deposit)
    double radiusMm = 0.4;     // mm: the new droplets' mean radius
    double coarsenRate = 0.0;  // a second: the physical arrivals' share of the glass
    double overrunRate = 0.0;  // a second: the undrawn impacts' footprints and lamellae
    double wet = 0.0;          // 0..1: the share of the glass a splashing lamella's film keeps wet
    double beadGain = 0.0;
    double beadRadiusMm = 0.45;
    double decayRate = 0.0;    // a second, at a radius of 0.42 mm
    double splashShare = 0.0;  // (the log, the tests: the particle impacts that splash)
    double represented = 0.0;  // (the share of the physical particle impacts the new look draws)
};

MicroRainInputs ComputeMicroRain(const MicroRainArgs& a);

} // namespace rr::sim
