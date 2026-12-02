// The water the vehicle ahead throws onto the glass (src/simulation/follow_spray.h): the study's numbers (the design notes,
// spray_physics.md table 6.3) held here, so that a change of the model shows.

#include <cmath>
#include <vector>

#include "common/fxw_spray.hlsli"
#include "simulation/follow_spray.h"
#include "test_framework.h"

using namespace rr::sim;

namespace {

// A truck's windshield (1.7-2.9 m, L 0.8 m), my speed = the lead's, 0.5 mm in the wheel tracks: the flux on the band at my centre line.
double Band(LeadKind kind, double gapM, double leadKmh, double myKmh, double roadMm = 0.5, double lateral = 0.0, double crosswind = 0.0,
            double strength = 1.0) {
    LeadVehicle l;
    l.kind = kind;
    l.gap = gapM;
    l.speed = leadKmh / 3.6;
    l.lateral = lateral;
    FollowSprayArgs a;
    a.mySpeed = myKmh / 3.6;
    a.roadWaterMm = roadMm;
    a.crosswind = crosswind;
    a.strength = strength;
    const FollowSpray s = EvaluateFollowSpray({l}, a);
    return SprayOnBand(s, a.glass, 0.0);
}

// A time gap (s) at 90 km/h as metres.
double Gap(double seconds) { return seconds * 25.0; }

} // namespace

RR_TEST(FollowSpray_SemiAt90MatchesTheStudysTable) {
    // spray_physics.md 6.3.1 (truck windshield, semi): 0.5 s 34.7, 1 s 18.9, 2 s 7.7, 4 s 2.5 um/s.
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(0.5), 90, 90), 34.7, 3.5);
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(1.0), 90, 90), 18.9, 1.9);
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(2.0), 90, 90), 7.7, 0.8);
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(4.0), 90, 90), 2.5, 0.25);
    // The other classes at 1 s: bus 13.1, van 8.2, car 3.9.
    RR_CHECK_NEAR(Band(LeadKind::Bus, Gap(1.0), 90, 90), 13.1, 1.4);
    RR_CHECK_NEAR(Band(LeadKind::Van, Gap(1.0), 90, 90), 8.2, 1.0);
    RR_CHECK_NEAR(Band(LeadKind::Car, Gap(1.0), 90, 90), 3.9, 0.6);
    // Bigger, faster and closer: more.
    RR_CHECK(Band(LeadKind::Semi, Gap(1.0), 90, 90) > Band(LeadKind::Bus, Gap(1.0), 90, 90));
    RR_CHECK(Band(LeadKind::Semi, Gap(1.0), 90, 90) > Band(LeadKind::Semi, Gap(1.5), 90, 90));
}

RR_TEST(FollowSpray_TheBinsShareAsTheStudySays) {
    LeadVehicle l;
    l.gap = Gap(1.0);
    l.speed = 25.0;
    FollowSprayArgs a;
    a.mySpeed = 25.0;
    const FollowSpray s = EvaluateFollowSpray({l}, a);
    RR_CHECK(s.active);
    const double t = s.Total();
    // 3 / 50 / 47 % at tau = 1 s.
    RR_CHECK_NEAR(s.flux[0] / t, 0.03, 0.02);
    RR_CHECK_NEAR(s.flux[1] / t, 0.50, 0.06);
    RR_CHECK_NEAR(s.flux[2] / t, 0.47, 0.06);
    RR_CHECK_NEAR(s.diameterUm[2], 500.0, 1.0);
    RR_CHECK_NEAR(s.tau, 25.0 / (0.85 * 25.0), 1e-9);
}

RR_TEST(FollowSpray_SpeedLawNothingSlowTwiceFrom90To110) {
    // spray_physics.md 6.3.2 (tau = 1 s, my speed = the lead's): 30 km/h 0, 90 km/h 22.4, 110 km/h 45.3.
    const double at30 = Band(LeadKind::Semi, 0.85 * 30.0 / 3.6, 30, 30);
    const double at90 = Band(LeadKind::Semi, 0.85 * 25.0, 90, 90);
    const double at110 = Band(LeadKind::Semi, 0.85 * 110.0 / 3.6, 110, 110);
    RR_CHECK(at30 < 0.05);
    RR_CHECK_NEAR(at90, 22.4, 2.2);
    RR_CHECK_NEAR(at110 / at90, 45.3 / 22.4, 0.2);
    // Standing behind a standing truck: nothing.
    RR_CHECK_NEAR(Band(LeadKind::Semi, 10.0, 0.0, 0.0), 0.0, 1e-12);
}

RR_TEST(FollowSpray_CrosswindDriftsItAwayAndALaneAsideTakesLittle) {
    // 6.3.4: same lane, tau = 1 s, 4 m/s of crosswind: 4.8 of 22.4 um/s.
    const double still = Band(LeadKind::Semi, 0.85 * 25.0, 90, 90);
    const double wind = Band(LeadKind::Semi, 0.85 * 25.0, 90, 90, 0.5, 0.0, 4.0);
    RR_CHECK_NEAR(wind / still, 4.8 / 22.4, 0.04);
    // The overtaking lane (3.6 m across), tau = 0.5 s, no wind: 13 % of the on-axis value; 3 m/s toward me: half.
    const double gap = 0.5 * 0.85 * 25.0;
    const double onAxis = Band(LeadKind::Semi, gap, 90, 90);
    RR_CHECK_NEAR(Band(LeadKind::Semi, gap, 90, 90, 0.5, 3.6) / onAxis, 0.13, 0.04);
    RR_CHECK_NEAR(Band(LeadKind::Semi, gap, 90, 90, 0.5, 3.6, -3.0) / onAxis, 0.50, 0.08);
}

RR_TEST(FollowSpray_TheRoadsWaterAndTheSettingScaleIt) {
    // 6.3.3: the road still wet after the rain (texture full: h_avail 0.175 mm) gives 7.6 um/s at a 1 s gap; a dry road nothing.
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(1.0), 90, 90, 0.25 * 0.7), 7.6, 0.8);
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(1.0), 90, 90, 0.0), 0.0, 1e-12);
    // [Visual] VehicleSpray: 0 nothing, 2 twice.
    const double one = Band(LeadKind::Semi, Gap(1.0), 90, 90);
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(1.0), 90, 90, 0.5, 0.0, 0.0, 0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(Band(LeadKind::Semi, Gap(1.0), 90, 90, 0.5, 0.0, 0.0, 2.0), 2.0 * one, 1e-9);
    // Alongside or behind it (gap <= 0): no plume.
    RR_CHECK_NEAR(Band(LeadKind::Semi, -3.0, 90, 90), 0.0, 1e-12);
}

RR_TEST(FollowSpray_ACarsCloudWetsOnlyTheLowerGlassUpClose) {
    LeadVehicle l;
    l.kind = LeadKind::Car;
    l.gap = 0.5 * 0.85 * 25.0;
    l.speed = 25.0;
    FollowSprayArgs a;
    a.mySpeed = 25.0;
    const FollowSpray s = EvaluateFollowSpray({l}, a);
    RR_CHECK(s.active);
    // Its cloud top at tau 0.5 s: 1.45 + 0.25 = 1.70 m - the truck's glass bottom: the lower part takes most of it.
    RR_CHECK_NEAR(s.cloudTop, 1.70, 1e-9);
    RR_CHECK(SprayHeightShare(1.8, s.cloudTop) > 0.9);
    RR_CHECK(SprayHeightShare(2.8, s.cloudTop) < 0.05);
    // On a car's own windshield (0.9-1.3 m) it all lands.
    RR_CHECK_NEAR(SprayHeightMean(0.9, 1.3, s.cloudTop), 1.0, 1e-9);
}

RR_TEST(FollowSpray_MicroRatesAndCandidates) {
    // The semi at 1 s: about 0.6 um/s of mist and 9.5 um/s of medium drops - half the glass spotted in about a second (t50 = ln 2 / k).
    const SprayMicro m = SprayMicroRates(0.6, 9.5);
    RR_CHECK_NEAR(m.deposit, 1.5 * 0.6 * 6.25 / 50.0 + 1.5 * 9.5 * 6.25 / 150.0, 1e-9);
    RR_CHECK(std::log(2.0) / m.deposit > 0.6 && std::log(2.0) / m.deposit < 1.4);
    RR_CHECK(m.radiusMm > 0.06 && m.radiusMm < 0.19);
    RR_CHECK_NEAR(SprayMicroRates(0.0, 0.0).deposit, 0.0, 1e-12);
    // The coarse drops tried a second grow with the flux and the area; their size with their diameter, within the small drops' range.
    RR_CHECK_NEAR(SprayCoarseCandidates(9.0, 2.0), kSprayCandidatesPerUm * 18.0, 1e-9);
    RR_CHECK(SprayCoarseSize(1000.0) > SprayCoarseSize(250.0));
    RR_CHECK(SprayCoarseSize(250.0) >= 0.12 && SprayCoarseSize(1000.0) <= 0.6);
}

RR_TEST(FollowSpray_PulseStaysInItsRangeAndIsSmooth) {
    double before = SprayPulse(0.0, 7u), most = 0.0;
    for (double t = 0.0; t < 60.0; t += 0.01) {
        const double p = SprayPulse(t, 7u);
        RR_CHECK(p >= 0.5 && p <= 1.5);
        most = std::max(most, std::fabs(p - before));
        before = p;
    }
    RR_CHECK(most < 0.02); // (no jumps from one hundredth of a second to the next)
    RR_CHECK(std::fabs(SprayPulse(10.0, 7u) - SprayPulse(10.0, 8u)) > 1e-6); // (each source its own)
}

// How the cloud shares out over a pane (shaders/common/fxw_spray.hlsli FxSprayShare, the shaders' own function): 1 at the pane's middle
// under a cloud over all of it, the lower glass under a car's low cloud, the near side of a cloud passing beside, never over the cap.
RR_TEST(FollowSpray_TheGlassShareFollowsTheCloud) {
    using rr::hlsl::float4;
    using rr::hlsl::FxSprayShare;
    const float4 lateral(0.0f, 2.0f, 3.0f, 0.0f);
    const float4 high(1.7f, 2.9f, 5.0f, 1.0f); // (a semi's cloud, over all of a truck's windshield)
    RR_CHECK_NEAR(FxSprayShare(0.5f, 0.0f, high, lateral), 1.0, 1e-6);
    RR_CHECK_NEAR(FxSprayShare(0.0f, 0.9f, high, lateral), FxSprayShare(1.0f, -0.9f, high, lateral), 1e-6);
    const float mean = static_cast<float>(SprayHeightMean(1.7, 2.9, 1.8));
    const float4 low(1.7f, 2.9f, 1.8f, 1.0f / mean); // (a car's, 1.8 m: the lower glass)
    RR_CHECK(FxSprayShare(1.0f, 0.0f, low, lateral) > 10.0f * FxSprayShare(0.0f, 0.0f, low, lateral));
    // (its mean down the pane is 1: the CPU's flux is the pane's mean)
    double sum = 0.0;
    for (int i = 0; i < 200; ++i) sum += FxSprayShare((i + 0.5f) / 200.0f, 0.0f, low, lateral);
    RR_CHECK_NEAR(sum / 200.0, 1.0, 0.03);
    const float4 beside(1.5f, 1.5f, 3.0f, 0.0f); // (the axis 1.5 m to the right)
    RR_CHECK(FxSprayShare(0.5f, 1.0f, high, beside) > FxSprayShare(0.5f, -1.0f, high, beside));
    RR_CHECK(FxSprayShare(0.5f, 1.2f, high, beside) <= 3.0f + 1e-5f);
}
