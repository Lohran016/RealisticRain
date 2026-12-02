// The cab's glass among the engine's panes of a side wall, and how it is joined to the door window (simulation/cab_panes.h).
// The rectangles are the game's own panes (Euro Truck Simulator 2 1.62.3.3, the plugin's log of 2026-11-14): interior model
// space with the driver's default eye at the origin; along the left wall u = -z (forward), v = y.

#include "simulation/cab_panes.h"
#include "test_framework.h"

using namespace rr::sim;

namespace {

// A pane by its centre along the wall (model z), its centre's height and its size.
PaneRect Pane(int index, double centreZ, double centreY, double width, double height) {
    return PaneRect{-centreZ - 0.5 * width, -centreZ + 0.5 * width, centreY - 0.5 * height, centreY + 0.5 * height, index};
}

} // namespace

RR_TEST(CabPanes_TheZoneIsTheGlassBesideTheDriver) {
    RR_CHECK(CabZonePane(-0.448, -0.253));  // Scania Touring l_op_w (the driver's sliding glass)
    RR_CHECK(CabZonePane(-0.544, -0.086));  // Scania Touring l_st_w (the fixed glass round it)
    RR_CHECK(CabZonePane(-0.685, -0.044));  // Iveco Stralis l1_glasspane (the vent window ahead of the door glass)
    RR_CHECK(CabZonePane(+0.221, -0.272));  // Volvo 9700 bdrv_gpane (right behind the driver's window)
    RR_CHECK(CabZonePane(-0.527, -1.221));  // Scania Touring r_bot (the door's lower glass)
    RR_CHECK(!CabZonePane(+0.682, +0.485)); // MAN Lion's Coach l_passide1: the first passenger window, a metre long, begins beside the driver
    RR_CHECK(!CabZonePane(+0.772, +0.547)); // Scania Touring l_side_1
    RR_CHECK(!CabZonePane(+0.550, -0.199)); // Volvo 9700 stairs_gpane (its middle behind the driver: the salon's rule)
    RR_CHECK(!CabZonePane(+5.196, -0.217)); // Volvo 9700 r_side
}

RR_TEST(CabPanes_ASlidingGlassInsideFixedGlassIsOneWindow) {
    // Scania Touring, the driver's wall: l_op_w 0.464 x 0.529 m inside l_st_w 0.750 x 0.968 m.
    const PaneRect door = Pane(3, -0.448, -0.253, 0.464, 0.529);
    const CabJoin j = JoinCabPanes(door, {Pane(2, -0.544, -0.086, 0.750, 0.968)});
    RR_CHECK_EQ(j.joined.size(), static_cast<size_t>(1));
    RR_CHECK_EQ(j.cabPane, -1);
    RR_CHECK_NEAR(j.window.u1 - j.window.u0, 0.750, 1e-9);
    RR_CHECK_NEAR(j.window.v1 - j.window.v0, 0.968, 1e-9);
}

RR_TEST(CabPanes_AVentWindowJoinsTheDoorGlass) {
    // Iveco Stralis: the door glass 0.490 x 0.750 m and the vent window 0.385 x 0.792 m ahead of it, 2 cm between them.
    const PaneRect door = Pane(2, -0.223, -0.016, 0.490, 0.750);
    const CabJoin j = JoinCabPanes(door, {Pane(4, -0.685, -0.044, 0.385, 0.792)});
    RR_CHECK_EQ(j.joined.size(), static_cast<size_t>(1));
    RR_CHECK_EQ(j.cabPane, -1);
    RR_CHECK_NEAR(j.window.u1 - j.window.u0, 0.8995, 1e-3);
    RR_CHECK_NEAR(j.window.u0, door.u0, 1e-9); // (the door glass's rear end stands; the window grew forward)
}

RR_TEST(CabPanes_APaneTooFarAlongTheWallIsThePaneOfItsOwn) {
    // Volvo 9700, the driver's wall: drv_window 0.422 x 0.700 m, the fixed glass drv_w_nm 0.875 x 0.851 m over it and ahead of it,
    // bdrv_gpane 0.330 x 0.740 m behind them - joined, the three would run 1.35 m.
    const PaneRect door = Pane(2, -0.332, -0.250, 0.422, 0.700);
    const CabJoin j = JoinCabPanes(door, {Pane(6, +0.221, -0.272, 0.330, 0.740), Pane(3, -0.526, -0.202, 0.875, 0.851)});
    RR_CHECK_EQ(j.joined.size(), static_cast<size_t>(1));
    RR_CHECK_EQ(j.joined[0], 3); // (the nearest first, whatever the order they came in)
    RR_CHECK_EQ(j.cabPane, 6);
    RR_CHECK_NEAR(j.window.u1 - j.window.u0, 0.875, 1e-9);
}

RR_TEST(CabPanes_ADoorsLowerGlassJoinsWhileTheWindowStaysADoorHigh) {
    // Scania Touring's entry door: r_top 0.640 x 0.840 m and r_bot 0.640 x 0.270 m under it (their middles 1.11 m apart).
    const PaneRect door = Pane(4, -0.548, -0.110, 0.640, 0.840);
    const CabJoin j = JoinCabPanes(door, {Pane(5, -0.527, -1.221, 0.640, 0.270)});
    RR_CHECK_EQ(j.joined.size(), static_cast<size_t>(1));
    RR_CHECK(j.window.v1 - j.window.v0 <= kJoinHeight);
    // ...and a pane that would make the window taller than a door is left a pane of its own.
    const CabJoin k = JoinCabPanes(door, {Pane(9, -0.548, -1.60, 0.640, 0.60)});
    RR_CHECK_EQ(k.joined.size(), static_cast<size_t>(0));
    RR_CHECK_EQ(k.cabPane, 9);
}

RR_TEST(CabPanes_TheSecondSideWindowIsThePaneNearestBehindTheDriver) {
    // (panes as the engine gave them in American Truck Simulator 1.62, session a334: middle z behind the eye, y, length)
    // Ford Crown Victoria, right wall: the rear door glass 0.80 m long, 0.538 m behind the eye. Its left wall has none.
    RR_CHECK_EQ(SecondSidePane({{+0.538, -0.012, 0.800, 4}}), 4);
    RR_CHECK_EQ(SecondSidePane({}), -1);
    // Ford Bronco, left wall: the rear door glass (0.485 m behind) and the quarter window behind it (1.380 m).
    RR_CHECK_EQ(SecondSidePane({{+1.380, +0.035, 0.732, 6}, {+0.485, -0.024, 0.809, 4}}), 4);
    // Kenworth W900, right wall: the sleeper's window (1.328 m behind) and the narrow one over it, 0.70 m above the eye.
    RR_CHECK_EQ(SecondSidePane({{+1.328, -0.288, 0.600, 5}, {+1.184, +0.698, 0.750, 7}}), 5);
    // A pane beside the driver is the cab's own (JoinCabPanes), never this.
    RR_CHECK_EQ(SecondSidePane({{-0.346, -0.026, 0.844, 2}, {+0.221, -0.272, 0.330, 6}}), -1);
    // A coach's passengers' glass: one long strip (the MAN Lion's Coach), or many panes (the Scania Touring).
    RR_CHECK_EQ(SecondSidePane({{+0.68, 0.0, 1.00, 3}, {+4.5, 0.0, 7.56, 4}}), -1);
    RR_CHECK_EQ(SecondSidePane({{+0.8, 0.0, 1.1, 3}, {+2.0, 0.0, 1.1, 4}, {+3.2, 0.0, 1.1, 5}, {+4.4, 0.0, 1.1, 6}}), -1);
    // A window far back in a long cab is not a door's second glass.
    RR_CHECK_EQ(SecondSidePane({{+2.4, 0.0, 0.6, 9}}), -1);
}
