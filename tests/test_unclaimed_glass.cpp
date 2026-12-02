#include "test_framework.h"

#include <cmath>
#include <vector>

#include "simulation/unclaimed_glass.h"

using namespace rr;
using namespace rr::sim;

namespace {
// A camera at the origin looking along -Z (cabin space: x right, y up, z back), 90 deg wide, 16:9.
CameraModel Camera() {
    CameraModel c;
    c.eye = Vec3{0.0, 0.0, 0.0};
    c.right = Vec3{1.0, 0.0, 0.0};
    c.up = Vec3{0.0, 1.0, 0.0};
    c.forward = Vec3{0.0, 0.0, -1.0};
    c.tanHalfFovX = 1.0;
    c.tanHalfFovY = 1.0 / (16.0 / 9.0);
    return c;
}
// A grid whose left half shows glass 1 m ahead and the outside 20 m behind it, and whose right half shows glass 1 m ahead with the
// cabin 0.2 m behind it (a screen's cover).
struct Grid {
    int w = 32, h = 18;
    std::vector<float> depth, coverage, scene;
    Grid() : depth(32 * 18, 1.0f), coverage(32 * 18, 1.0f), scene(32 * 18, 21.0f) {
        for (int y = 0; y < h; ++y)
            for (int x = w / 2; x < w; ++x) scene[static_cast<size_t>(y * w + x)] = 1.2f;
    }
    GlassFitInput Input() const {
        GlassFitInput in;
        in.depth = depth.data();
        in.coverage = coverage.data();
        in.width = w;
        in.height = h;
        in.camera = Camera();
        in.maxDistance = 3.0;
        return in;
    }
};
GlassPlane FrontPlane(double width, double height, double bottom) {
    GlassPlane p;
    p.origin = Vec3{0.0, bottom, -1.0};
    p.basis.u = Vec3{1.0, 0.0, 0.0};
    p.basis.v = Vec3{0.0, 1.0, 0.0};
    p.basis.n = Vec3{0.0, 0.0, -1.0};
    p.width = width;
    p.height = height;
    return p;
}
} // namespace

RR_TEST(Unclaimed_OnlyGlassWithTheOutsideBehindAndNoPaneIsUnclaimed) {
    Grid g;
    const GlassFitInput in = g.Input();
    std::vector<float> out;
    // No pane: the left half (outside behind) is unclaimed, the right half (a cover with the cabin 0.2 m behind) is not.
    const int all = UnclaimedCoverage(in, g.scene.data(), {}, out);
    RR_CHECK_EQ(all, g.w * g.h / 2);
    RR_CHECK(out[0] > 0.5f && out[static_cast<size_t>(g.w - 1)] == 0.0f);
    // A pane holding the glass in its rectangle: none is unclaimed; off its plane by more than its reach: all of the left half again.
    HoldingPane held;
    held.plane = FrontPlane(4.0, 4.0, -2.0);
    RR_CHECK_EQ(UnclaimedCoverage(in, g.scene.data(), {held}, out), 0);
    held.plane.origin.z = -1.2; // (20 cm beyond the glass, reach 8 cm)
    RR_CHECK_EQ(UnclaimedCoverage(in, g.scene.data(), {held}, out), all);
    // A pane holding the upper half only (its rectangle from 0 up): the lower half of the left half stays unclaimed.
    held.plane = FrontPlane(4.0, 4.0, 0.0);
    held.margin = 0.0;
    const int lower = UnclaimedCoverage(in, g.scene.data(), {held}, out);
    RR_CHECK(lower > all / 3 && lower < 2 * all / 3);
    // Without the scene's depth nothing is told unclaimed.
    RR_CHECK_EQ(UnclaimedCoverage(in, nullptr, {}, out), 0);
}

namespace {
GlassPane SidePane(bool left, double offset, double z0, double z1, double y0, double y1, int n, GlassPane::Kind kind) {
    GlassPane p;
    p.kind = kind;
    p.normal = Vec3{left ? -1.0 : 1.0, 0.0, 0.0};
    p.offset = offset;
    for (int k = 0; k < n; ++k) {
        const double a = (k % 10) / 9.0, b = (k / 10) / static_cast<double>(std::max(n / 10 - 1, 1));
        p.points.push_back(Vec3{left ? -offset : offset, y0 + (y1 - y0) * b, z0 + (z1 - z0) * a});
        p.cells.push_back(k);
    }
    return p;
}
} // namespace

RR_TEST(Unclaimed_CandidatesAreWindowSizedPlanesNotTheWindshieldsNorTheCabinsOwn) {
    // A sleeper's upper window on the left, 0.6 x 0.3 m, 60 cells: a candidate, its rectangle measured.
    std::vector<GlassPane> panes{SidePane(true, 0.9, 0.6, 1.2, 0.2, 0.5, 60, GlassPane::Kind::LeftWindow)};
    std::vector<UnclaimedCandidate> cs = UnclaimedCandidates(panes);
    RR_CHECK_EQ(cs.size(), static_cast<size_t>(1));
    RR_CHECK(std::fabs((cs[0].uMax - cs[0].uMin) - 0.6) < 0.05 && std::fabs((cs[0].vMax - cs[0].vMin) - 0.3) < 0.04);
    // Too few cells, a sliver, the windshield's facing, the cabin's own glass: none.
    panes = {SidePane(true, 0.9, 0.6, 1.2, 0.2, 0.5, 30, GlassPane::Kind::LeftWindow), SidePane(true, 0.9, 0.6, 1.2, 0.2, 0.25, 60, GlassPane::Kind::LeftWindow)};
    GlassPane ws = SidePane(true, 0.9, 0.6, 1.2, 0.2, 0.5, 60, GlassPane::Kind::Windshield);
    GlassPane cabin = SidePane(true, 0.9, 0.6, 1.2, 0.2, 0.5, 60, GlassPane::Kind::Other);
    cabin.cabinBehind = 0.9;
    panes.push_back(ws);
    panes.push_back(cabin);
    RR_CHECK(UnclaimedCandidates(panes).empty());
}

RR_TEST(Unclaimed_ThePlaneMustBeSeenAlikeInThreeViewsOverASecond) {
    UnclaimedTracker t;
    const std::vector<GlassPane> a{SidePane(true, 0.9, 0.6, 1.0, 0.2, 0.5, 60, GlassPane::Kind::LeftWindow)};
    const std::vector<GlassPane> b{SidePane(true, 0.91, 0.9, 1.3, 0.2, 0.5, 60, GlassPane::Kind::LeftWindow)}; // (the same glass, another part of it)
    const std::vector<GlassPane> far{SidePane(true, 1.2, 0.6, 1.0, 0.2, 0.5, 60, GlassPane::Kind::LeftWindow)}; // (30 cm farther out: another)
    t.Add(UnclaimedCandidates(a), 10.0, 1);
    t.Add(UnclaimedCandidates(a), 10.1, 1); // (the same view twice: once)
    t.Add(UnclaimedCandidates(far), 10.2, 2);
    t.Add(UnclaimedCandidates(b), 10.5, 2);
    RR_CHECK(t.Ready(10.5).empty()); // (two views)
    t.Add(UnclaimedCandidates(a), 10.8, 3);
    RR_CHECK(t.Ready(10.8).empty()); // (three views, within 0.8 s)
    t.Add(UnclaimedCandidates(b), 11.2, 4);
    std::vector<UnclaimedTracker::Track*> ready = t.Ready(11.2);
    RR_CHECK_EQ(ready.size(), static_cast<size_t>(1));
    // Its rectangle: the union of the views' (0.6 .. 1.3 m along).
    RR_CHECK(std::fabs((ready[0]->c.uMax - ready[0]->c.uMin) - 0.7) < 0.06);
    ready[0]->taken = true;
    RR_CHECK(t.Ready(11.3).empty());
    // The other plane, seen once, is forgotten after 30 s; the taken one is kept.
    t.Forget(50.0);
    RR_CHECK_EQ(t.Tracks().size(), static_cast<size_t>(1));
}

RR_TEST(Unclaimed_AFreeSlotOfItsFacing) {
    bool known[kPaneSlots] = {};
    const Vec3 eye{0.0, 0.0, 0.0};
    UnclaimedCandidate c;
    // Facing left, behind the driver: the left cab window slot; that one taken: the lower left; both: none.
    c.normal = Vec3{-1.0, 0.0, 0.0};
    c.offset = 0.9;
    c.uMin = -1.4; // (u runs forward on the left wall: its middle 1.1 m behind the eye)
    c.uMax = -0.8;
    c.vMin = 0.2;
    c.vMax = 0.5;
    RR_CHECK(CandidateMiddle(c).z > 0.5);
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), static_cast<int>(kLeftSleeperWindow));
    known[kLeftSleeperWindow] = true;
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), static_cast<int>(kLowerLeftWindow));
    known[kLowerLeftWindow] = true;
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), -1);
    // Facing right beside the driver: the lower right first.
    c.normal = Vec3{1.0, 0.0, 0.0};
    c.uMin = -0.3;
    c.uMax = 0.3;
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), static_cast<int>(kLowerRightWindow));
    // Up: the roof; back: the rear window; forward: none.
    c.normal = Vec3{0.0, 1.0, 0.0};
    c.uMin = -0.3;
    c.uMax = 0.3;
    c.vMin = -0.2;
    c.vMax = 0.2;
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), static_cast<int>(kRoofWindow));
    c.normal = Vec3{0.0, 0.0, 1.0};
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), static_cast<int>(kRearWindow));
    known[kRearWindow] = true;
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), -1);
    c.normal = Vec3{0.0, 0.0, -1.0};
    RR_CHECK_EQ(FreeSlotFor(c, eye, known), -1);
}
