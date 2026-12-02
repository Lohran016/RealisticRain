#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "common/sim_shared.hlsli"
#include "simulation/environment.h"
#include "simulation/glass_mapping.h"
#include "simulation/projection_finder.h"
#include "simulation/spawner.h"
#include "simulation/wind_model.h"
#include "simulation/wiper_model.h"

using namespace rr;
using namespace rr::sim;

// ---------------------------------------------------------------- environment / forces
RR_TEST(Env_ParkedFlatGravityOnly) {
    const GlassBasis b = MakeWindshieldBasis(10.0);
    MotionInputs in;
    const GlassForces f = ComputeGlassForces(in, b);
    RR_CHECK_NEAR(f.gravity.x, 0.0, 1e-9);
    RR_CHECK_NEAR(f.gravity.y, -9.81 * std::cos(10.0 * kPi / 180.0), 1e-6);
    RR_CHECK_NEAR(f.airSpeedNormal, 0.0, 1e-9);
}

RR_TEST(Env_HighwayHeadOnAir) {
    const GlassBasis b = MakeWindshieldBasis(10.0);
    MotionInputs in;
    in.velocity = {0.0, 0.0, -25.0}; // 90 km/h forward (-Z)
    const GlassForces f = ComputeGlassForces(in, b);
    RR_CHECK_NEAR(f.airSpeedNormal, 25.0 * std::cos(10.0 * kPi / 180.0), 1e-6);
    RR_CHECK(f.airTangential.y > 4.0);              // raked glass: part of the flow runs up the glass
    RR_CHECK_NEAR(f.airTangential.x, 0.0, 1e-9);
    RR_CHECK_NEAR(f.stagnationShiftX, 0.0, 1e-9);
}

RR_TEST(Env_CrosswindAndHeadingChangeRelativeFlow) {
    const GlassBasis b = MakeWindshieldBasis(10.0);
    WindModel wind;
    wind.Configure(10.0, 90.0, 0.0, 1); // 10 m/s from the east (air moves west, -X)
    MotionInputs in;
    in.windWorld = wind.Sample(0.0);
    RR_CHECK_NEAR(in.windWorld.x, -10.0, 1e-9);
    in.velocity = {0.0, 0.0, -20.0};
    // Truck heading north (heading 0): wind from the right -> air moves to the left, stagnation shifts right.
    GlassForces north = ComputeGlassForces(in, b);
    RR_CHECK(north.airTangential.x < -5.0);
    RR_CHECK(north.stagnationShiftX > 0.2);
    // Truck turned to head east (heading 0.75): the same wind is now a pure headwind.
    in.truckOrientation.heading = 0.75;
    GlassForces east = ComputeGlassForces(in, b);
    RR_CHECK_NEAR(east.airTangential.x, 0.0, 1e-6);
    RR_CHECK(east.airSpeedNormal > north.airSpeedNormal + 5.0);
}

RR_TEST(Env_PitchChangesGravityAndInertiaClamp) {
    const GlassBasis b = MakeWindshieldBasis(10.0);
    MotionInputs in;
    in.truckOrientation.pitch = 0.02; // nose up ~7 deg (uphill)
    const GlassForces up = ComputeGlassForces(in, b);
    RR_CHECK(std::fabs(up.gravity.y) < 9.81 * std::cos(10.0 * kPi / 180.0)); // glass leans further back: less gravity along it
    in.truckOrientation.pitch = 0.0;
    in.acceleration = {0.0, 0.0, 50.0}; // absurd spike (collision)
    const GlassForces spike = ComputeGlassForces(in, b);
    RR_CHECK(Length(spike.inertial) <= 8.0 + 1e-9);
}

// ---------------------------------------------------------------- wind
RR_TEST(Wind_StormShareOnlyInHeavyRain) {
    // Light and moderate rain keep the configured breeze; heavy rain brings part of the storm wind, a storm all of it.
    RR_CHECK_NEAR(WindModel::StormShare(0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(WindModel::StormShare(0.25), 0.0, 1e-12);
    RR_CHECK_NEAR(WindModel::StormShare(0.6), 0.0, 1e-12);
    RR_CHECK_NEAR(WindModel::StormShare(0.75), 0.140625, 1e-9);
    RR_CHECK_NEAR(WindModel::StormShare(1.0), 1.0, 1e-12);
    RR_CHECK(WindModel::StormShare(0.88) > WindModel::StormShare(0.75));
}

RR_TEST(Wind_GustsAreDeterministicAndBounded) {
    WindModel a, b;
    a.Configure(8.0, 200.0, 0.7, 42);
    b.Configure(8.0, 200.0, 0.7, 42);
    double minS = 1e9, maxS = 0;
    for (int i = 0; i < 2000; ++i) {
        const double t = i * 0.05;
        const Vec3 wa = a.Sample(t), wb = b.Sample(t);
        RR_CHECK_NEAR(wa.x, wb.x, 1e-12);
        const double s = Length(wa);
        minS = std::min(minS, s);
        maxS = std::max(maxS, s);
    }
    RR_CHECK(maxS > 9.0);    // gusts above the mean
    RR_CHECK(minS < 7.5);    // lulls below
    RR_CHECK(maxS < 8.0 * 1.95);
    // Continuity: no jumps between 50 ms samples.
    for (int i = 0; i < 500; ++i) RR_CHECK(Length(a.Sample(i * 0.05 + 0.05) - a.Sample(i * 0.05)) < 1.5);
}

// ---------------------------------------------------------------- wipers
// A pause left from an intermittent cycle is that mode's: switched to a mode that sweeps without pauses, or off and on again,
// the modelled blades start at once (they waited out the old pause, up to 2 s after the real blades had started).
RR_TEST(Wiper_NoPauseLeftOverAfterAModeChange) {
    WiperModel w;
    w.SetLayout(DefaultTandemLayout(2.4, 1.0));
    for (int i = 0; i < 205; ++i) w.Update(0.01, WiperMode::Intermittent); // one cycle of 2 s, then its pause begins
    RR_CHECK(!w.Moving());
    for (int i = 0; i < 10; ++i) w.Update(0.01, WiperMode::Fast);
    RR_CHECK(w.Moving());
    RR_CHECK(w.Phase() > 0.05);
    WiperModel o;
    o.SetLayout(DefaultTandemLayout(2.4, 1.0));
    for (int i = 0; i < 205; ++i) o.Update(0.01, WiperMode::Intermittent);
    for (int i = 0; i < 5; ++i) o.Update(0.01, WiperMode::Off);
    for (int i = 0; i < 10; ++i) o.Update(0.01, WiperMode::Intermittent);
    RR_CHECK(o.Moving());
    // Within the intermittent mode the pause stands.
    WiperModel p;
    p.SetLayout(DefaultTandemLayout(2.4, 1.0));
    for (int i = 0; i < 205; ++i) p.Update(0.01, WiperMode::Intermittent);
    for (int i = 0; i < 100; ++i) p.Update(0.01, WiperMode::Intermittent);
    RR_CHECK(!p.Moving());
}

RR_TEST(Wiper_CycleTimesMatchGameData) {
    WiperModel w;
    w.SetLayout(DefaultTandemLayout(2.4, 1.0));
    double t = 0.0;
    int reversalsAtPark = 0;
    double lastPhase = 0.0;
    // Fast mode: 1.0 s per cycle -> 5 cycles in 5 s.
    for (int i = 0; i < 500; ++i) {
        w.Update(0.01, WiperMode::Fast);
        t += 0.01;
        if (w.Phase() < lastPhase) ++reversalsAtPark;
        lastPhase = w.Phase();
    }
    RR_CHECK_RANGE(reversalsAtPark, 4, 5);
    // The blade reaches the full sweep angle at mid-cycle.
    WiperModel m;
    m.SetLayout(DefaultTandemLayout(2.4, 1.0));
    double maxAngle = 0.0;
    for (int i = 0; i < 200; ++i) {
        m.Update(0.01, WiperMode::Slow);
        maxAngle = std::max(maxAngle, m.Angle(0));
    }
    RR_CHECK_NEAR(maxAngle, m.Arms()[0].parkAngle + m.Arms()[0].sweepAngle, 0.01);
}

RR_TEST(Wiper_IntermittentPausesAndOffParks) {
    WiperModel w;
    w.SetLayout(DefaultTandemLayout(2.4, 1.0));
    int movingSteps = 0;
    for (int i = 0; i < 400; ++i) { // 4 s: one 2 s sweep then a 2 s pause
        w.Update(0.01, WiperMode::Intermittent);
        if (w.Moving()) ++movingSteps;
    }
    RR_CHECK_RANGE(movingSteps, 190, 210);
    // Switching off mid-sweep completes the cycle and parks.
    WiperModel o;
    o.SetLayout(DefaultTandemLayout(2.4, 1.0));
    for (int i = 0; i < 50; ++i) o.Update(0.01, WiperMode::Slow);
    RR_CHECK(o.Moving());
    for (int i = 0; i < 300; ++i) o.Update(0.01, WiperMode::Off);
    RR_CHECK(!o.Moving());
    RR_CHECK_NEAR(o.Angle(0), o.Arms()[0].parkAngle, 1e-9);
}

// Continuous wiping keeps time: after 100 s of fast wipers at 60 fps the cycle is where the clock says (the time past each
// cycle's end goes on into the next; dropped, the model lost half a frame per cycle).
RR_TEST(Wiper_ContinuousModeKeepsTime) {
    WiperModel w;
    w.SetLayout(DefaultTandemLayout(2.4, 1.0));
    const double dt = 1.0 / 60.0;
    const int steps = 6000;
    for (int i = 0; i < steps; ++i) w.Update(dt, WiperMode::Fast);
    const double expected = steps * dt - std::floor(steps * dt); // 1.0 s cycles
    double gap = std::fabs(w.Phase() - expected);
    gap = std::min(gap, 1.0 - gap);
    RR_CHECK(gap < 0.01);
}

// Synced to the real blade while it is followed, the model takes over in step: over the next two cycles it stays on it.
RR_TEST(Wiper_ModelTakesOverInStep) {
    WiperModel real, model;
    real.SetLayout(DefaultTandemLayout(2.4, 1.0));
    model.SetLayout(DefaultTandemLayout(2.4, 1.0));
    for (int i = 0; i < 70; ++i) real.Update(0.01, WiperMode::Slow); // 0.7 s ahead of the model
    double lastS = 0.0;
    for (int i = 0; i < 300; ++i) {
        real.Update(0.01, WiperMode::Slow);
        model.Update(0.01, WiperMode::Slow);
        const double s = real.SweepFactor();
        const int dir = i == 0 ? 0 : (s > lastS + 1e-4 ? 1 : (s < lastS - 1e-4 ? -1 : 0));
        lastS = s;
        if (dir != 0) model.Sync(s, dir, 0.0);
    }
    double worst = 0.0;
    for (int i = 0; i < 400; ++i) {
        real.Update(0.01, WiperMode::Slow);
        model.Update(0.01, WiperMode::Slow);
        worst = std::max(worst, std::fabs(model.Angle(0) - real.Angle(0)));
    }
    RR_CHECK(worst < 0.05);
}

// An intermittent pause seen on the real blade (standing at park) parks the model too, and it starts with the real one.
RR_TEST(Wiper_SyncParksTheModel) {
    WiperModel m;
    m.SetLayout(DefaultTandemLayout(2.4, 1.0));
    for (int i = 0; i < 50; ++i) m.Update(0.01, WiperMode::Intermittent);
    RR_CHECK(m.Moving());
    m.Sync(0.0, 0, 0.0);
    RR_CHECK(!m.Moving());
    RR_CHECK_NEAR(m.Angle(0), m.Arms()[0].parkAngle, 1e-9);
    m.Sync(0.3, 1, 0.0); // the real blade sets off
    RR_CHECK(m.Moving());
    RR_CHECK_NEAR(m.SweepFactor(), 0.3, 1e-6);
}

// ---------------------------------------------------------------- spawner
RR_TEST(Spawner_DensityIsNonUniformAndShielded) {
    SpawnParams p;
    p.time = 3.0;
    double lo = 1.0, hi = 0.0;
    for (int i = 0; i < 40; ++i)
        for (int j = 0; j < 20; ++j) {
            const double d = ImpactDensity(-1.2 + i * 0.06, j * 0.05, p);
            lo = std::min(lo, d);
            hi = std::max(hi, d);
        }
    RR_CHECK(hi - lo > 0.3);  // visible regions of higher and lower concentration
    RR_CHECK(lo >= 0.2);      // but no dry holes
    // Steep rain (parked): the top of the glass under the visor/roof gets fewer drops.
    p.rainSteepness = 1.0;
    double top = 0, mid = 0;
    for (int i = 0; i < 100; ++i) {
        top += ImpactDensity(-1.0 + i * 0.02, 0.98, p);
        mid += ImpactDensity(-1.0 + i * 0.02, 0.5, p);
    }
    RR_CHECK(top < 0.75 * mid);
}

RR_TEST(Spawner_BudgetAndSplashBehaviour) {
    ImpactInputs in;
    in.rainRateMmH = 7.5;
    in.glassNormal = {0, std::sin(0.1745), -std::cos(0.1745)};
    in.glassTangentU = {1, 0, 0};
    in.glassTangentV = {0, std::cos(0.1745), std::sin(0.1745)};
    Pcg32 rng(1337);
    std::vector<hlsl::SpawnRecord> out;
    SpawnFrameStats fs;
    SpawnParams p;
    // Parked: few impacts, intact drops (no splash), all within the glass.
    const ImpactStats parked = ComputeImpactStats(in);
    double parkedCount = 0;
    for (int i = 0; i < 600; ++i) {
        GenerateImpacts(parked, 1.0 / 60.0, p, rng, out, fs);
        parkedCount += static_cast<double>(out.size());
        for (const auto& r : out) {
            RR_CHECK(std::fabs(r.pos.x) <= 1.2f && r.pos.y >= 0.0f && r.pos.y <= 1.0f);
            RR_CHECK(r.volume > 0.0f);
        }
    }
    RR_CHECK(fs.splashFraction < 0.5);
    // 90 km/h: far more impacts than the budget -> budget respected, excess becomes film, splashing everywhere.
    in.windAndVehicleAir = {0, 0, 25.0};
    const ImpactStats highway = ComputeImpactStats(in);
    GenerateImpacts(highway, 1.0 / 60.0, p, rng, out, fs);
    RR_CHECK(fs.expectedImpacts > p.particleBudget / 60.0);
    RR_CHECK(fs.splashFraction > 0.95);
    RR_CHECK(fs.filmDepositUmPerSec > 1.0);
    RR_CHECK(fs.microDepositPerSec > 0.0);
    RR_CHECK(out.size() < static_cast<size_t>(p.particleBudget / 60.0 * 8.0)); // central drop + satellites per impact
    // Fully covered (tunnel): nothing new arrives.
    p.coverFactor = 1.0;
    GenerateImpacts(highway, 1.0 / 60.0, p, rng, out, fs);
    RR_CHECK(out.empty());
    RR_CHECK_NEAR(fs.filmDepositUmPerSec, 0.0, 1e-12);
    RR_CHECK(parkedCount > 0.0);
}

namespace {
ImpactInputs TruckGlass(double speedMs) {
    const double rake = 11.0 * 3.14159265358979 / 180.0; // from the vertical, as measured on the DAF XF
    ImpactInputs in;
    in.rainRateMmH = 7.5;
    in.glassNormal = {0, std::sin(rake), -std::cos(rake)};
    in.glassTangentU = {1, 0, 0};
    in.glassTangentV = {0, std::cos(rake), std::sin(rake)};
    in.windAndVehicleAir = {0, 0, speedMs};
    return in;
}

// A few seconds of impacts, by frame.
std::vector<hlsl::SpawnRecord> Landings(const ImpactInputs& in, double marks) {
    Pcg32 rng(1337);
    SpawnParams p;
    p.impactMarks = marks;
    const ImpactStats s = ComputeImpactStats(in);
    std::vector<hlsl::SpawnRecord> all, frame;
    SpawnFrameStats fs;
    for (int i = 0; i < 600; ++i) {
        GenerateImpacts(s, 1.0 / 60.0, p, rng, frame, fs);
        all.insert(all.end(), frame.begin(), frame.end());
    }
    return all;
}
} // namespace

RR_TEST(Spawner_LandingStandingStillIsGlancing) {
    const auto drops = Landings(TruckGlass(0.0), 1.0);
    RR_CHECK(drops.size() > 100);
    const double theta = SpawnParams{}.contactAngle;
    double elongation = 0.0, down = 0.0, star = 0.0;
    for (const auto& d : drops) {
        const double m = std::hypot(d.mark.x, d.mark.y);
        elongation += m;
        if (m > 0.0) down += std::fabs(d.mark.y) / m;
        star += d.star;
        RR_CHECK(d.theta > 0.4f * theta && d.theta <= 1.1f * theta);
    }
    // Rain strikes this glass 5 times as fast along it as into it: long marks, down the glass, no splash.
    RR_CHECK(elongation / drops.size() > 0.5);
    RR_CHECK(down / drops.size() > 0.95);
    RR_CHECK(star / drops.size() < 0.03);
}

RR_TEST(Spawner_LandingAtSpeedIsHeadOn) {
    const auto parked = Landings(TruckGlass(0.0), 1.0);
    const auto road = Landings(TruckGlass(25.0), 1.0);
    RR_CHECK(road.size() > 100);
    double elongation = 0.0, flat = 0.0, flatParked = 0.0, radius = 0.0;
    size_t sheets = 0;
    for (const auto& d : road) {
        elongation += std::hypot(d.mark.x, d.mark.y);
        flat += d.theta;
        if (d.sheet.x > 0.0f) {
            ++sheets;
            radius += d.sheet.x;
        }
    }
    for (const auto& d : parked) {
        flatParked += d.theta;
        RR_CHECK(d.sheet.x == 0.0f); // a soft glancing hit leaves a drop, not a sheet
    }
    RR_CHECK(elongation / road.size() < 0.1); // head-on: not thrown along the glass
    RR_CHECK(flat / road.size() < flatParked / parked.size()); // harder impact, flatter drop
    // What a hit at road speed leaves is a sheet of millimetres to centimetres.
    RR_CHECK(sheets > road.size() / 10);
    RR_CHECK(radius / sheets > 0.002 && radius / sheets < 0.025);
}

RR_TEST(Spawner_WaterArrivingFollowsSpeedAndRain) {
    // Morris et al. 1977, eq. 11: rain on a moving windshield is r_eff = r ((v / v0) sin(rake) + cos(rake)), rake from horizontal.
    // On a truck's upright glass that is about 20 times as much at 90 km/h as standing still, in the same rain.
    auto arrival = [](double speed, double rate) {
        ImpactInputs in = TruckGlass(speed);
        in.rainRateMmH = rate;
        Pcg32 rng(5);
        std::vector<hlsl::SpawnRecord> out;
        SpawnFrameStats fs;
        GenerateImpacts(ComputeImpactStats(in), 1.0 / 60.0, SpawnParams{}, rng, out, fs);
        return fs.arrivalUmPerSec;
    };
    const double still = arrival(0.0, 20.0), road = arrival(25.0, 20.0);
    RR_CHECK(road / still > 14.0 && road / still < 28.0);
    // Three times the rain brings somewhat less than three times the water at speed: heavier rain has larger, faster drops, so
    // less water hangs in the air the truck drives through.
    const double more = arrival(25.0, 60.0) / road;
    RR_CHECK(more > 2.2 && more < 3.0);
}

RR_TEST(Spawner_SheetsKeepTheirWaterInTheFilm) {
    Pcg32 rngA(1337), rngB(1337);
    SpawnParams on, off;
    off.impactMarks = 0.0;
    const ImpactStats s = ComputeImpactStats(TruckGlass(25.0));
    std::vector<hlsl::SpawnRecord> a, b;
    SpawnFrameStats fa, fb;
    double film = 0.0, plain = 0.0, sheetWater = 0.0, beads = 0.0, beadsPlain = 0.0;
    for (int i = 0; i < 120; ++i) {
        GenerateImpacts(s, 1.0 / 60.0, on, rngA, a, fa);
        GenerateImpacts(s, 1.0 / 60.0, off, rngB, b, fb);
        film += fa.filmDepositUmPerSec;
        plain += fb.filmDepositUmPerSec;
        for (const auto& d : a) (d.sheet.x > 0.0f ? sheetWater : beads) += d.volume;
        for (const auto& d : b) beadsPlain += d.volume;
    }
    RR_CHECK(sheetWater > 0.0);
    RR_CHECK(beads < beadsPlain);
    // The film gains what the sheets hold, which the beads no longer do.
    const double gained = (film - plain) / 60.0 * 1e3 * on.glassWidth * on.glassHeight;
    RR_CHECK_NEAR(gained / (beadsPlain - beads), 1.0, 0.25);
}

RR_TEST(Spawner_LandingOffLeavesEverythingElseAlone) {
    // Without marks the drops are the plain ones; with them only the shapes differ: same places, same water.
    for (const auto& d : Landings(TruckGlass(25.0), 0.0)) RR_CHECK(d.sheet.x == 0.0f);
    const auto off = Landings(TruckGlass(0.0), 0.0);
    const auto on = Landings(TruckGlass(0.0), 1.0);
    RR_CHECK_EQ(off.size(), on.size());
    for (size_t i = 0; i < off.size(); ++i) {
        RR_CHECK(off[i].theta == 0.0f && off[i].star == 0.0f && off[i].mark.x == 0.0f && off[i].mark.y == 0.0f);
        RR_CHECK(off[i].pos.x == on[i].pos.x && off[i].pos.y == on[i].pos.y && off[i].volume == on[i].volume);
    }
}

RR_TEST(Spawner_StatsOnlyKeepsRatesAndCount) {
    // The reference look's panes (SpawnParams::statsOnly, 2026-11-17): no record, the same rates, and the records' count drawn from the
    // generator as the full path draws it - parked in a drizzle (one record an impact on these frames: the few splashing drops leave a
    // bead and no satellite) it is the full path's record count, frame by frame from the same state, so the dry glass's rest wakes on the
    // same frames.
    ImpactInputs in = TruckGlass(0.0);
    in.rainRateMmH = 0.3;
    const ImpactStats s = ComputeImpactStats(in);
    SpawnParams full, rates;
    rates.statsOnly = true;
    int withDrops = 0;
    for (int f = 0; f < 600; ++f) {
        Pcg32 a(9000u + static_cast<std::uint64_t>(f)), b(9000u + static_cast<std::uint64_t>(f));
        std::vector<hlsl::SpawnRecord> outA, outB{hlsl::SpawnRecord{}};
        SpawnFrameStats fa, fb;
        GenerateImpacts(s, 1.0 / 60.0, full, a, outA, fa);
        GenerateImpacts(s, 1.0 / 60.0, rates, b, outB, fb);
        RR_CHECK(outB.empty()); // (cleared like the full path's: append false)
        RR_CHECK_EQ(fb.particles, 0u);
        RR_CHECK_EQ(fa.skipped, 0u);
        RR_CHECK_EQ(static_cast<std::uint32_t>(outA.size()), fb.skipped);
        RR_CHECK(fa.expectedImpacts == fb.expectedImpacts && fa.splashFraction == fb.splashFraction && fa.arrivalUmPerSec == fb.arrivalUmPerSec &&
                 fa.microDepositPerSec == fb.microDepositPerSec);
        withDrops += fb.skipped > 0 ? 1 : 0;
    }
    std::printf("    drizzle parked: %d of 600 frames with impacts\n", withDrops);
    RR_CHECK(withDrops > 0 && withDrops < 600); // frames with and without
}

// ---------------------------------------------------------------- glass mapping
RR_TEST(Glass_HomographyMatchesRaycast) {
    const Vec3 eye{0.0, 1.0, 0.0};
    const GlassPlane g = MakeWindshield(eye, 1.0, 12.0, -0.45, 0.4, 2.4, 1.05);
    const CameraModel cam = MakeCamera(eye + Vec3{0.02, -0.01, 0.03}, Euler{0.03, -0.02, 0.0}, std::tan(0.65), std::tan(0.4));
    const Homography h = ScreenToGlass(cam, g);
    RR_CHECK(h.valid);
    for (double x : {-0.9, -0.3, 0.0, 0.5, 0.95})
        for (double y : {-0.8, -0.2, 0.3, 0.9}) {
            Vec2 uv;
            double depth;
            RR_CHECK(MapNdcToGlass(h, x, y, uv, depth));
            // Reference: explicit ray-plane intersection.
            const Vec3 dir = cam.forward + cam.right * (x * cam.tanHalfFovX) + cam.up * (y * cam.tanHalfFovY);
            const double s = Dot(g.basis.n, g.origin - cam.eye) / Dot(g.basis.n, dir);
            const Vec3 hit = cam.eye + dir * s;
            RR_CHECK_NEAR(uv.x, Dot(hit - g.origin, g.basis.u), 1e-9);
            RR_CHECK_NEAR(uv.y, Dot(hit - g.origin, g.basis.v), 1e-9);
            RR_CHECK_NEAR(depth, s, 1e-9);
            // Round trip back to NDC.
            Vec2 ndc;
            RR_CHECK(ProjectGlassToNdc(cam, g, uv, ndc));
            RR_CHECK_NEAR(ndc.x, x, 1e-9);
            RR_CHECK_NEAR(ndc.y, y, 1e-9);
        }
}

RR_TEST(Glass_StaysFixedInCabinWhenLooking) {
    // A glass point keeps its glass coordinates while the camera rotates (drops are attached to the glass, not the screen).
    const Vec3 eye{0.0, 1.0, 0.0};
    const GlassPlane g = MakeWindshield(eye, 1.0, 12.0, -0.45, 0.4, 2.4, 1.05);
    const Vec2 point{0.3, 0.6};
    for (double heading : {0.0, 0.02, -0.03}) {
        const CameraModel cam = MakeCamera(eye, Euler{heading, 0.0, 0.0}, std::tan(0.65), std::tan(0.4));
        Vec2 ndc, back;
        double depth;
        RR_CHECK(ProjectGlassToNdc(cam, g, point, ndc));
        RR_CHECK(MapNdcToGlass(ScreenToGlass(cam, g), ndc.x, ndc.y, back, depth));
        RR_CHECK_NEAR(back.x, point.x, 1e-9);
        RR_CHECK_NEAR(back.y, point.y, 1e-9);
    }
}

// ---------------------------------------------------------------- projection finder
namespace {
void MakeProjection(float* m, double fovY, double aspect, double n, double f, bool reversed, bool columnMajor, float jitter = 0.0f) {
    const double ys = 1.0 / std::tan(fovY * 0.5), xs = ys / aspect;
    double a, b;
    if (reversed) {
        a = f > 0 ? -n / (f - n) : 0.0;
        b = f > 0 ? f * n / (f - n) : n;
    } else {
        a = f / (f - n);
        b = -f * n / (f - n);
    }
    float r[16] = {static_cast<float>(xs), 0, 0, 0, 0, static_cast<float>(ys), 0, 0, jitter, -jitter, static_cast<float>(a), 1, 0, 0, static_cast<float>(b), 0};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) m[i * 4 + j] = columnMajor ? r[j * 4 + i] : r[i * 4 + j];
}
} // namespace

RR_TEST(Projection_DecodesVariants) {
    float m[16];
    ProjectionInfo p;
    MakeProjection(m, 1.0, 16.0 / 9.0, 0.2, 1600.0, true, false, 0.0004f);
    RR_CHECK(DecodeProjection(m, 16.0 / 9.0, p));
    RR_CHECK(p.reversedZ);
    RR_CHECK_NEAR(p.nearPlane, 0.2, 1e-4);
    RR_CHECK_NEAR(p.farPlane, 1600.0, 1.0);
    RR_CHECK_NEAR(p.tanHalfFovY, std::tan(0.5), 1e-5);
    MakeProjection(m, 1.2, 16.0 / 9.0, 0.1, 0.0, true, true);
    RR_CHECK(DecodeProjection(m, 16.0 / 9.0, p));
    RR_CHECK(p.columnMajor);
    RR_CHECK_NEAR(p.nearPlane, 0.1, 1e-5);
    RR_CHECK_NEAR(p.farPlane, 0.0, 1e-9);
    MakeProjection(m, 0.9, 16.0 / 9.0, 0.3, 2000.0, false, false);
    RR_CHECK(DecodeProjection(m, 16.0 / 9.0, p));
    RR_CHECK(!p.reversedZ);
    RR_CHECK_NEAR(p.nearPlane, 0.3, 1e-3);
    // Wrong aspect (mirror / shadow projection) and orthographic matrices are rejected.
    MakeProjection(m, 1.0, 1.0, 0.2, 1600.0, true, false);
    RR_CHECK(!DecodeProjection(m, 16.0 / 9.0, p));
    float ortho[16] = {0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0, 0.001f, 0, 0, 0, 0.5f, 1};
    RR_CHECK(!DecodeProjection(ortho, 0.0, p));
}

RR_TEST(Projection_FindInsideBufferAndLinearize) {
    float buffer[64] = {};
    for (int i = 0; i < 64; ++i) buffer[i] = 0.37f * static_cast<float>(i % 7); // unrelated constants
    MakeProjection(buffer + 24, 1.0, 16.0 / 9.0, 0.2, 1600.0, true, false);
    ProjectionInfo p;
    RR_CHECK_EQ(FindProjection(buffer, 64, 16.0 / 9.0, p), 24LL);
    // Reversed-Z linearisation round trip.
    for (double z : {0.3, 1.0, 2.5, 40.0, 900.0}) {
        const double a = -0.2 / (1600.0 - 0.2), b = 1600.0 * 0.2 / (1600.0 - 0.2);
        const double d = a + b / z;
        RR_CHECK_NEAR(LinearizeDepth(d, p), z, z * 1e-5);
    }
}

// ---------------------------------------------------------------- shared layouts
RR_TEST(SharedLayouts_MatchHlslPacking) {
    RR_CHECK_EQ(sizeof(hlsl::Drop), size_t{88}); // with the blade ridge (morph), the merge lobe, the impact mark and the sheet
    RR_CHECK_EQ(sizeof(hlsl::SpawnRecord), size_t{48});
    RR_CHECK_EQ(sizeof(hlsl::MergeAccum), size_t{20});
    RR_CHECK_EQ(sizeof(hlsl::SimConstants) % 16, size_t{0});
    RR_CHECK_EQ(sizeof(hlsl::CompositeConstants) % 16, size_t{0});
}

RR_TEST(Wind_StormComesInLullsAndGustFronts) {
    // No heavy rain: the mean wind.
    for (double tt = 0.0; tt < 600.0; tt += 7.0) {
        const StormEpisode e = WindModel::Episode(tt, 0.0, 11u);
        RR_CHECK_NEAR(e.speedFactor, 1.0, 1e-12);
        RR_CHECK_NEAR(e.swingDeg, 0.0, 1e-12);
    }
    // A full storm, an hour on each of eight seeds: lulls and gust fronts each some of the time, bounded, and the wind turning rather
    // than jumping.
    long lulls = 0, fronts = 0, n = 0;
    double most = 0.0, least = 9.0, swing = 0.0, jump = 0.0;
    for (std::uint32_t s = 1; s <= 8; ++s) {
        const std::uint32_t seed = s * 7919u ^ 0xE915u;
        StormEpisode before = WindModel::Episode(0.0, 1.0, seed);
        for (double tt = 0.1; tt < 3600.0; tt += 0.1) {
            const StormEpisode e = WindModel::Episode(tt, 1.0, seed);
            lulls += e.speedFactor < 0.5 ? 1 : 0;
            fronts += e.speedFactor > 1.4 ? 1 : 0;
            most = std::max(most, e.speedFactor);
            least = std::min(least, e.speedFactor);
            swing = std::max(swing, std::fabs(e.swingDeg));
            jump = std::max(jump, std::fabs(e.swingDeg - before.swingDeg));
            before = e;
            ++n;
        }
    }
    RR_CHECK(lulls > n * 8 / 100 && lulls < n * 30 / 100);
    RR_CHECK(fronts > n * 8 / 100 && fronts < n * 30 / 100);
    RR_CHECK(least >= 0.25 - 1e-9 && most <= 1.6 + 1e-9);
    RR_CHECK(swing <= 70.0 + 1e-9 && swing > 30.0);
    RR_CHECK(jump < 2.0); // degrees in a tenth of a second
}
