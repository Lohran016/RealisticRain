#include "test_framework.h"

#include "simulation/cover_decision.h"

using namespace rr::sim;

RR_TEST(CoverDecision_HalfTheSamplesNearDoesNotFlicker) {
    // The user's log (2026-11-04, 23:40): 9 to 15 of 19-22 samples near, flipping between readings - at a hard 50 % the
    // decision changed several times a second.
    CoverDecision c;
    const unsigned nearCounts[] = {15, 10, 11, 10, 11, 9, 10, 9, 10, 9, 10, 8, 10, 8, 11, 8, 12};
    int changes = 0;
    double t = 0.0;
    for (unsigned n : nearCounts) {
        changes += c.Step(n, 20, t) ? 1 : 0;
        t += 0.05;
    }
    RR_CHECK(changes == 0);
    RR_CHECK(!c.covered);
}

RR_TEST(CoverDecision_BridgeCoversAfterThreeReadings) {
    CoverDecision c;
    RR_CHECK(!c.Step(18, 20, 0.0));
    RR_CHECK(!c.Step(18, 20, 0.1));
    RR_CHECK(c.Step(19, 20, 0.2));
    RR_CHECK(c.covered);
    // Out from under it: open after three readings below 35 %.
    c.Step(2, 20, 1.0);
    c.Step(1, 20, 1.1);
    RR_CHECK(c.covered);
    RR_CHECK(c.Step(0, 20, 1.2));
    RR_CHECK(!c.covered);
}

RR_TEST(CoverDecision_NoEvidenceForAWhileIsOpen) {
    // Covered, then no usable samples (the zoom, the head down): open again after 3 s, not held for ever (27 s in the log).
    CoverDecision c;
    for (int i = 0; i < 3; ++i) c.Step(20, 20, 0.1 * i);
    RR_CHECK(c.covered);
    RR_CHECK(!c.Step(0, 0, 1.0));
    RR_CHECK(!c.Step(0, 0, 3.0));
    RR_CHECK(c.covered);
    RR_CHECK(c.Step(0, 0, 3.5));
    RR_CHECK(!c.covered);
}
