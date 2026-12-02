// Round 11 of the reference water (src/simulation/micro_rain.h): the drops' birth sizes by the rain's rate and what the rain brings a
// pane's micro map, from the rain model's own spectrum.

#include <cmath>

#include "common/fxw_micro.hlsli"
#include "simulation/micro_rain.h"
#include "simulation/rain_model.h"
#include "test_framework.h"

using namespace rr;
using namespace rr::sim;

namespace {

ImpactStats Level(double rate) {
    ImpactInputs ii;
    ii.rainRateMmH = rate;
    ii.glassNormal = Vec3{0.0, 1.0, 0.0};
    ii.glassTangentU = Vec3{1.0, 0.0, 0.0};
    ii.glassTangentV = Vec3{0.0, 0.0, -1.0};
    ii.turbulence = 0.0;
    return ComputeImpactStats(ii);
}

// A truck's windshield 10 degrees from upright, at `kmh` in still air (the vehicle faces -z), the turbulence OnPresent gives it.
ImpactStats Windshield(double rate, double kmh) {
    const double rake = 10.0 * kPi / 180.0;
    ImpactInputs ii;
    ii.rainRateMmH = rate;
    ii.windAndVehicleAir = Vec3{0.0, 0.0, kmh / 3.6};
    ii.glassNormal = Vec3{0.0, std::sin(rake), -std::cos(rake)};
    ii.glassTangentU = Vec3{1.0, 0.0, 0.0};
    ii.glassTangentV = Vec3{0.0, std::cos(rake), std::sin(rake)};
    ii.turbulence = 0.5 + 0.03 * kmh / 3.6;
    return ComputeImpactStats(ii);
}

MicroRainArgs Args(const ImpactStats& pane, const ImpactStats& level) {
    MicroRainArgs a;
    a.pane = &pane;
    a.level = &level;
    a.area = 2.3 * 1.05;
    a.candidates = 200.0;
    return a;
}

} // namespace

RR_TEST(MicroRain_ModerateRainKeepsTheUniformDraw) {
    const ImpactStats ref = Level(7.5);
    const auto t = BirthSizeTable(ref, ref);
    // Below the 98th percentile the table is 0.9 u: the draw the look was fitted at (rounds 1-10).
    for (int i = 0; i < kBirthSizeEntries; ++i) {
        const double u = hlsl::FxBirthU(static_cast<hlsl::uint>(i));
        if (u < 0.98) RR_CHECK_NEAR(t[static_cast<size_t>(i)], 0.9 * u, 0.02);
    }
    RR_CHECK_NEAR(BirthSizeMean(t), 0.45, 0.015);
    // ... and above it a short tail of the physically large drops, at most kFxSizeMost.
    RR_CHECK(t[15] > 1.2f && t[15] <= 1.8f + 1e-6f);
    RR_CHECK_RANGE(ImpactQuantile(ref, 0.98), 2.2, 2.6);
    // With no rain the uniform draw.
    const auto none = BirthSizeTable(ImpactStats{}, ref);
    RR_CHECK_NEAR(none[8], 0.9 * hlsl::FxBirthU(8u), 1e-6);
}

RR_TEST(MicroRain_DrizzleIsFineDropsAndAStormAddsLargeOnes) {
    const ImpactStats ref = Level(7.5);
    const auto drizzle = BirthSizeTable(Level(0.5), ref);
    const auto light = BirthSizeTable(Level(2.5), ref);
    const auto heavy = BirthSizeTable(Level(20.0), ref);
    const auto storm = BirthSizeTable(Level(60.0), ref);
    for (const auto* t : {&drizzle, &light, &heavy, &storm})
        for (int i = 1; i < kBirthSizeEntries; ++i) RR_CHECK((*t)[static_cast<size_t>(i)] >= (*t)[static_cast<size_t>(i - 1)]);
    // The design's numbers (round11_design.md 2.2): drizzle's mean about a quarter, more than half of its drops under 0.25, almost none
    // of the size that frees itself upright (0.69); a storm's mean near 0.6, its 1 % largest from 1.5 up.
    RR_CHECK_RANGE(BirthSizeMean(drizzle), 0.23, 0.28);
    RR_CHECK(BirthSizeAt(drizzle, 0.5) < 0.25);
    RR_CHECK(BirthSizeAt(drizzle, 0.96) < 0.69);
    RR_CHECK_RANGE(BirthSizeMean(storm), 0.55, 0.63);
    RR_CHECK(BirthSizeAt(storm, 0.99) >= 1.5);
    RR_CHECK(BirthSizeAt(storm, 0.94) > 0.9);
    // In between in order.
    RR_CHECK(BirthSizeMean(drizzle) < BirthSizeMean(light) && BirthSizeMean(light) < 0.45 && BirthSizeMean(heavy) > 0.46 &&
             BirthSizeMean(heavy) < BirthSizeMean(storm));
}

RR_TEST(MicroRain_ParkedTheDropletsLandAndStay) {
    const ImpactStats level = Level(7.5);
    const ImpactStats parked = Windshield(7.5, 0.0);
    MicroRainArgs a = Args(parked, level);
    const MicroRainInputs m = ComputeMicroRain(a);
    // Parked nothing splashes and the undrawn impacts barely touch the glass: the droplets build up.
    RR_CHECK(m.depositRate > 0.0);
    RR_CHECK(m.wet < 0.05);
    RR_CHECK(m.overrunRate < 0.01);
    RR_CHECK_RANGE(m.radiusMm, 0.3, 0.55);
    // Drying: tau 90 s at the default Evaporation in rain.
    RR_CHECK_NEAR(m.decayRate, 1.0 / 90.0, 1e-4);
    // Equilibrium on dry glass at the defaults a few per cent (the classic's 6 %), at the user's settings (x6) near a third.
    const double eq = m.depositRate / (m.depositRate + m.decayRate);
    RR_CHECK_RANGE(eq, 0.02, 0.15);
    a.smallDroplets = 2.0;
    a.dropDensity = 3.0;
    const MicroRainInputs user = ComputeMicroRain(a);
    RR_CHECK_NEAR(user.depositRate, 6.0 * m.depositRate, 1e-12); // (linear in both, as the classic)
    RR_CHECK_RANGE(user.depositRate / (user.depositRate + user.decayRate), 0.15, 0.45);
}

RR_TEST(MicroRain_AtSpeedTheUndrawnImpactsKeepTheGlassWet) {
    const ImpactStats level = Level(7.5);
    const ImpactStats road = Windshield(7.5, 90.0);
    const MicroRainInputs m = ComputeMicroRain(Args(road, level));
    RR_CHECK(m.splashShare > 0.8);
    RR_CHECK(m.wet >= 0.9);
    RR_CHECK(m.overrunRate > 0.3);
    // ... and a drying trail does not bead where the lamellae keep the glass wet.
    RR_CHECK(m.beadGain < 0.1 * 0.9);
    RR_CHECK(ComputeMicroRain(Args(Windshield(7.5, 0.0), level)).beadGain > 0.85 * 0.9);
    // The air over the glass dries them faster (the classic's drops' 1 + 0.15 sqrt|air|): 1.75 times at 90 km/h.
    MicroRainArgs windy = Args(road, level);
    windy.airSpeed = 25.0;
    RR_CHECK_NEAR(ComputeMicroRain(windy).decayRate / m.decayRate, 1.75, 1e-9);
    // Drizzle at speed: little splashes - a speckle can build between the tracks.
    const ImpactStats drizzleLevel = Level(0.5);
    const ImpactStats drizzle = Windshield(0.5, 90.0);
    const MicroRainInputs d = ComputeMicroRain(Args(drizzle, drizzleLevel));
    RR_CHECK(d.depositRate > m.depositRate * 0.3);
    RR_CHECK(d.wet < m.wet);
}

RR_TEST(MicroRain_NoneUnderARoofNorWithTheSettingsOff) {
    const ImpactStats level = Level(7.5);
    const ImpactStats parked = Windshield(7.5, 0.0);
    MicroRainArgs a = Args(parked, level);
    a.open = 0.0;
    const MicroRainInputs roof = ComputeMicroRain(a);
    RR_CHECK_NEAR(roof.depositRate, 0.0, 1e-15);
    RR_CHECK_NEAR(roof.overrunRate, 0.0, 1e-15);
    RR_CHECK_NEAR(roof.coarsenRate, 0.0, 1e-15);
    a.open = 1.0;
    a.smallDroplets = 0.0;
    a.trailDroplets = 0.0;
    const MicroRainInputs off = ComputeMicroRain(a);
    RR_CHECK_NEAR(off.depositRate, 0.0, 1e-15);
    RR_CHECK_NEAR(off.beadGain, 0.0, 1e-15);
    a.trailDroplets = 0.5;
    RR_CHECK_NEAR(ComputeMicroRain(a).beadRadiusMm, 0.225, 1e-9);
    // After the rain the air dries: Evaporation and humidity speed the drying.
    a.humidity = 0.65;
    RR_CHECK_NEAR(ComputeMicroRain(a).decayRate, 7.0 / 90.0, 1e-4);
}

RR_TEST(MicroRain_TheStormFloorBringsSmallDropsToShelteredGlass) {
    // A windshield with the wind from behind (in the cab's wake) takes little rain; the storm's floor (round 8) gives it at least that share
    // of level glass's small drops as well.
    const ImpactStats level = Level(60.0);
    ImpactInputs ii;
    ii.rainRateMmH = 60.0;
    ii.windAndVehicleAir = Vec3{0.0, 0.0, -4.0}; // (air going forward: the windshield's lee)
    ii.glassNormal = Vec3{0.0, 0.17, -0.985};
    ii.glassTangentU = Vec3{1.0, 0.0, 0.0};
    ii.glassTangentV = Vec3{0.0, 0.985, 0.17};
    ii.turbulence = 0.5;
    const ImpactStats lee = ComputeImpactStats(ii);
    MicroRainArgs a = Args(lee, level);
    const double without = ComputeMicroRain(a).depositRate;
    a.floor = 0.6;
    const double with = ComputeMicroRain(a).depositRate;
    RR_CHECK(with > without);
    RR_CHECK(with >= 3.0 * 0.6 * level.microAreaFlux * 0.999);
}

RR_TEST(MicroRain_AFlooredDoorWindowInAStormKeepsItsDroplets) {
    // The round's review (finding 2): the floor's particles land as the pane's own do - a parked door window's soft, sideways impacts,
    // more of them -, not as on level glass, whose splashing lamellae kept every floored pane wet and its droplets gone in heavy rain.
    const ImpactStats level = Level(60.0);
    ImpactInputs ii;
    ii.rainRateMmH = 60.0;
    ii.glassNormal = Vec3{1.0, 0.0, 0.0}; // (upright, facing the side: the rain reaches it only through the eddies)
    ii.glassTangentU = Vec3{0.0, 0.0, -1.0};
    ii.glassTangentV = Vec3{0.0, 1.0, 0.0};
    ii.turbulence = 0.5;
    const ImpactStats door = ComputeImpactStats(ii);
    RR_CHECK(door.particleRate > 0.0 && 0.6 * level.particleRate > door.particleRate); // (floored)
    MicroRainArgs a = Args(door, level);
    a.area = 1.0 * 0.8;
    a.floor = 0.6;
    const MicroRainInputs m = ComputeMicroRain(a);
    RR_CHECK(m.wet < 0.1);
    RR_CHECK(m.splashShare < 0.2);
    RR_CHECK(m.beadGain > 0.8);
    const double eq = m.depositRate / (m.depositRate + m.decayRate + m.overrunRate);
    RR_CHECK(eq > 0.03);
    // ... and level glass itself in the same storm splashes: its lamellae keep it wet (its own impacts, not a floor's).
    const MicroRainInputs roof = ComputeMicroRain(Args(level, level));
    RR_CHECK(roof.splashShare > 0.5);
    RR_CHECK(roof.wet > m.wet);
}
