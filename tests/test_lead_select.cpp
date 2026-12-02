// Who is ahead of my truck (src/simulation/lead_select.h): the leads the spray of the vehicle ahead takes from the game's traffic.

#include <cmath>
#include <vector>

#include "simulation/lead_select.h"
#include "test_framework.h"

using namespace rr;
using namespace rr::sim;

namespace {

MyVehicle Me(double headingRot = 0.0, double speed = 25.0, double yawRate = 0.0) {
    MyVehicle m;
    m.position = {100.0, 10.0, -200.0};
    m.orientation = {headingRot, 0.0, 0.0};
    m.windshield = {0.0, 1.7, -2.0}; // (2 m ahead of my origin)
    m.speed = speed;
    m.yawRate = yawRate;
    return m;
}

// A vehicle placed in my frame (x right, y up, z backward), facing my way unless turned (rad about the vertical).
WorldVehicle At(const MyVehicle& me, Vec3 local, double length, double height, bool trailer = false, double turn = 0.0, std::uint64_t id = 7) {
    WorldVehicle v;
    v.id = id;
    v.position = me.position + Rotate(me.orientation, local);
    v.forward = Rotate(me.orientation, Vec3{-std::sin(turn), 0.0, -std::cos(turn)});
    v.length = length;
    v.height = height;
    v.width = 2.5;
    v.speed = 25.0;
    v.hasTrailer = trailer;
    return v;
}

} // namespace

RR_TEST(LeadSelect_ASemiAheadInMyLane) {
    const MyVehicle me = Me();
    LeadVehicle l;
    // Its centre 40 m ahead of my origin, 16.5 m long: its rear 31.75 m ahead of my origin, 29.75 m ahead of my windshield.
    RR_CHECK(LeadInMyFrame(At(me, {0.0, 2.0, -40.0}, 16.5, 4.0, true), me, {}, l));
    RR_CHECK_NEAR(l.gap, 29.75, 1e-6);
    RR_CHECK_NEAR(l.lateral, 0.0, 1e-6);
    RR_CHECK_NEAR(l.speed, 25.0, 1e-6);
    RR_CHECK(l.kind == LeadKind::Semi);
    // The same with my truck turned west (a quarter turn): the frame follows me.
    const MyVehicle west = Me(0.25);
    RR_CHECK(LeadInMyFrame(At(west, {0.0, 2.0, -40.0}, 16.5, 4.0, true), west, {}, l));
    RR_CHECK_NEAR(l.gap, 29.75, 1e-6);
}

RR_TEST(LeadSelect_NotLeads) {
    const MyVehicle me = Me();
    LeadVehicle l;
    RR_CHECK(!LeadInMyFrame(At(me, {0.0, 2.0, 30.0}, 16.5, 4.0), me, {}, l));                 // behind me
    RR_CHECK(!LeadInMyFrame(At(me, {-3.6, 2.0, -40.0}, 16.5, 4.0, true, 3.14159), me, {}, l)); // coming the other way
    RR_CHECK(!LeadInMyFrame(At(me, {12.0, 2.0, -40.0}, 4.5, 1.5), me, {}, l));                 // on a road beside
    RR_CHECK(!LeadInMyFrame(At(me, {0.0, 9.0, -40.0}, 4.5, 1.5), me, {}, l));                  // on an overpass
    RR_CHECK(!LeadInMyFrame(At(me, {0.0, 2.0, -200.0}, 16.5, 4.0), me, {}, l));                // too far
    WorldVehicle parked = At(me, {0.0, 2.0, -40.0}, 4.5, 1.5);
    parked.parked = true;
    RR_CHECK(!LeadInMyFrame(parked, me, {}, l));
    RR_CHECK(!LeadInMyFrame(At(me, {0.0, 2.0, -40.0}, 4.5, 1.5, false, 0.9), me, {}, l));      // crossing at 52 degrees
}

RR_TEST(LeadSelect_TheNextLaneAndACurve) {
    LeadVehicle l;
    const MyVehicle me = Me();
    RR_CHECK(LeadInMyFrame(At(me, {3.6, 2.0, -30.0}, 4.5, 1.5), me, {}, l));
    RR_CHECK_NEAR(l.lateral, 3.6, 1e-6);
    RR_CHECK(l.kind == LeadKind::Car);
    // Turning left (yaw 0.25 rad/s at 25 m/s: k = 0.01 /m): 50 m ahead my path lies 12.5 m to the left - a truck there is in my lane.
    const MyVehicle curving = Me(0.0, 25.0, 0.25);
    RR_CHECK(LeadInMyFrame(At(curving, {-12.5, 2.0, -50.0}, 16.5, 4.0, true), curving, {}, l));
    RR_CHECK_NEAR(l.lateral, 0.0, 1e-6);
    // ... and one straight ahead is then off my path.
    RR_CHECK(!LeadInMyFrame(At(curving, {0.0, 2.0, -50.0}, 4.5, 1.5), curving, {}, l));
}

RR_TEST(LeadSelect_KindBySize) {
    RR_CHECK(LeadKindOfSize(4.5, 1.5, false) == LeadKind::Car);
    RR_CHECK(LeadKindOfSize(6.0, 2.5, false) == LeadKind::Van);
    RR_CHECK(LeadKindOfSize(12.0, 3.4, false) == LeadKind::Bus);
    RR_CHECK(LeadKindOfSize(16.5, 4.0, true) == LeadKind::Semi);
    RR_CHECK(LeadKindOfSize(8.0, 3.6, true) == LeadKind::Semi);
}

RR_TEST(LeadSelect_FadesInHoldsFadesOutAndLeavesMineOut) {
    const MyVehicle me = Me();
    LeadSelector sel;
    const std::vector<WorldVehicle> one{At(me, {0.0, 2.0, -40.0}, 16.5, 4.0, true)};
    double t = 0.0;
    // Fading in over 0.4 s.
    sel.Update(t, one, me, {});
    for (int i = 0; i < 2; ++i) sel.Update(t += 0.1, one, me, {});
    RR_CHECK(sel.Leads().size() == 1u);
    RR_CHECK_NEAR(sel.Leads()[0].weight, 0.5, 1e-6);
    for (int i = 0; i < 4; ++i) sel.Update(t += 0.1, one, me, {});
    RR_CHECK_NEAR(sel.Leads()[0].weight, 1.0, 1e-6);
    // Not seen for 0.8 s: held.
    for (int i = 0; i < 8; ++i) sel.Update(t += 0.1, {}, me, {});
    RR_CHECK(sel.Leads().size() == 1u);
    RR_CHECK_NEAR(sel.Leads()[0].weight, 1.0, 1e-6);
    // Past the hold: fading out, then gone.
    for (int i = 0; i < 4; ++i) sel.Update(t += 0.1, {}, me, {});
    RR_CHECK(sel.Leads().empty() || sel.Leads()[0].weight < 0.8);
    for (int i = 0; i < 6; ++i) sel.Update(t += 0.1, {}, me, {});
    RR_CHECK(sel.Leads().empty());
    // My own trailer (its id passed as mine) is never a lead; the nearest comes first.
    LeadSelector two;
    std::vector<WorldVehicle> world{At(me, {0.0, 2.0, -80.0}, 4.5, 1.5, false, 0.0, 1), At(me, {0.0, 2.0, -30.0}, 16.5, 4.0, true, 0.0, 2),
                                    At(me, {0.0, 2.0, -15.0}, 13.6, 4.0, false, 0.0, 3)};
    for (int i = 0; i < 6; ++i) two.Update(0.1 * i, world, me, {3});
    RR_CHECK(two.Leads().size() == 2u);
    RR_CHECK(two.Leads()[0].kind == LeadKind::Semi);
    RR_CHECK(two.Leads()[1].kind == LeadKind::Car);
}
