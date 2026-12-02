// How far the windshield's simulated rectangle grows past the engine's pane, from the composite's counts of its glass past the
// rectangle (simulation/glass_margins.h). The numbers are those of session e368 (2026-11-15): a windshield of about a million
// pixels at 1080p, one in four counted; the MAN TGX Euro 6's top band a few centimetres high, 1 to 3 % of its glass.

#include "simulation/glass_margins.h"
#include "test_framework.h"

using namespace rr::sim;

namespace {

MarginCounts Glass(std::uint32_t total = 250000) {
    MarginCounts c;
    c.total = total;
    return c;
}

// One estimate's worth of read-backs of the same counts. True when a margin grew in any of them.
bool Estimate(GlassMargins& m, const MarginCounts& c, double sideRoom = 1.0, double topRoom = 1.0) {
    bool grew = false;
    for (int f = 0; f < GlassMargins::kFrames; ++f) grew = m.Add(c, sideRoom, topRoom) || grew;
    return grew;
}

} // namespace

RR_TEST(GlassMargins_NothingPastTheRectangleGrowsNothing) {
    GlassMargins m;
    for (int e = 0; e < 5; ++e) RR_CHECK(!Estimate(m, Glass()));
    RR_CHECK_NEAR(m.Side(), 0.0, 1e-12);
    RR_CHECK_NEAR(m.Top(), 0.0, 1e-12);
    RR_CHECK_EQ(m.Generation(), 0);
}

RR_TEST(GlassMargins_ATopBandGrowsTheTopAfterTwoEstimatesAlike) {
    GlassMargins m;
    MarginCounts c = Glass();
    c.top[0] = 3000; // glass up to 7.5 cm above the rectangle
    c.top[1] = 2500;
    c.top[2] = 900;
    RR_CHECK(!Estimate(m, c)); // the first estimate only asks
    RR_CHECK(Estimate(m, c));
    RR_CHECK_NEAR(m.Top(), 0.10, 1e-9); // 7.5 cm and a centimetre, in whole steps of 5 cm
    RR_CHECK_NEAR(m.Side(), 0.0, 1e-12);
    RR_CHECK_EQ(m.Generation(), 1);
}

RR_TEST(GlassMargins_AFewPixelsGrowNothing) {
    GlassMargins m;
    MarginCounts c = Glass();
    c.side[10] = 5;  // under kLeast a read-back, 30 in the estimate: under the share of 250000 * 6 counted
    c.top[6] = 40;   // 240 in the estimate, the share asks for 450
    for (int e = 0; e < 4; ++e) RR_CHECK(!Estimate(m, c));
    RR_CHECK_NEAR(m.Side(), 0.0, 1e-12);
    RR_CHECK_NEAR(m.Top(), 0.0, 1e-12);
}

RR_TEST(GlassMargins_TheSmallerOfTwoAsksIsTaken) {
    GlassMargins m;
    MarginCounts far = Glass(), near = Glass();
    far.side[9] = 2000;  // 25 cm past the side in one estimate (a frame in the middle of a turn of the head)
    near.side[3] = 2000; // 10 cm in the next
    RR_CHECK(!Estimate(m, far));
    RR_CHECK(Estimate(m, near));
    RR_CHECK_NEAR(m.Side(), 0.15, 1e-9);
}

RR_TEST(GlassMargins_GrowsOnFromTheMarginInForce) {
    GlassMargins m;
    MarginCounts c = Glass();
    c.side[1] = 4000; // 5 cm past
    Estimate(m, c);
    RR_CHECK(Estimate(m, c));
    RR_CHECK_NEAR(m.Side(), 0.10, 1e-9);
    // (the counts are taken anew with the margin in force: the head turned, glass 7.5 cm past the grown rectangle now)
    MarginCounts more = Glass();
    more.side[2] = 4000;
    Estimate(m, more);
    RR_CHECK(Estimate(m, more));
    RR_CHECK_NEAR(m.Side(), 0.20, 1e-9); // 10 + 7.5 + 1 cm, in whole steps
    RR_CHECK_EQ(m.Generation(), 2);
}

RR_TEST(GlassMargins_StopsAtTheRoomAndAtTheMost) {
    GlassMargins m;
    MarginCounts c = Glass();
    c.side[MarginCounts::kSide - 1] = 5000; // glass 60 cm and more past the side
    c.top[MarginCounts::kTop - 1] = 5000;
    for (int e = 0; e < 8; ++e) Estimate(m, c, 0.37, 1.0); // the pane's grids leave 37 cm at the sides
    RR_CHECK_NEAR(m.Side(), 0.35, 1e-9);                  // ... in whole steps
    RR_CHECK_NEAR(m.Top(), GlassMargins::kTopMost, 1e-9);
    const int generation = m.Generation();
    for (int e = 0; e < 4; ++e) RR_CHECK(!Estimate(m, c, 0.37, 1.0)); // at its limits: asks no more
    RR_CHECK_EQ(m.Generation(), generation);
}

RR_TEST(GlassMargins_TheWindshieldBarelyInViewTellsNothing) {
    GlassMargins m;
    MarginCounts c = Glass(2000); // 12000 in the estimate
    c.top[3] = 500;
    for (int e = 0; e < 4; ++e) RR_CHECK(!Estimate(m, c));
    RR_CHECK_NEAR(m.Top(), 0.0, 1e-12);
}

RR_TEST(GlassMargins_TheBottomIsOnlyTold) {
    GlassMargins m;
    MarginCounts c = Glass();
    c.bottom[4] = 3000; // glass 12.5 cm below the rectangle
    for (int e = 0; e < 3; ++e) RR_CHECK(!Estimate(m, c));
    RR_CHECK_NEAR(m.BottomSeen(), 0.125, 1e-9);
    RR_CHECK_NEAR(m.Side(), 0.0, 1e-12);
    RR_CHECK_NEAR(m.Top(), 0.0, 1e-12);
}

RR_TEST(GlassMargins_ResetStartsOver) {
    GlassMargins m;
    MarginCounts c = Glass();
    c.top[1] = 4000;
    Estimate(m, c);
    Estimate(m, c);
    RR_CHECK(m.Top() > 0.0);
    m.Reset();
    RR_CHECK_NEAR(m.Top(), 0.0, 1e-12);
    RR_CHECK_EQ(m.Generation(), 0);
}
