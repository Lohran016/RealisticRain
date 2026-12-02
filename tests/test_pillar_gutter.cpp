#include "test_framework.h"

// The water that leaves the windshield over a side edge (src/simulation/pillar_gutter.*): down the pillar's channel while parked and
// while the channel can carry it; at road speed only the surplus goes round the pillar, late, in a share that grows with the air and
// with a wind toward that side; every microlitre booked. Targets: the design notes, section 5.3.

#include "simulation/pillar_gutter.h"

#include <cmath>
#include <random>

using namespace rr;
using namespace rr::sim;

namespace {

// `seconds` of a steady stream of `ulPerS` over the edge at 60 steps a second; returns the water that reached the door glass.
double Run(PillarGutter& g, int side, double seconds, double ulPerS, double airBack, double toward, double* firstArrival = nullptr) {
    const double dt = 1.0 / 60.0;
    double crossed = 0.0, t = 0.0;
    bool seen = false;
    for (int i = 0; i < static_cast<int>(seconds * 60.0 + 0.5); ++i) {
        g.Add(side, ulPerS * dt, 0.6);
        const auto c = g.Step(side, dt, airBack, toward);
        t += dt;
        if (c.volumeUl > 0.0 && !seen) {
            seen = true;
            if (firstArrival) *firstArrival = t;
        }
        crossed += c.volumeUl;
    }
    return crossed;
}

} // namespace

RR_TEST(PillarGutter_ParkedNothingCrossesWhateverTheWipersThrow) {
    PillarGutter g(PillarGutterFor(10.0));
    // 8 mL/s at the pillar for 10 s (far more than a storm's wipers throw), no air: all of it goes down.
    const double crossed = Run(g, 0, 10.0, 8000.0, 0.0, 0.0);
    RR_CHECK_NEAR(crossed, 0.0, 1e-9);
    RR_CHECK_NEAR(g.Crossed(0), 0.0, 1e-9);
    RR_CHECK(g.Down(0) > 0.99 * (g.In(0) - g.Held(0)));
    RR_CHECK_NEAR(g.Balance(), 0.0, 1e-6);
    // A gale on a parked cab (12 m/s of air) is still under the speed the air takes water round a pillar at.
    PillarGutter gale(PillarGutterFor(10.0));
    RR_CHECK_NEAR(Run(gale, 1, 10.0, 8000.0, 12.0, 1.0), 0.0, 1e-9);
}

RR_TEST(PillarGutter_WhatTheChannelCarriesNeverCrosses) {
    PillarGutter g(PillarGutterFor(10.0));
    // 1 mL/s at 30 m/s of air with the wind toward this side: under the upright cab's 1.5 mL/s.
    RR_CHECK_NEAR(Run(g, 1, 20.0, 1000.0, 30.0, 1.0), 0.0, 1e-9);
    RR_CHECK(g.Held(1) <= g.Params().holdUl + 1e-9);
    RR_CHECK_NEAR(g.Balance(), 0.0, 1e-6);
}

RR_TEST(PillarGutter_TheSurplusCrossesLateAndInItsShare) {
    const PillarGutterParams p = PillarGutterFor(10.0);
    PillarGutter g(p);
    double first = -1.0;
    // 4 mL/s for 30 s at 30 m/s, the wind toward this side: 2.5 mL/s of surplus, the cab's full share of it round the pillar.
    const double crossed = Run(g, 1, 30.0, 4000.0, 30.0, 1.0, &first);
    RR_CHECK(first >= p.delayS);                 // not before the way round the pillar
    RR_CHECK(first < p.delayS + 0.5);            // ... and no later than the channel takes to fill (250 uL at 2.5 mL/s: 0.1 s)
    RR_CHECK(first >= 1.5 && first <= 2.5);      // the target: about 2 s (Li, Hu & Wang 2020), never the old 2-4 frames
    const double surplus = (4000.0 - p.carryUlPerS) * (30.0 - p.delayS) - p.holdUl;
    RR_CHECK_NEAR(crossed / surplus, p.maxShare, 0.03);
    RR_CHECK(crossed < 0.4 * g.In(1));           // most of the edge's water still goes down the pillar
    RR_CHECK_NEAR(g.Balance(), 0.0, 1e-6);
}

RR_TEST(PillarGutter_ShareGrowsWithTheAirAndWithAWindTowardTheSide) {
    PillarGutter g(PillarGutterFor(10.0));
    RR_CHECK_NEAR(g.Share(0.0, 0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(g.Share(13.9, 1.0), 0.0, 1e-12);                // 50 km/h: none yet
    RR_CHECK(g.Share(25.0, 0.0) > 0.0);                            // 90 km/h, no yaw: some
    RR_CHECK(g.Share(25.0, 0.0) < g.Share(36.0, 0.0));             // more at 130 km/h
    RR_CHECK(g.Share(25.0, 0.26) > 1.9 * g.Share(25.0, 0.0));      // 15 deg of yaw toward this side: about twice
    RR_CHECK(g.Share(25.0, -0.26) < 0.4 * g.Share(25.0, 0.0));     // the windward pillar: under half
    RR_CHECK(g.Share(60.0, 1.0) <= g.Params().maxShare + 1e-12);
}

RR_TEST(PillarGutter_ACarsPillarGivesMoreToTheAirThanAnUprightCabs) {
    const PillarGutterParams truck = PillarGutterFor(9.0), car = PillarGutterFor(58.0);
    RR_CHECK(car.carryUlPerS < truck.carryUlPerS);
    RR_CHECK(car.maxShare > truck.maxShare);
    PillarGutter gt(truck), gc(car);
    const double ct = Run(gt, 0, 20.0, 2500.0, 27.0, 0.0), cc = Run(gc, 0, 20.0, 2500.0, 27.0, 0.0);
    RR_CHECK(cc > 2.0 * ct);
    // An upright cab between the two rakes stays an upright cab's up to 15 deg.
    RR_CHECK_NEAR(PillarGutterFor(15.0).carryUlPerS, truck.carryUlPerS, 1e-9);
}

RR_TEST(PillarGutter_HeightFollowsWhatLeftTheGlass) {
    PillarGutter g(PillarGutterFor(10.0));
    const double dt = 1.0 / 60.0;
    double height = 0.0, volume = 0.0;
    for (int i = 0; i < 600; ++i) {
        g.Add(0, 6000.0 * dt, 0.8); // a stream leaving high up the glass
        const auto c = g.Step(0, dt, 30.0, 0.5);
        height += c.heightM * c.volumeUl;
        volume += c.volumeUl;
    }
    RR_CHECK(volume > 0.0);
    RR_CHECK_NEAR(height / volume, 0.8, 1e-6);
}

RR_TEST(PillarGutter_BooksCloseOverARandomDriveAndAClear) {
    PillarGutter g(PillarGutterFor(12.0));
    std::mt19937 rng(20261115u);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    for (int i = 0; i < 20000; ++i) {
        const int side = i & 1;
        const double dt = 0.004 + 0.03 * u(rng);
        if (u(rng) < 0.6) g.Add(side, 200.0 * u(rng) * u(rng), u(rng));
        (void)g.Step(side, dt, 40.0 * u(rng), 2.0 * u(rng) - 1.0);
        if (i == 9000) g.Clear();
    }
    RR_CHECK(g.In(0) > 0.0 && g.In(1) > 0.0);
    RR_CHECK(g.Cleared() > 0.0);
    RR_CHECK_NEAR(g.Balance(), 0.0, 1e-6 * (g.In(0) + g.In(1)));
    g.Clear();
    RR_CHECK_NEAR(g.Held(0) + g.Held(1) + g.Travelling(0) + g.Travelling(1), 0.0, 1e-12);
    RR_CHECK_NEAR(g.Balance(), 0.0, 1e-6 * (g.In(0) + g.In(1)));
}
