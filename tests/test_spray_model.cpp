#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "common/sheet_flux.hlsli"
#include "simulation/spray_model.h"
#include "simulation/traffic_tracker.h"

using namespace rr;
using namespace rr::sim;

namespace {

// The water a pass leaves on a surface facing the flow (g/m^2): the mist's flux integrated over the pass.
double MistDose(const OncomingPass& p, double mySpeed, double depthMm, double strength = 1.0) {
    double dose = 0.0;
    const double dt = 0.002;
    for (double t = p.start - 1.0; t < p.start + PassDuration(p, mySpeed) + 0.5; t += dt) {
        const SprayAtCab s = EvaluateSpray({p}, t, mySpeed, depthMm, strength);
        dose += s.mistLwc * Length(s.mistAir) * dt;
    }
    return dose;
}

OncomingPass Pass(VehicleKind kind, double speed, double gap = 1.5, int side = -1) {
    OncomingPass p;
    p.kind = kind;
    p.theirSpeed = speed;
    p.gap = gap;
    p.side = side;
    p.start = 10.0;
    return p;
}

double HeavyTrackDepth() {
    RoadWater r;
    r.Reset(RainRateFromIntensity(0.85));
    return r.TrackDepthMm();
}

} // namespace

RR_TEST(Spray_RoadFilmFollowsGallaway) {
    RR_CHECK_NEAR(RoadWater::GallawayMm(0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(RoadWater::GallawayMm(10.0), 0.0, 1e-12); // drizzle and light rain stay in the texture
    double last = 0.0;
    for (double r = 15.0; r <= 150.0; r += 5.0) {
        const double d = RoadWater::GallawayMm(r);
        RR_CHECK(d >= last);
        last = d;
    }
    RR_CHECK_RANGE(RoadWater::GallawayMm(31.0), 0.2, 0.45);
    RR_CHECK_RANGE(RoadWater::GallawayMm(60.0), 0.6, 1.0);
}

RR_TEST(Spray_RoadBuildsOverMinutesAndDrainsAfter) {
    RoadWater r;
    for (int i = 0; i < 60 * 30; ++i) r.Step(1.0 / 30.0, 31.0); // a minute of heavy rain
    RR_CHECK(r.FilmMm() > 0.4 * RoadWater::GallawayMm(31.0));
    RR_CHECK(r.FilmMm() < RoadWater::GallawayMm(31.0));
    RR_CHECK(r.TextureFill() > 0.6);
    const double wet = r.TrackDepthMm();
    for (int i = 0; i < 120 * 30; ++i) r.Step(1.0 / 30.0, 0.0); // two minutes after it stopped
    RR_CHECK(r.FilmMm() < 0.1 * RoadWater::GallawayMm(31.0));
    RR_CHECK(r.TrackDepthMm() < 0.6 * wet);
    RR_CHECK(r.TrackDepthMm() > 0.0); // the texture holds water for minutes
}

RR_TEST(Spray_DropSizesHoldTheirWater) {
    for (double lwc : {0.5, 2.0}) {
        for (const DropSizeDistribution& d : {MistDsd(lwc), SplashDsd(lwc)}) {
            // LWC = rho pi/6 integral D^3 N(D) dD (g/m^3, D in mm: 1e-3 g/mm^3)
            double sum = 0.0;
            const double h = 0.0005;
            for (double D = h * 0.5; D < 20.0 / d.lambda; D += h) sum += 1e-3 * kPi / 6.0 * D * D * D * d.n0 * std::exp(-d.lambda * D) * h;
            RR_CHECK_NEAR(sum, lwc, 0.01 * lwc);
        }
    }
}

RR_TEST(Spray_NothingWithoutPassesOrWater) {
    const SprayAtCab none = EvaluateSpray({}, 10.0, 22.0, 1.0, 1.0);
    RR_CHECK_NEAR(none.mistLwc + none.splashLwc + Length(none.gust), 0.0, 1e-12);
    RR_CHECK_NEAR(MistDose(Pass(VehicleKind::Truck, 22.0), 22.0, 0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(MistDose(Pass(VehicleKind::Truck, 22.0), 22.0, HeavyTrackDepth(), 0.0), 0.0, 1e-12); // TrafficSpray 0
}

RR_TEST(Spray_ATruckDrenchesMoreThanACar) {
    const double depth = HeavyTrackDepth();
    const double truck = MistDose(Pass(VehicleKind::Truck, 22.0), 22.0, depth);
    const double car = MistDose(Pass(VehicleKind::Car, 22.0), 22.0, depth);
    std::printf("    mist on the windshield, heavy rain, 80 + 80 km/h: truck %.1f g/m^2, car %.1f g/m^2\n", truck, car);
    // An oncoming trailer in heavy rain: some 9-20 g/m^2 on a truck's windshield [research 3.4]; a car several times less.
    RR_CHECK_RANGE(truck, 6.0, 30.0);
    RR_CHECK(car < truck / 3.0);
    RR_CHECK(car > 0.0);
}

RR_TEST(Spray_FasterNearerHeavierMeansMore) {
    const double depth = HeavyTrackDepth();
    RR_CHECK(MistDose(Pass(VehicleKind::Truck, 28.0), 22.0, depth) > MistDose(Pass(VehicleKind::Truck, 16.0), 22.0, depth));
    RR_CHECK(MistDose(Pass(VehicleKind::Truck, 22.0, 1.0), 22.0, depth) > MistDose(Pass(VehicleKind::Truck, 22.0, 4.0), 22.0, depth));
    RoadWater storm;
    storm.Reset(RainRateFromIntensity(1.0));
    RR_CHECK(MistDose(Pass(VehicleKind::Truck, 22.0), 22.0, storm.TrackDepthMm()) > MistDose(Pass(VehicleKind::Truck, 22.0), 22.0, depth));
}

RR_TEST(Spray_ComesFromItsSideAndGustsTowardMe) {
    const double depth = HeavyTrackDepth();
    for (int side : {-1, 1}) {
        OncomingPass p = Pass(VehicleKind::Truck, 22.0, 1.5, side);
        const SprayAtCab at = EvaluateSpray({p}, p.start + 0.15, 22.0, depth, 1.0);
        RR_CHECK_EQ(at.side, side);
        RR_CHECK(at.mistAir.x * side < 0.0);        // toward me
        RR_CHECK(at.mistAir.z > 22.0);              // streaming back past the cab faster than my own air
        RR_CHECK(at.splashVelocity.x * side < 0.0);
        const SprayAtCab nose = EvaluateSpray({p}, p.start, 22.0, depth, 1.0);
        RR_CHECK(nose.gust.x * side < 0.0);
        RR_CHECK_RANGE(std::fabs(nose.gust.x), 1.0, 3.5); // 3.3 m/s before the gust fell with the gap (2.0-6.0), 1.6 now
    }
    OncomingPass car = Pass(VehicleKind::Car, 22.0);
    RR_CHECK_RANGE(std::fabs(EvaluateSpray({car}, car.start, 22.0, depth, 1.0).gust.x), 0.3, 1.5); // was 0.8-3.0 (0.9), 0.43 now
}

RR_TEST(Spray_NothingReachesTheGlassBeforeThePass) {
    const double depth = HeavyTrackDepth();
    OncomingPass p = Pass(VehicleKind::Truck, 22.0);
    const SprayAtCab before = EvaluateSpray({p}, p.start - 1.5, 22.0, depth, 1.0); // its front 66 m ahead
    RR_CHECK_NEAR(before.mistLwc + before.splashLwc, 0.0, 1e-12);
    RR_CHECK_RANGE(PassDuration(p, 22.0), 2.0, 8.0);
}

RR_TEST(Spray_FilmLevelSheetWaterBecomesFilm) {
    // The spray's water under the sheet's wet depth (25 um) is film, not sheet: each frame the sheet's events pass hands it to
    // the film at kSheetHandOverRate whatever it is doing (common/sheet_flux.hlsli SheetHandOver, metres); deeper water stays.
    const float dt = 1.0f / 60.0f;
    const double rate = 1.0 - std::exp(-hlsl::kSheetHandOverRate * dt);
    RR_CHECK_NEAR(hlsl::SheetHandOver(20e-6f, dt), 20e-6 * rate, 1e-12);
    RR_CHECK_NEAR(hlsl::SheetHandOver(5e-6f, dt), 5e-6 * rate, 1e-12);   // the trail film a bead leaves goes too
    RR_CHECK_NEAR(hlsl::SheetHandOver(0.2e-3f, dt), 0.0, 1e-15);        // a body of water of its own
    RR_CHECK_NEAR(hlsl::SheetHandOver(hlsl::kSheetWetDepth, dt), 0.0, 1e-15);
    RR_CHECK_NEAR(hlsl::SheetHandOver(0.0f, dt), 0.0, 1e-15);
    RR_CHECK_NEAR(hlsl::SheetHandOver(20e-6f, 0.0f), 0.0, 1e-15);
    // Never more than there is, at any frame time.
    for (float h = 1e-6f; h < 30e-6f; h += 2e-6f) RR_CHECK(hlsl::SheetHandOver(h, 10.0f) <= h);
}

namespace {
// The splash drops' flux integrated over the pass (g/m^2): LWC x speed, point-sampled finely.
double SplashDose(const OncomingPass& p, double mySpeed, double depthMm) {
    double dose = 0.0;
    const double dt = 0.001;
    for (double t = p.start - 1.0; t < p.start + PassDuration(p, mySpeed) + 0.5; t += dt) {
        const SprayAtCab s = EvaluateSpray({p}, t, mySpeed, depthMm, 1.0);
        dose += s.splashLwc * Length(s.splashVelocity) * dt;
    }
    return dose;
}
} // namespace

namespace {
// The splash water that reaches a surface over a pass (g/m^3 s) taken in frames of dt with the erf integral: sum of LWC x dt.
double SplashIntegral(const OncomingPass& p, double mySpeed, double depthMm, double dt, double from, double to, const SprayTuning& tu = {}) {
    double sum = 0.0;
    for (double t = from + dt; t <= to + 1e-9; t += dt) sum += EvaluateSpray({p}, t, mySpeed, depthMm, 1.0, tu, dt).splashLwc * dt;
    return sum;
}

// The slaps of a pass over its whole length, in frames of dt.
std::vector<SprayWaterSlap> SlapsOf(const OncomingPass& p, double mySpeed, double depthMm, double dt, double strength = 1.0) {
    std::vector<SprayWaterSlap> all;
    for (double t = p.start - 2.0; t < p.start + PassDuration(p, mySpeed) + 1.0; t += dt) {
        const SprayAtCab s = EvaluateSpray({p}, t, mySpeed, depthMm, strength, {}, dt);
        RR_CHECK(s.slapCount <= kMaxSlapsPerFrame);
        for (int i = 0; i < s.slapCount; ++i) all.push_back(s.slaps[i]);
    }
    return all;
}
} // namespace

RR_TEST(Spray_SplashDoseOfAPass) {
    const double depth = HeavyTrackDepth();
    const double truck = SplashDose(Pass(VehicleKind::Truck, 22.0), 22.0, depth);
    const double car = SplashDose(Pass(VehicleKind::Car, 22.0), 22.0, depth);
    std::printf("    splash on the windshield, heavy rain, 80 + 80 km/h, gap 1.5 m: truck %.2f g/m^2, car %.3f g/m^2 (before: 11.82, 0.171)\n", truck, car);
    RR_CHECK(truck > 0.0);
    RR_CHECK(car > 0.0);
    RR_CHECK(truck > car);
}

RR_TEST(Spray_AxlePulseIsIntegratedOverTheFrame) {
    const double depth = HeavyTrackDepth();
    const OncomingPass p = Pass(VehicleKind::Car, 22.0, 1.0);
    // On a very fine frame the integral is the point sample at the frame's middle.
    for (double t = p.start + 0.005; t < p.start + 0.2; t += 0.011) {
        const double point = EvaluateSpray({p}, t - 0.5e-5, 22.0, depth, 1.0).splashLwc; // the frame's middle
        const double fine = EvaluateSpray({p}, t, 22.0, depth, 1.0, {}, 1e-5).splashLwc;
        RR_CHECK_NEAR(fine, point, 1e-4 * point + 1e-12);
    }
    // A frame of 100 ms (10 fps) holds a pulse 27 ms wide: the integral of the frames equals the fine one, the point sample
    // that lands between the axles does not.
    const double from = p.start - 0.5, to = p.start + 0.5;
    const double ref = SplashIntegral(p, 22.0, depth, 0.0005, from, to);
    const double slow = SplashIntegral(p, 22.0, depth, 0.1, from, to);
    RR_CHECK(ref > 0.0);
    RR_CHECK_NEAR(slow, ref, 0.005 * ref);
    double sampled = 0.0;
    for (double t = from + 0.1; t <= to + 1e-9; t += 0.1) sampled += EvaluateSpray({p}, t, 22.0, depth, 1.0).splashLwc * 0.1;
    std::printf("    splash integral over 1 s, car: fine %.5f, 10 fps erf %.5f, 10 fps point %.5f\n", ref, slow, sampled);
    RR_CHECK(std::fabs(sampled - ref) > 0.2 * ref); // the point sample misses (or double counts) the axle
}

RR_TEST(Spray_AxlesAddUp) {
    const double depth = HeavyTrackDepth();
    const OncomingPass p = Pass(VehicleKind::Truck, 22.0, 3.0);
    const double vrel = 44.0;
    const auto window = [&](double d0, double d1) { return SplashIntegral(p, 22.0, depth, 0.001, p.start + d0 / vrel, p.start + d1 / vrel); };
    const double single = window(3.2, 6.8); // the second axle (5.0 m) alone
    const double tandem = window(11.2, 17.4); // the three axles at 13.0, 14.3 and 15.6 m
    std::printf("    splash of one truck axle %.5f, of the tandem %.5f (x%.2f)\n", single, tandem, tandem / single);
    RR_CHECK_RANGE(tandem / single, 2.7, 3.2);
    // The whole pass: five axles.
    const double all = window(-5.0, 22.0);
    RR_CHECK_RANGE(all / single, 4.6, 5.4);
    // The peak of the tandem is in between (the pulses overlap) and above one axle's.
    double peak1 = 0.0, peak3 = 0.0;
    for (double t = p.start; t < p.start + 0.5; t += 0.0005) {
        const double v = EvaluateSpray({p}, t, 22.0, depth, 1.0).splashLwc;
        if (t < p.start + 9.0 / vrel) peak1 = std::max(peak1, v);
        else peak3 = std::max(peak3, v);
    }
    RR_CHECK(peak3 > 1.4 * peak1);
}

RR_TEST(Spray_TheBodyShieldsTheFarTracks) {
    const double depth = HeavyTrackDepth();
    const OncomingPass p = Pass(VehicleKind::Car, 22.0, 1.0);
    SprayTuning open, shielded, none;
    open.farSideShield = 1.0;
    shielded.farSideShield = 0.3;
    none.farSideShield = 0.0;
    const double t = p.start + 0.9 / 44.0; // on the first axle
    const double a = EvaluateSpray({p}, t, 22.0, depth, 1.0, open).splashLwc;
    const double b = EvaluateSpray({p}, t, 22.0, depth, 1.0, shielded).splashLwc;
    const double c = EvaluateSpray({p}, t, 22.0, depth, 1.0, none).splashLwc;
    RR_CHECK(c > 0.0);
    RR_CHECK_NEAR(b / a, 1.3 / 2.0, 1e-9); // near track whole, far track 0.3 of a track
    RR_CHECK_NEAR(b / c, 1.3, 1e-9);
    // The mist is carried round the body by its wake: not shielded.
    const double d = p.start + 0.3;
    RR_CHECK_NEAR(EvaluateSpray({p}, d, 22.0, depth, 1.0, open).mistLwc, EvaluateSpray({p}, d, 22.0, depth, 1.0, shielded).mistLwc, 1e-12);
}

RR_TEST(Spray_GustFallsWithTheGap) {
    const double depth = HeavyTrackDepth();
    double last = 1e9;
    for (double gap : {0.5, 1.0, 1.5, 2.5, 4.0, 8.0}) {
        const OncomingPass p = Pass(VehicleKind::Truck, 22.0, gap);
        const double g = std::fabs(EvaluateSpray({p}, p.start, 22.0, depth, 1.0).gust.x);
        RR_CHECK(g < last);
        last = g;
    }
    // Exactly exp(-gap / 2) against a gust with no range limit.
    SprayTuning flat;
    flat.gustRange = 1e12;
    const OncomingPass p = Pass(VehicleKind::Truck, 22.0, 3.0);
    const double with = std::fabs(EvaluateSpray({p}, p.start, 22.0, depth, 1.0).gust.x);
    const double without = std::fabs(EvaluateSpray({p}, p.start, 22.0, depth, 1.0, flat).gust.x);
    RR_CHECK_NEAR(with / without, std::exp(-1.5), 1e-9);
    // The erf mean of the air pulse over a frame keeps its area.
    double fine = 0.0, slow = 0.0;
    for (double t = p.start - 0.5; t < p.start + 0.6; t += 0.0005) fine += EvaluateSpray({p}, t, 22.0, depth, 1.0, {}, 0.0005).gust.x * 0.0005;
    for (double t = p.start - 0.5; t < p.start + 0.6; t += 0.1) slow += EvaluateSpray({p}, t, 22.0, depth, 1.0, {}, 0.1).gust.x * 0.1;
    RR_CHECK_NEAR(slow, fine, 0.02 * std::fabs(fine));
}

RR_TEST(Spray_PassSeedsAreStableAndDistinct) {
    OncomingPass a = Pass(VehicleKind::Truck, 22.0);
    a.id = 7;
    a.start = 12.5;
    RR_CHECK(SeedOf(a) != 0u);
    RR_CHECK_EQ(SeedOf(a), SeedOf(a));
    RR_CHECK_EQ(SeedOf(a), PassSeed(7, 12.5));
    a.theirSpeed = 30.0; // other fields do not matter
    a.gap = 4.0;
    RR_CHECK_EQ(SeedOf(a), PassSeed(7, 12.5));
    OncomingPass own = a;
    own.seed = 1234u; // a seed it already has is kept, whatever start does after
    own.start = 13.0;
    RR_CHECK_EQ(SeedOf(own), 1234u);
    RR_CHECK(PassSeed(7, 12.5) != PassSeed(8, 12.5));
    RR_CHECK(PassSeed(7, 12.5) != PassSeed(7, 12.6));
    std::vector<unsigned> seeds;
    for (int id = -50; id < 150; ++id) seeds.push_back(PassSeed(id, 20.0 + 0.37 * id));
    std::sort(seeds.begin(), seeds.end());
    RR_CHECK(std::adjacent_find(seeds.begin(), seeds.end()) == seeds.end());
    // The tracker's test vehicles have their own ids and seeds, kept as the passes are read.
    TrafficTracker tracker;
    tracker.AddSynthetic(VehicleKind::Truck, 22.0, 100.0, -3.0, 5.0, 22.0);
    tracker.AddSynthetic(VehicleKind::Truck, 22.0, 100.0, -3.0, 5.0, 22.0);
    const std::vector<OncomingPass> first = tracker.Passes(5.0, Vec3{}, Euler{}, 22.0, 0.0);
    RR_CHECK_EQ(first.size(), static_cast<size_t>(2));
    RR_CHECK(first[0].id != first[1].id);
    RR_CHECK(first[0].seed != 0u && first[0].seed != first[1].seed);
    const std::vector<OncomingPass> later = tracker.Passes(5.5, Vec3{}, Euler{}, 22.0, 0.0);
    RR_CHECK_EQ(later[0].seed, first[0].seed);
    RR_CHECK_EQ(later[1].id, first[1].id);
}

RR_TEST(Spray_SlapsComeFromClosePassesOnADeepRoad) {
    const double deep = 1.6;
    OncomingPass close = Pass(VehicleKind::Truck, 22.0, 0.5);
    close.id = 3;
    for (double dt : {1.0 / 144.0, 1.0 / 60.0, 1.0 / 30.0, 1.0 / 15.0, 1.0 / 10.0}) {
        const std::vector<SprayWaterSlap> slaps = SlapsOf(close, 22.0, deep, dt);
        RR_CHECK_EQ(slaps.size(), static_cast<size_t>(kMaxSlapsPerPass)); // five axles, every draw under the odds of 1: the first two
        for (const SprayWaterSlap& s : slaps) {
            RR_CHECK_RANGE(s.volumeMl, kSlapMinMl, kSlapMaxMl);
            RR_CHECK_EQ(s.passId, 3);
            RR_CHECK_EQ(s.seed, SeedOf(close));
        }
    }
    // The same slaps, whatever the frame rate: axle, volume and time.
    const std::vector<SprayWaterSlap> ref = SlapsOf(close, 22.0, deep, 1.0 / 144.0);
    for (double dt : {1.0 / 60.0, 1.0 / 15.0, 1.0 / 7.0}) {
        const std::vector<SprayWaterSlap> other = SlapsOf(close, 22.0, deep, dt);
        RR_CHECK_EQ(other.size(), ref.size());
        for (size_t i = 0; i < std::min(other.size(), ref.size()); ++i) {
            RR_CHECK_EQ(other[i].axle, ref[i].axle);
            RR_CHECK_NEAR(other[i].volumeMl, ref[i].volumeMl, 1e-12);
            RR_CHECK_NEAR(other[i].time, ref[i].time, 1e-12);
        }
    }
    RR_CHECK(ref.size() == 2u && ref[0].time < ref[1].time && ref[0].axle < ref[1].axle);
    // A pass at 3 m, a shallow road, no strength, a point sample: nothing.
    RR_CHECK(SlapsOf(Pass(VehicleKind::Truck, 22.0, 3.0), 22.0, deep, 1.0 / 60.0).empty());
    RR_CHECK(SlapsOf(close, 22.0, 0.3, 1.0 / 60.0).empty());
    RR_CHECK(SlapsOf(close, 22.0, deep, 1.0 / 60.0, 0.0).empty());
    RR_CHECK_EQ(EvaluateSpray({close}, close.start + 0.05, 22.0, deep, 1.0).slapCount, 0);
}

RR_TEST(Spray_SlapsNeverExceedTwoAndFollowTheOdds) {
    // Gap 1.0 m on a 1.6 mm road: odds 0.5 per axle. Over many passes: 0, 1 or 2 slaps, all three happen, the mean follows
    // the draws, and the number does not change with the frame rate.
    int histogram[3] = {0, 0, 0};
    double total = 0.0;
    const int passes = 400;
    for (int id = 1; id <= passes; ++id) {
        OncomingPass p = Pass(VehicleKind::Truck, 22.0, 1.0);
        p.id = id;
        p.start = 10.0 + 0.7 * id;
        const size_t n60 = SlapsOf(p, 22.0, 1.6, 1.0 / 60.0).size();
        RR_CHECK(n60 <= static_cast<size_t>(kMaxSlapsPerPass));
        RR_CHECK_EQ(SlapsOf(p, 22.0, 1.6, 1.0 / 15.0).size(), n60);
        if (n60 <= 2) ++histogram[n60];
        total += static_cast<double>(n60);
    }
    // Five draws of 0.5 each, the first two kept: P(0) = 1/32, P(1) = 5/32, P(2) = 26/32 -> mean 1.78.
    std::printf("    slaps per truck pass at odds 0.5: 0: %d, 1: %d, 2: %d of %d, mean %.2f\n", histogram[0], histogram[1], histogram[2], passes, total / passes);
    RR_CHECK(histogram[0] > 0 && histogram[1] > 0 && histogram[2] > 0);
    RR_CHECK_RANGE(total / passes, 1.6, 1.95);
    // A car has two axles: at most two, and fewer with the odds down (gap 1.4 m, 0.9 mm: 0.1 x 0.4).
    int carSlaps = 0;
    for (int id = 1; id <= passes; ++id) {
        OncomingPass p = Pass(VehicleKind::Car, 22.0, 1.4);
        p.id = id;
        p.start = 10.0 + 0.7 * id;
        carSlaps += static_cast<int>(SlapsOf(p, 22.0, 0.9, 1.0 / 60.0).size());
    }
    RR_CHECK(carSlaps < passes * 2 / 10); // expected 0.04 per axle: 32 of 800
}

RR_TEST(Spray_ReportsWhatTheSheetDepositNeeds) {
    const double depth = HeavyTrackDepth();
    OncomingPass p = Pass(VehicleKind::Truck, 22.0, 1.2);
    p.id = 11;
    RR_CHECK_NEAR(PassOnset(p, 22.0), p.start - 3.0 / 44.0, 1e-12);
    const SprayAtCab before = EvaluateSpray({p}, p.start - 5.0, 22.0, depth, 1.0);
    RR_CHECK_NEAR(before.fluxUmPerSecond + before.turbiditySource + Length(before.momentum), 0.0, 1e-12);
    RR_CHECK_EQ(before.passId, 0);
    // On the first axle: the splash dominates the glass's flux; the sweep is the splash's lateral speed (0.3 x 22 m/s).
    const SprayAtCab at = EvaluateSpray({p}, p.start + 1.4 / 44.0, 22.0, depth, 1.0);
    RR_CHECK_EQ(at.passId, 11);
    RR_CHECK_EQ(at.passSeed, SeedOf(p));
    RR_CHECK_NEAR(at.onset, p.start - 3.0 / 44.0, 1e-12);
    RR_CHECK_RANGE(at.sweepSpeed, 1.5, 0.3 * 22.0 + 1e-9);
    RR_CHECK(at.fluxUmPerSecond > 0.0);
    RR_CHECK(at.momentum.z > 0.0);          // streaming back
    RR_CHECK(at.momentum.x * p.side < 0.0); // toward me
    RR_CHECK_NEAR(at.fluxUmPerSecond, kMistCollection * at.mistLwc * Length(at.mistAir) + at.splashLwc * Length(at.splashVelocity), 1e-9);
    // The turbidity follows the splash's impacts alone (the mist adds water, not air).
    RR_CHECK_NEAR(at.turbiditySource, SprayTurbiditySource(at.splashLwc * Length(at.splashVelocity)), 1e-12);
    std::printf("    on the first axle: flux %.1f um/s (splash %.1f), momentum %.3f Pa, sweep %.1f m/s\n", at.fluxUmPerSecond,
                at.splashLwc * Length(at.splashVelocity), Length(at.momentum), at.sweepSpeed);
    RR_CHECK_NEAR(SprayTurbiditySource(0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(SprayTurbiditySource(20.0), 1.0, 1e-12);
    RR_CHECK_NEAR(SprayTurbiditySource(100.0), 5.0, 1e-12);
    // The trail's mist alone, 1.5 s after the last axle: water, but no turbidity.
    const SprayAtCab trail = EvaluateSpray({p}, p.start + 2.0, 22.0, depth, 1.0);
    RR_CHECK(trail.fluxUmPerSecond > 0.0);
    RR_CHECK(trail.turbiditySource < 1e-3 * SprayTurbiditySource(at.splashLwc * Length(at.splashVelocity)));
    // Twice the passes, twice the stress at the same instant.
    OncomingPass q = p;
    q.id = 12;
    const SprayAtCab two = EvaluateSpray({p, q}, p.start + 1.4 / 44.0, 22.0, depth, 1.0);
    RR_CHECK_NEAR(Length(two.momentum), 2.0 * Length(at.momentum), 1e-9 * Length(at.momentum));
}
