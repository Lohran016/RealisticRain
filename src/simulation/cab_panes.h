#pragma once
// Which of the engine's glass panes of a side wall belong to the cab - the glass beside the driver, simulated whatever the
// player sets for the passengers' windows - and how they are joined to the door window (2026-11-14; RainSystem::Impl::
// UpdateEngineDoors). Plain arithmetic on the panes' places in the interior model (the driver's default eye at its origin, z
// back), tested with the panes of the game's own vehicles (tests/test_cab_panes.cpp).

#include <algorithm>
#include <cmath>
#include <vector>

namespace rr::sim {

// A pane is the cab's when its middle lies beside the driver: no farther behind the eye than `behind` (the salon's rule turned
// round: behind that the glass is the passengers'), within `ahead` in front of it, and no higher or lower than `reachY`.
// The MAN Lion's Coach's first passenger window (l_passide1) begins beside the driver and is a metre long - its middle, 0.68 m
// behind the eye, tells it; the Volvo 9700's glass behind the driver's window (bdrv_gpane, 0.22 m behind) is the cab's.
inline constexpr double kCabBehind = 0.30, kCabAhead = 2.2, kCabReachY = 1.6;
inline bool CabZonePane(double centreZ, double centreY) { return centreZ <= kCabBehind && centreZ >= -kCabAhead && std::fabs(centreY) <= kCabReachY; }

// A pane's rectangle in the door window's plane (u along the wall, v up).
struct PaneRect {
    double u0 = 0.0, u1 = 0.0, v0 = 0.0, v1 = 0.0;
    int index = -1; // the pane, as the caller numbers it
    double Area() const { return std::max(0.0, u1 - u0) * std::max(0.0, v1 - v0); }
};

struct CabJoin {
    PaneRect window;         // the door window's rectangle: the door pane's with the panes joined to it
    std::vector<int> joined; // the panes joined (their glass stands, the door pane's opens)
    int cabPane = -1;        // the largest pane too far along the wall to join: a pane of its own (-1: none)
};

// The door pane `door` with the wall's other cab panes on its plane, the nearest first: each is joined while the rectangle
// stays within maxLength x maxHeight - the fixed glass a sliding glass lies inside (the Scania Touring), a vent window ahead
// of the door glass (the Iveco Stralis), a door's lower glass. Of those that do not fit, the largest is the cab pane.
inline constexpr double kJoinLength = 1.25, kJoinHeight = 1.7; // m
inline CabJoin JoinCabPanes(const PaneRect& door, std::vector<PaneRect> others, double maxLength = kJoinLength, double maxHeight = kJoinHeight) {
    auto gap = [&door](const PaneRect& r) {
        return std::max({0.0, r.u0 - door.u1, door.u0 - r.u1}) + std::max({0.0, r.v0 - door.v1, door.v0 - r.v1});
    };
    std::stable_sort(others.begin(), others.end(), [&gap](const PaneRect& a, const PaneRect& b) { return gap(a) < gap(b); });
    CabJoin out;
    out.window = door;
    double cabArea = 0.0;
    for (const PaneRect& r : others) {
        const double u0 = std::min(out.window.u0, r.u0), u1 = std::max(out.window.u1, r.u1);
        const double v0 = std::min(out.window.v0, r.v0), v1 = std::max(out.window.v1, r.v1);
        if (u1 - u0 <= maxLength && v1 - v0 <= maxHeight) {
            out.window.u0 = u0;
            out.window.u1 = u1;
            out.window.v0 = v0;
            out.window.v1 = v1;
            out.joined.push_back(r.index);
        } else if (r.Area() > cabArea) {
            cabArea = r.Area();
            out.cabPane = r.index;
        }
    }
    return out;
}

// A wall's second window on a vehicle with no passengers' salon - a car's rear door glass, a sleeper's side window (2026-11-14):
// of the engine's panes of that wall whose middle lies behind the cab's zone, the one nearest the driver, at the eye's height.
// It takes the cab window slot of its side as a pane of its own, placed by the engine as the door window is (before, such a
// window had a pane only once a view had measured its glass - and the Ford Crown Victoria's rear door windows never had a sound
// one: 27 cells, a plane through the cabin's middle). The game declares some of them on one wall only (the Crown Victoria's
// right rear door, the Kenworth W900's right sleeper window): the caller lays the other wall's as its mirror image.
// Not on a coach - a wall with a pane longer than kSecondLength behind the driver (the MAN Lion's Coach's strip), or with more
// than kSecondMost panes there (the Scania Touring's, the Volvo 9700's): those are the salon's, by its own rules and the
// player's switch.
struct WallPane {
    double z = 0.0, y = 0.0; // its middle in the interior model (the eye at its origin, z back, y up)
    double length = 0.0;     // along the wall (m)
    int index = -1;          // the pane, as the caller numbers it
};
inline constexpr double kSecondReach = 1.9;   // m behind the eye at most: a crew cab's rear door glass lies 0.5-0.7 m behind, a sleeper's 1.3 m
inline constexpr double kSecondLength = 1.3;  // m
inline constexpr double kSecondReachY = 0.6;  // m from the eye's height: an upper sleeper window, a door's lower glass are other slots'
inline constexpr int kSecondMost = 3;
inline int SecondSidePane(const std::vector<WallPane>& wall) {
    int found = -1, behind = 0;
    double nearest = 1e9;
    for (const WallPane& p : wall) {
        if (p.z <= kCabBehind) continue; // (the cab's own: JoinCabPanes)
        if (p.length > kSecondLength) return -1;
        ++behind;
        if (p.z > kSecondReach || std::fabs(p.y) > kSecondReachY) continue;
        if (p.z < nearest) nearest = p.z, found = p.index;
    }
    return behind <= kSecondMost ? found : -1;
}

} // namespace rr::sim
