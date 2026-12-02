#include "test_framework.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "simulation/glass_calibration.h"
#include "simulation/glass_mapping.h"

using namespace rr;
using namespace rr::sim;

namespace {

// Ray-casts a synthetic cabin into a grid of linear view depths: through the windshield rectangle the world is 30 m
// away, the frame around the glass (a band 0.3 m wide) lies 3 cm inside the glass plane, and anything else is cabin at
// 0.8 m.
std::vector<float> SyntheticDepth(const CameraModel& cam, const GlassPlane& glass, int w, int h) {
    std::vector<float> depth(static_cast<size_t>(w) * h);
    const Vec3& n = glass.basis.n;
    const double nP0 = Dot(n, glass.origin - cam.eye);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const double xn = (x + 0.5) / w * 2.0 - 1.0, yn = 1.0 - (y + 0.5) / h * 2.0;
            const Vec3 dir = cam.right * (xn * cam.tanHalfFovX) + cam.up * (yn * cam.tanHalfFovY) + cam.forward; // view depth 1
            const double rn = Dot(n, dir);
            double z = 0.8;
            if (rn > 1e-6) {
                const double t = nP0 / rn;
                const Vec3 p = cam.eye + dir * t;
                const double u = Dot(p - glass.origin, glass.basis.u), v = Dot(p - glass.origin, glass.basis.v);
                if (std::fabs(u) <= 0.5 * glass.width && v >= 0.0 && v <= glass.height) z = 30.0;
                else if (const double tf = (nP0 - 0.03) / rn;
                         tf > 0.0 && std::fabs(u) <= 0.5 * glass.width + 0.3 && v >= -0.3 && v <= glass.height + 0.3)
                    z = tf;
            }
            depth[static_cast<size_t>(y) * w + x] = static_cast<float>(z);
        }
    }
    return depth;
}

} // namespace

RR_TEST(Calibration_RecoversSyntheticWindshield) {
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{0.0, -4.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0);
    const int w = 192, h = 108;
    const auto depth = SyntheticDepth(cam, glass, w, h);
    CalibrationInput in;
    in.depth = depth.data();
    in.width = w;
    in.height = h;
    in.camera = cam;
    in.defaultEye = eye0;
    const CalibrationResult r = CalibrateWindshield(in);
    RR_CHECK(r.valid);
    RR_CHECK(r.seenLeft && r.seenRight && r.seenTop && r.seenBottom);
    RR_CHECK_NEAR(r.rakeDeg, 10.0, 2.0);
    RR_CHECK_NEAR(r.distance, 1.2, 0.06);
    RR_CHECK_NEAR(r.centreX, 0.35, 0.05);
    RR_CHECK_NEAR(r.width, 1.9, 0.08);
    RR_CHECK_NEAR(r.bottomRelEye, -0.5, 0.05);
    RR_CHECK_NEAR(r.height, 1.0, 0.08);
}

RR_TEST(Calibration_DepthOpeningNeedsTheWayAheadInView) {
    // Head turned 60 degrees to the right: the way ahead lies off the picture, and the opening nearest to it is not the
    // windshield (a door window's, 2026-11-04: the Volvo FH 2021's grew from 2.17 to 2.54 m wide). No result.
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{-60.0 / 360.0, -4.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0);
    const auto depth = SyntheticDepth(cam, glass, 192, 108);
    CalibrationInput in;
    in.depth = depth.data();
    in.width = 192;
    in.height = 108;
    in.camera = cam;
    in.defaultEye = eye0;
    const CalibrationResult r = CalibrateWindshield(in);
    RR_CHECK(!r.valid);
    RR_CHECK(std::string(r.reason) == "windshield not ahead in view");
}

RR_TEST(Calibration_DepthOpeningSeededOnTheKnownWindshield) {
    // The same view, the head turned 60 degrees to the right, with points of the windshield already known as seeds: the
    // opening around them is the windshield's, and its right edge - never seen looking ahead - is measured (the Volvo FH
    // 2021's right end stayed dry, 2026-11-04).
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{-60.0 / 360.0, -4.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0);
    const auto depth = SyntheticDepth(cam, glass, 192, 108);
    CalibrationInput in;
    in.depth = depth.data();
    in.width = 192;
    in.height = 108;
    in.camera = cam;
    in.defaultEye = eye0;
    // Seen this far to the side, the frame beyond the glass's right edge lies 1.7-2.0 m along the view: still cabin (the
    // game draws the cabin in its own depth range, which the grid reads as about 0.2 m).
    in.cabinDepth = 2.5;
    for (double f : {0.15, 0.3, 0.5, 0.7, 0.85}) in.seeds.push_back(glass.origin + glass.basis.u * ((f - 0.5) * glass.width) + glass.basis.v * (0.5 * glass.height));
    const CalibrationResult r = CalibrateWindshield(in);
    std::printf("    seeded: valid %d (%s), left %+.2f right %+.2f, seen L%d R%d, distance %.3f rake %.1f measured %d spread %.4f\n", r.valid ? 1 : 0,
                r.reason, r.centreX - 0.5 * r.width, r.centreX + 0.5 * r.width, r.seenLeft ? 1 : 0, r.seenRight ? 1 : 0, r.distance, r.rakeDeg,
                r.measuredPlane ? 1 : 0, r.spread);
    RR_CHECK(r.valid);
    RR_CHECK(r.seenRight);
    RR_CHECK(!r.seenLeft);
    RR_CHECK_NEAR(r.centreX + 0.5 * r.width, 0.35 + 0.95, 0.06);
}

RR_TEST(Calibration_DepthOpeningSeededOnTheGamePane) {
    // Nothing measured yet, the head turned 60 degrees to the right: the seeds are points across the middle of the game's
    // own windshield pane, larger than the glass (2.5 m against 1.9 m here, as 2.5 against 2.16 m on the Volvo FH 2021).
    // The outer ones fall on the frame beyond the glass (cabin) and are passed over; the opening found is the windshield's,
    // its right edge measured (the FH 2021's stayed unmeasured, 2026-11-05).
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{-60.0 / 360.0, -4.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0);
    const auto depth = SyntheticDepth(cam, glass, 192, 108);
    CalibrationInput in;
    in.depth = depth.data();
    in.width = 192;
    in.height = 108;
    in.camera = cam;
    in.defaultEye = eye0;
    in.cabinDepth = 2.5;
    const Vec3 paneCentre = glass.origin + glass.basis.v * (0.5 * glass.height);
    const double paneHalf = 1.25;
    int onFrame = 0;
    for (double f : {0.0, -0.3, 0.3, -0.55, 0.55, -0.8, 0.8}) {
        in.seeds.push_back(paneCentre + glass.basis.u * (f * paneHalf));
        onFrame += std::fabs(f * paneHalf) > 0.5 * glass.width ? 1 : 0;
    }
    RR_CHECK(onFrame == 2); // the outer two lie beyond the glass
    const CalibrationResult r = CalibrateWindshield(in);
    std::printf("    seeded on the game's pane: valid %d (%s), left %+.2f right %+.2f, seen L%d R%d\n", r.valid ? 1 : 0, r.reason,
                r.centreX - 0.5 * r.width, r.centreX + 0.5 * r.width, r.seenLeft ? 1 : 0, r.seenRight ? 1 : 0);
    RR_CHECK(r.valid);
    RR_CHECK(r.seenRight);
    RR_CHECK(!r.seenLeft);
    RR_CHECK_NEAR(r.centreX + 0.5 * r.width, 0.35 + 0.95, 0.06);
    // Only the seed beyond the glass in view: no opening around it (the frame), so no result rather than a wrong one.
    in.seeds = {paneCentre + glass.basis.u * (0.8 * paneHalf)};
    const CalibrationResult none = CalibrateWindshield(in);
    RR_CHECK(!none.valid);
}

namespace {

// A ceiling 0.65 m above the eye with a hatch opening in it (sky through it), the rest of the view cabin at 0.8 m.
std::vector<float> CeilingDepth(const CameraModel& cam, const Vec3& eye0, int w, int h) {
    std::vector<float> depth(static_cast<size_t>(w) * h);
    const double ceiling = eye0.y + 0.65;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const double xn = (x + 0.5) / w * 2.0 - 1.0, yn = 1.0 - (y + 0.5) / h * 2.0;
            const Vec3 dir = cam.right * (xn * cam.tanHalfFovX) + cam.up * (yn * cam.tanHalfFovY) + cam.forward; // view depth 1
            double z = 0.8;
            if (dir.y > 1e-6) {
                const double t = (ceiling - cam.eye.y) / dir.y;
                const Vec3 p = cam.eye + dir * t;
                const bool hole = std::fabs(p.x - (eye0.x + 0.3)) <= 0.35 && std::fabs(p.z - (eye0.z - 0.5)) <= 0.30;
                z = hole ? 1e9 : t;
            }
            depth[static_cast<size_t>(y) * w + x] = static_cast<float>(z);
        }
    }
    return depth;
}

} // namespace

RR_TEST(Calibration_RoofOpeningFromTheDepth) {
    // A roof hatch the game does not draw as glass (the Volvo FH 2021 l2h1's): looked up at 50 deg, the sky through the
    // ceiling's opening and the lining's rim around it give the window - level, just above the lining, the opening's size.
    const Vec3 eye0{-0.72, 1.45, 0.43};
    const double tanY = std::tan(25.5 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{0.0, 50.0 / 360.0, 0.0}, tanX, tanY);
    const auto depth = CeilingDepth(cam, eye0, 160, 90);
    RoofOpeningInput in;
    in.depth = depth.data();
    in.width = 160;
    in.height = 90;
    in.camera = cam;
    in.defaultEye = eye0;
    const SidePaneResult r = MeasureRoofOpening(in);
    std::printf("    roof opening: valid %d (%s), normal %+.3f %+.3f %+.3f, %.3f m above the eye, %.2f x %.2f m, %d cells, rim spread %.4f m, cut %d%d%d%d\n",
                r.valid ? 1 : 0, r.reason, r.normal.x, r.normal.y, r.normal.z, r.offset - Dot(r.normal, eye0), r.uMax - r.uMin, r.vMax - r.vMin, r.cells,
                r.spread, r.cutUMin ? 1 : 0, r.cutUMax ? 1 : 0, r.cutVMin ? 1 : 0, r.cutVMax ? 1 : 0);
    RR_CHECK(r.valid);
    RR_CHECK(r.slot == kRoofWindow);
    RR_CHECK(r.normal.y > 0.999);
    RR_CHECK_NEAR(r.offset - Dot(r.normal, eye0), 0.67, 0.01);
    RR_CHECK_NEAR(r.uMax - r.uMin, 0.70 * 0.67 / 0.65, 0.05);
    RR_CHECK_NEAR(r.vMax - r.vMin, 0.60 * 0.67 / 0.65, 0.05);
    // Looking ahead through a windshield: no opening above the eye.
    const CameraModel ahead = MakeCamera(eye0, Euler{0.0, -4.0 / 360.0, 0.0}, tanX, tanY);
    const auto front = SyntheticDepth(ahead, MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0), 160, 90);
    in.depth = front.data();
    in.camera = ahead;
    RR_CHECK(!MeasureRoofOpening(in).valid);
}

RR_TEST(Calibration_IndependentOfHeadPose) {
    // Head moved and turned 15 degrees to the left: the glass, expressed relative to the default eye, is the same.
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0 + Vec3{-0.05, 0.03, 0.04}, Euler{15.0 / 360.0, -6.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0);
    const auto depth = SyntheticDepth(cam, glass, 192, 108);
    CalibrationInput in;
    in.depth = depth.data();
    in.width = 192;
    in.height = 108;
    in.camera = cam;
    in.defaultEye = eye0;
    const CalibrationResult r = CalibrateWindshield(in);
    RR_CHECK(r.valid);
    RR_CHECK_NEAR(r.rakeDeg, 10.0, 2.5);
    RR_CHECK_NEAR(r.distance, 1.2, 0.07);
    RR_CHECK_NEAR(r.bottomRelEye, -0.5, 0.06);
    if (r.seenLeft) RR_CHECK_NEAR(r.centreX - 0.5 * r.width, 0.35 - 0.95, 0.06);
}

RR_TEST(Calibration_CompressedCabinDepthKeepsAssumedPlane) {
    // Like ETS2: the cabin is drawn in a compressed depth range, every cabin pixel reads ~0.22 m. The opening is still
    // found; the plane comes from the assumed values and only the extents are measured.
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{0.0, -4.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.2, 10.0, -0.5, 0.35, 1.9, 1.0);
    auto depth = SyntheticDepth(cam, glass, 192, 108);
    for (auto& z : depth)
        if (z < 1.6f) z = 0.218f;
    CalibrationInput in;
    in.depth = depth.data();
    in.width = 192;
    in.height = 108;
    in.camera = cam;
    in.defaultEye = eye0;
    in.assumedDistance = 1.2;
    in.assumedRakeDeg = 10.0;
    const CalibrationResult r = CalibrateWindshield(in);
    RR_CHECK(r.valid);
    RR_CHECK(!r.measuredPlane);
    RR_CHECK_NEAR(r.distance, 1.2, 1e-9);
    RR_CHECK_NEAR(r.rakeDeg, 10.0, 1e-9);
    RR_CHECK_NEAR(r.centreX, 0.35, 0.05);
    RR_CHECK_NEAR(r.width, 1.9, 0.08);
    RR_CHECK_NEAR(r.bottomRelEye, -0.5, 0.05);
    RR_CHECK_NEAR(r.height, 1.0, 0.08);
}

RR_TEST(Calibration_FitsGlassPlaneFromGameGlass) {
    // The game's glass draws give depth on the glass itself: plane and extents are recovered directly.
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0 + Vec3{0.02, -0.03, 0.05}, Euler{0.02, -5.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.6, 15.0, -0.55, 0.4, 2.0, 1.1);
    const int w = 192, h = 108;
    std::vector<float> depth(static_cast<size_t>(w) * h, 0.0f), coverage(depth.size(), 0.0f);
    const double nP0 = Dot(glass.basis.n, glass.origin - cam.eye);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const double xn = (x + 0.5) / w * 2.0 - 1.0, yn = 1.0 - (y + 0.5) / h * 2.0;
            const Vec3 dir = cam.right * (xn * cam.tanHalfFovX) + cam.up * (yn * cam.tanHalfFovY) + cam.forward;
            const double rn = Dot(glass.basis.n, dir);
            if (rn <= 1e-6) continue;
            const double t = nP0 / rn;
            const Vec3 p = cam.eye + dir * t;
            const double u = Dot(p - glass.origin, glass.basis.u), v = Dot(p - glass.origin, glass.basis.v);
            if (std::fabs(u) > 0.5 * glass.width || v < 0.0 || v > glass.height) continue;
            depth[static_cast<size_t>(y) * w + x] = static_cast<float>(t);
            coverage[static_cast<size_t>(y) * w + x] = 1.0f;
        }
    }
    GlassFitInput in;
    in.depth = depth.data();
    in.coverage = coverage.data();
    in.width = w;
    in.height = h;
    in.camera = cam;
    in.defaultEye = eye0;
    const CalibrationResult r = FitGlassPlane(in);
    RR_CHECK(r.valid);
    RR_CHECK(r.measuredPlane);
    RR_CHECK_NEAR(r.rakeDeg, 15.0, 1.0);
    RR_CHECK_NEAR(r.distance, 1.6, 0.03);
    RR_CHECK_NEAR(r.bottomRelEye, -0.55, 0.04);
    if (r.seenLeft) RR_CHECK_NEAR(r.centreX - 0.5 * r.width, 0.4 - 1.0, 0.05);
    if (r.seenTop && r.seenBottom) RR_CHECK_NEAR(r.height, 1.1, 0.06);
}

RR_TEST(Calibration_GlassFitIgnoresOtherPanes) {
    // Head turned 40 degrees to the left: the left side window (reaching lower than the windshield) is in view as well.
    // The fit keeps to the windshield's plane; the side window's cells are off it and do not stretch the extents.
    const Vec3 eye0{-0.6, 1.6, 0.3};
    const double tanY = std::tan(35.0 * kPi / 180.0), tanX = tanY * 16.0 / 9.0;
    const CameraModel cam = MakeCamera(eye0, Euler{40.0 / 360.0, -5.0 / 360.0, 0.0}, tanX, tanY);
    const GlassPlane glass = MakeWindshield(eye0, 1.6, 15.0, -0.55, 0.4, 2.0, 1.1);
    const double sideX = eye0.x - 0.65, sideZ0 = eye0.z - 1.4, sideZ1 = eye0.z + 0.3, sideY0 = eye0.y - 0.8, sideY1 = eye0.y + 0.35;
    const int w = 192, h = 108;
    std::vector<float> depth(static_cast<size_t>(w) * h, 0.0f), coverage(depth.size(), 0.0f);
    const double nP0 = Dot(glass.basis.n, glass.origin - cam.eye);
    int sideCells = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const double xn = (x + 0.5) / w * 2.0 - 1.0, yn = 1.0 - (y + 0.5) / h * 2.0;
            const Vec3 dir = cam.right * (xn * cam.tanHalfFovX) + cam.up * (yn * cam.tanHalfFovY) + cam.forward;
            double best = 1e9;
            bool side = false;
            if (const double rn = Dot(glass.basis.n, dir); rn > 1e-6) {
                const double t = nP0 / rn;
                const Vec3 p = cam.eye + dir * t;
                const double u = Dot(p - glass.origin, glass.basis.u), v = Dot(p - glass.origin, glass.basis.v);
                if (std::fabs(u) <= 0.5 * glass.width && v >= 0.0 && v <= glass.height) best = t;
            }
            if (dir.x < -1e-6) {
                const double t = (sideX - cam.eye.x) / dir.x;
                const Vec3 p = cam.eye + dir * t;
                if (t > 0.0 && t < best && p.z >= sideZ0 && p.z <= sideZ1 && p.y >= sideY0 && p.y <= sideY1) {
                    best = t;
                    side = true;
                }
            }
            if (best > 1e8) continue;
            depth[static_cast<size_t>(y) * w + x] = static_cast<float>(best);
            coverage[static_cast<size_t>(y) * w + x] = 1.0f;
            sideCells += side ? 1 : 0;
        }
    }
    RR_CHECK(sideCells > w * h / 20); // the side window really is in view
    GlassFitInput in;
    in.depth = depth.data();
    in.coverage = coverage.data();
    in.width = w;
    in.height = h;
    in.camera = cam;
    in.defaultEye = eye0;
    const CalibrationResult r = FitGlassPlane(in);
    RR_CHECK(r.valid);
    RR_CHECK_NEAR(r.rakeDeg, 15.0, 1.5);
    RR_CHECK_NEAR(r.distance, 1.6, 0.04);
    RR_CHECK(r.frameCells < r.openingCells);
    RR_CHECK(r.seenBottom);
    RR_CHECK_NEAR(r.bottomRelEye, -0.55, 0.04);
    if (r.seenLeft) RR_CHECK_NEAR(r.centreX - 0.5 * r.width, 0.4 - 1.0, 0.06);

    // The side window is a pane of its own: plane x = sideX (outward normal -x), the visible part of its extents.
    const auto panes = FindGlassPanes(in);
    const SidePaneResult s = MeasureSidePane(in, panes, true);
    RR_CHECK(s.valid);
    RR_CHECK(s.left);
    RR_CHECK(s.normal.x < -0.99);
    RR_CHECK_NEAR(s.offset, -sideX, 0.02);
    RR_CHECK(!s.complete); // its rear part runs off the image
    // u runs forward on the left window (u = -z from the plane's foot point), v up (= cabin y here).
    RR_CHECK_NEAR(s.uMax, -sideZ0, 0.05);
    RR_CHECK_NEAR(s.vMin, sideY0, 0.05);
    RR_CHECK_NEAR(s.vMax, sideY1, 0.05);
    const GlassPlane sp = SideWindowPlane(s.normal, s.offset, s.uMin, s.uMax, s.vMin, s.vMax);
    RR_CHECK_NEAR(sp.origin.x, sideX, 0.02);
    RR_CHECK_NEAR(sp.origin.y, sideY0, 0.05);
    RR_CHECK_NEAR(Dot(sp.basis.u, Vec3{0.0, 0.0, -1.0}), 1.0, 1e-6);
}

RR_TEST(Calibration_MirrorSidePaneMapsMirroredPoints) {
    // A left window tilted inward at the top; its mirror image must contain the mirror image of every point of it.
    SidePaneResult l;
    l.left = true;
    l.normal = Normalize(Vec3{-0.998, 0.065, 0.014});
    l.offset = 1.234;
    l.uMin = -0.6;
    l.uMax = 0.49;
    l.vMin = 0.95;
    l.vMax = 1.66;
    l.cutUMin = true;
    const SidePaneResult r = MirrorSidePane(l);
    RR_CHECK(!r.left);
    RR_CHECK(r.cutUMax && !r.cutUMin);
    const GlassPlane pl = SideWindowPlane(l.normal, l.offset, l.uMin, l.uMax, l.vMin, l.vMax);
    const GlassPlane pr = SideWindowPlane(r.normal, r.offset, r.uMin, r.uMax, r.vMin, r.vMax);
    RR_CHECK_NEAR(pr.width, pl.width, 1e-12);
    RR_CHECK_NEAR(pr.height, pl.height, 1e-12);
    for (double fu : {0.05, 0.5, 0.95}) {
        for (double fv : {0.1, 0.9}) {
            const double u = (fu - 0.5) * pl.width, v = fv * pl.height;
            const Vec3 p = pl.origin + pl.basis.u * u + pl.basis.v * v;
            const Vec3 q{-p.x, p.y, p.z};
            // q lies on the mirrored plane, at the mirrored glass coordinates (-u, v).
            RR_CHECK_NEAR(Dot(pr.basis.n, q - pr.origin), 0.0, 1e-9);
            RR_CHECK_NEAR(Dot(q - pr.origin, pr.basis.u), -u, 1e-9);
            RR_CHECK_NEAR(Dot(q - pr.origin, pr.basis.v), v, 1e-9);
        }
    }
    // The right window's u runs backward (to the right as seen from inside).
    RR_CHECK(pr.basis.u.z > 0.99);
}

RR_TEST(Calibration_RejectsMissingOpening) {
    std::vector<float> depth(160 * 90, 0.8f); // looking at the cabin wall
    CalibrationInput in;
    in.depth = depth.data();
    in.width = 160;
    in.height = 90;
    in.camera = MakeCamera({0, 1.6, 0}, Euler{}, 1.0, 0.56);
    in.defaultEye = {0, 1.6, 0};
    const CalibrationResult r = CalibrateWindshield(in);
    RR_CHECK(!r.valid);
    // Facing backwards: no calibration either.
    in.camera = MakeCamera({0, 1.6, 0}, Euler{0.5, 0.0, 0.0}, 1.0, 0.56);
    RR_CHECK(!CalibrateWindshield(in).valid);
}

namespace {

// Game glass of a near-side (left) window alone, plane x = -1.222, z -0.47..0.70, y 1.03..1.70, seen from the driver's eye.
GlassFitInput LeftWindowView(const CameraModel& cam, std::vector<float>& depth, std::vector<float>& coverage, int w, int h) {
    depth.assign(static_cast<size_t>(w) * h, 0.0f);
    coverage.assign(depth.size(), 0.0f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const double xn = (x + 0.5) / w * 2.0 - 1.0, yn = 1.0 - (y + 0.5) / h * 2.0;
            const Vec3 dir = cam.right * (xn * cam.tanHalfFovX) + cam.up * (yn * cam.tanHalfFovY) + cam.forward;
            if (dir.x > -1e-6) continue;
            const double t = (-1.222 - cam.eye.x) / dir.x;
            const Vec3 p = cam.eye + dir * t;
            if (t <= 0.0 || p.z < -0.47 || p.z > 0.70 || p.y < 1.03 || p.y > 1.70) continue;
            depth[static_cast<size_t>(y) * w + x] = static_cast<float>(t);
            coverage[static_cast<size_t>(y) * w + x] = 1.0f;
        }
    }
    GlassFitInput in;
    in.depth = depth.data();
    in.coverage = coverage.data();
    in.width = w;
    in.height = h;
    in.camera = cam;
    in.defaultEye = {-0.775, 1.562, 0.296};
    return in;
}

} // namespace

RR_TEST(Calibration_SideWindowCutEdgesFollowTheView) {
    // An edge counts as cut only where the window runs off the picture, whichever corner touches the image border.
    const Vec3 eye{-0.775, 1.562, 0.296};
    const double tanY = 0.575, tanX = tanY * 16.0 / 9.0;
    std::vector<float> depth, coverage;
    {
        // Looking 90 deg left, slightly down: the front part (u+) and the bottom (v-) are out of view.
        const CameraModel cam = MakeCamera(eye, Euler{0.25, -8.0 / 360.0, 0.0}, tanX, tanY);
        const GlassFitInput in = LeftWindowView(cam, depth, coverage, 160, 90);
        const SidePaneResult s = MeasureSidePane(in, FindGlassPanes(in), true);
        RR_CHECK(s.valid);
        RR_CHECK(s.cutUMax && s.cutVMin && !s.cutUMin && !s.cutVMax);
    }
    {
        // Looking ahead: the rear part (u-) and the bottom (v-) are out of view, the front edge at the pillar is not.
        const CameraModel cam = MakeCamera(eye, Euler{0.0, 0.0, 0.0}, tanX, tanY);
        const GlassFitInput in = LeftWindowView(cam, depth, coverage, 160, 90);
        const SidePaneResult s = MeasureSidePane(in, FindGlassPanes(in), true);
        RR_CHECK(s.valid);
        RR_CHECK(s.cutUMin && s.cutVMin && !s.cutUMax && !s.cutVMax);
    }
}

namespace {

// A flat rectangle of glass: corner c, perpendicular edges a and b.
struct GlassQuad {
    Vec3 c, a, b;
};

// Game glass of the given rectangles through a camera (the nearest along each view ray), for the driver of a left-hand
// drive cab.
GlassFitInput QuadView(const CameraModel& cam, const std::vector<GlassQuad>& quads, std::vector<float>& depth, std::vector<float>& coverage, int w, int h) {
    depth.assign(static_cast<size_t>(w) * h, 0.0f);
    coverage.assign(depth.size(), 0.0f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const double xn = (x + 0.5) / w * 2.0 - 1.0, yn = 1.0 - (y + 0.5) / h * 2.0;
            const Vec3 dir = cam.right * (xn * cam.tanHalfFovX) + cam.up * (yn * cam.tanHalfFovY) + cam.forward;
            double best = 1e9;
            for (const GlassQuad& q : quads) {
                const Vec3 n = Cross(q.a, q.b);
                const double dn = Dot(n, dir);
                if (std::fabs(dn) < 1e-12) continue;
                const double t = Dot(n, q.c - cam.eye) / dn;
                if (t <= 0.0 || t >= best) continue;
                const Vec3 p = cam.eye + dir * t - q.c;
                const double s = Dot(p, q.a) / Dot(q.a, q.a), r = Dot(p, q.b) / Dot(q.b, q.b);
                if (s >= 0.0 && s <= 1.0 && r >= 0.0 && r <= 1.0) best = t;
            }
            if (best > 1e8) continue;
            depth[static_cast<size_t>(y) * w + x] = static_cast<float>(best);
            coverage[static_cast<size_t>(y) * w + x] = 1.0f;
        }
    }
    GlassFitInput in;
    in.depth = depth.data();
    in.coverage = coverage.data();
    in.width = w;
    in.height = h;
    in.camera = cam;
    in.defaultEye = {-0.775, 1.562, 0.296};
    return in;
}

// Left door window: plane x = -1.222, z -0.47..0.70, y 1.03..1.70. Below it, by the driver's feet, a lower window in the
// part of the door that slopes inward toward the floor: y 0.37..0.82, 11.3 degrees off the upright.
const GlassQuad kDoorWindow{{-1.222, 1.03, 0.70}, {0.0, 0.0, -1.17}, {0.0, 0.67, 0.0}};
const GlassQuad kLowerWindow{{-1.10, 0.37, 0.45}, {0.0, 0.0, -0.70}, {-0.09, 0.45, 0.0}};

} // namespace

RR_TEST(Calibration_WindshieldEndThroughAWindowsPlaneStaysOutOfTheWindow) {
    // A cab narrowing toward the front: the door glass turns 8 deg inward, its plane running on past the pillar through the
    // windshield's curved end, modelled as a strip that crosses that plane. Measured on the Scania S, in cabin coordinates.
    const Vec3 eye{-0.683, 1.411, 0.384};
    const double t = std::tan(8.0 * kPi / 180.0);
    const GlassQuad door{{-1.20, 1.05, 0.30}, {0.61 * t, 0.0, -0.61}, {0.0, 0.70, 0.0}}; // ends at z -0.31
    const GlassQuad flat{{-0.98, 1.05, -0.66}, {1.96, 0.0, 0.0}, {0.0, 0.70, 0.0}};      // the windshield's flat middle
    // Past the pillar: from the middle's end, back toward the eye and outward, through the door's plane near z -0.5.
    const GlassQuad end{{-0.98, 1.05, -0.66}, {-0.11, 0.0, 0.24}, {0.0, 0.70, 0.0}};
    std::vector<float> depth, coverage;
    const CameraModel cam = MakeCamera(eye, Euler{0.04, 0.0, 0.0}, 1.2, 0.68);
    GlassFitInput in = QuadView(cam, {door, flat, end}, depth, coverage, 160, 90);
    in.defaultEye = eye;
    const auto panes = FindGlassPanes(in);
    const SidePaneResult s = MeasurePane(in, panes, kLeftWindow);
    RR_CHECK(s.valid);
    // u runs forward along the door: its front edge, 0.1 m of pillar short of where the windshield's end crosses its plane.
    const GlassPlane p = SideWindowPlane(s.normal, s.offset, s.uMin, s.uMax, s.vMin, s.vMax);
    const Vec3 front = p.origin + p.basis.u * (0.5 * p.width);
    RR_CHECK_NEAR(front.z, -0.31, 0.03);
}

RR_TEST(Calibration_WindshieldEndStaysOutOfTheWindowWithoutItsGlass) {
    // The same cab, its windshield not drawn as glass but for the end (the Volvo FH 2021's tinted band runs to the pillar):
    // no pane of the game's glass is the windshield's, and the windshield measured from the depth tells its end instead.
    const Vec3 eye{-0.683, 1.411, 0.384};
    const double t = std::tan(8.0 * kPi / 180.0);
    const GlassQuad door{{-1.20, 1.05, 0.30}, {0.61 * t, 0.0, -0.61}, {0.0, 0.70, 0.0}};
    const GlassQuad end{{-0.98, 1.05, -0.66}, {-0.11, 0.0, 0.24}, {0.0, 0.70, 0.0}};
    std::vector<float> depth, coverage;
    const CameraModel cam = MakeCamera(eye, Euler{0.04, 0.0, 0.0}, 1.2, 0.68);
    GlassFitInput in = QuadView(cam, {door, end}, depth, coverage, 160, 90);
    in.defaultEye = eye;
    const auto panes = FindGlassPanes(in);
    auto frontZ = [&](const SidePaneResult& s) {
        const GlassPlane p = SideWindowPlane(s.normal, s.offset, s.uMin, s.uMax, s.vMin, s.vMax);
        return (p.origin + p.basis.u * (0.5 * p.width)).z;
    };
    const SidePaneResult blind = MeasurePane(in, panes, kLeftWindow);
    RR_CHECK(blind.valid);
    RR_CHECK(frontZ(blind) < -0.4); // the end taken into the window, past the pillar
    in.windshieldKnown = true;
    in.windshieldNormal = {0.0, 0.0, -1.0};
    in.windshieldOffset = 0.66; // the plane z = -0.66
    const SidePaneResult s = MeasurePane(in, panes, kLeftWindow);
    RR_CHECK(s.valid);
    RR_CHECK_NEAR(frontZ(s), -0.31, 0.03);
}

RR_TEST(Calibration_CarriedExtentsHoldTheSameGlass) {
    // Six degrees between two fits: the same numbers would slide the window by 13 cm along the cabin's side.
    const Vec3 n0 = Normalize(Vec3{-0.989, 0.037, -0.143}), n1 = Normalize(Vec3{-0.998, 0.037, -0.035});
    const double off0 = 1.177, off1 = 1.15;
    double uMin = -0.7, uMax = 0.5, vMin = 0.9, vMax = 1.7;
    const GlassPlane before = SideWindowPlane(n0, off0, uMin, uMax, vMin, vMax);
    CarryExtents(n0, off0, n1, off1, uMin, uMax, vMin, vMax);
    const GlassPlane after = SideWindowPlane(n1, off1, uMin, uMax, vMin, vMax);
    RR_CHECK_NEAR(after.origin.z, before.origin.z, 0.02);
    RR_CHECK_NEAR(after.width, before.width, 0.03);
    RR_CHECK_NEAR(after.height, before.height, 0.03);
    // The cost of not carrying them.
    const GlassPlane slid = SideWindowPlane(n1, off1, -0.7, 0.5, 0.9, 1.7);
    RR_CHECK(std::fabs(slid.origin.z - before.origin.z) > 0.1);
}

RR_TEST(Calibration_DoorWindowCurvingAtItsBottomKeepsItsStrip) {
    // The Scania R 2016's door glass leaves its flat plane over its lowest 10 cm, up to 2.8 cm outward (session s127): the
    // window's height reaches down over that strip. A real lower window below the door (kLowerWindow, 21 cm lower, sloping
    // away) is not taken in.
    const Vec3 eye{-0.775, 1.562, 0.296};
    const GlassQuad strip{{-1.247, 0.93, 0.70}, {0.0, 0.0, -1.17}, {0.025, 0.10, 0.0}}; // from y 0.93, 2.5 cm out, up to the flat part
    std::vector<float> depth, coverage;
    for (const double pitchDeg : {-30.0, -45.0}) {
        const CameraModel cam = MakeCamera(eye, Euler{0.25, pitchDeg / 360.0, 0.0}, 1.4222, 0.8);
        const GlassFitInput in = QuadView(cam, {kDoorWindow, strip}, depth, coverage, 160, 90);
        const SidePaneResult s = MeasurePane(in, FindGlassPanes(in), kLeftWindow);
        std::printf("    pitch %.0f: door window v %.3f..%.3f (glass 0.93..1.70)\n", pitchDeg, s.vMin, s.vMax);
        RR_CHECK(s.valid);
        RR_CHECK(s.normal.x < -0.99);
        RR_CHECK(s.vMin < 0.95);
        RR_CHECK(s.vMin > 0.90);
    }
    {
        const CameraModel cam = MakeCamera(eye, Euler{0.25, -50.0 / 360.0, 0.0}, 1.4222, 0.8);
        const GlassFitInput in = QuadView(cam, {kDoorWindow, kLowerWindow}, depth, coverage, 160, 90);
        const SidePaneResult s = MeasurePane(in, FindGlassPanes(in), kLeftWindow);
        std::printf("    with a lower window: door window v %.3f..%.3f (glass 1.03..1.70)\n", s.vMin, s.vMax);
        RR_CHECK(s.valid);
        RR_CHECK(s.vMin > 1.0);
    }
}

RR_TEST(Calibration_LowerWindowTouchingTheDoorWindow) {
    // The DAF XF Electric's passenger side (session s132): a lower window right under the door glass, 10 cm inside its plane,
    // and a window behind the door at the door glass's height in the lower window's plane. The door window keeps its own
    // plane and size; the lower window is a pane of its own, its height only below the door glass.
    const Vec3 eye{-0.775, 1.562, 0.296};
    const GlassQuad lowerTouching{{-1.122, 0.70, 0.70}, {0.0, 0.0, -0.60}, {0.0, 0.33, 0.0}};  // y 0.70..1.03, z 0.10..0.70
    const GlassQuad behind{{-1.122, 1.10, 1.40}, {0.0, 0.0, -0.45}, {0.0, 0.45, 0.0}};        // y 1.10..1.55, z 0.95..1.40
    std::vector<float> depth, coverage;
    for (const double headingTurns : {0.25, 0.29}) {
        const CameraModel cam = MakeCamera(eye, Euler{headingTurns, -35.0 / 360.0, 0.0}, 1.4222, 0.8);
        const GlassFitInput in = QuadView(cam, {kDoorWindow, lowerTouching, behind}, depth, coverage, 160, 90);
        const auto panes = FindGlassPanes(in);
        const SidePaneResult door = MeasurePane(in, panes, kLeftWindow);
        const SidePaneResult lower = MeasurePane(in, panes, kLowerLeftWindow);
        std::printf("    heading %.0f deg: door %.3f m, v %.3f..%.3f; lower %s %.3f m, v %.3f..%.3f (%s)\n", headingTurns * 360.0, door.offset, door.vMin,
                    door.vMax, lower.valid ? "valid" : "invalid", lower.offset, lower.vMin, lower.vMax, lower.reason);
        RR_CHECK(door.valid);
        RR_CHECK_NEAR(door.offset, 1.222, 0.01);
        RR_CHECK(door.vMin > 1.0);
        RR_CHECK(lower.valid);
        RR_CHECK_NEAR(lower.offset, 1.122, 0.01);
        RR_CHECK(lower.vMax < 1.08); // not stretched up to the window behind the door
        RR_CHECK(lower.vMin < 0.75);
    }
}

RR_TEST(Calibration_LowerDoorWindowIsAPaneOfItsOwn) {
    const Vec3 eye{-0.775, 1.562, 0.296};
    std::vector<float> depth, coverage;
    const Vec3 lowerNormal = Normalize(Vec3{-0.45, -0.09, 0.0}); // outward: to the left and down
    {
        // Looking left and well down: the door window above, the lower window below, both in view. Each keeps its slot
        // by height (the door window reaches up near the eye), not by its size on screen.
        const CameraModel cam = MakeCamera(eye, Euler{0.25, -50.0 / 360.0, 0.0}, 1.4222, 0.8);
        const GlassFitInput in = QuadView(cam, {kDoorWindow, kLowerWindow}, depth, coverage, 160, 90);
        const auto panes = FindGlassPanes(in);
        const SidePaneResult door = MeasurePane(in, panes, kLeftWindow);
        RR_CHECK(door.valid);
        RR_CHECK(door.normal.x < -0.99);
        RR_CHECK_NEAR(door.offset, 1.222, 0.02);
        const SidePaneResult lower = MeasurePane(in, panes, kLowerLeftWindow);
        RR_CHECK(lower.valid);
        RR_CHECK(lower.left);
        RR_CHECK(lower.slot == kLowerLeftWindow);
        RR_CHECK(Dot(lower.normal, lowerNormal) > 0.995);
        if (!lower.cutVMin && !lower.cutVMax) RR_CHECK_NEAR(lower.vMax - lower.vMin, 0.459, 0.05);
        // Its glass coordinates: v up the slope, u forward (as on the door window).
        const GlassPlane lp = SideWindowPlane(lower.normal, lower.offset, lower.uMin, lower.uMax, lower.vMin, lower.vMax);
        RR_CHECK(lp.basis.u.z < -0.99);
        RR_CHECK(lp.basis.v.y > 0.97);
        RR_CHECK(!MeasurePane(in, panes, kRightWindow).valid);
        RR_CHECK(!MeasurePane(in, panes, kRoofWindow).valid);
    }
    {
        // Looking straight down at it, the door window out of view: still the lower window, not the door window.
        const CameraModel cam = MakeCamera(eye, Euler{0.25, -78.0 / 360.0, 0.0}, 0.889, 0.5);
        const GlassFitInput in = QuadView(cam, {kDoorWindow, kLowerWindow}, depth, coverage, 160, 90);
        const auto panes = FindGlassPanes(in);
        RR_CHECK(!MeasurePane(in, panes, kLeftWindow).valid);
        const SidePaneResult lower = MeasurePane(in, panes, kLowerLeftWindow);
        RR_CHECK(lower.valid);
        RR_CHECK(Dot(lower.normal, lowerNormal) > 0.995);
    }
    // The lower window of the other side is its mirror image.
    RR_CHECK(MirrorSlot(kLowerLeftWindow) == kLowerRightWindow);
    RR_CHECK(MirrorSlot(kLowerRightWindow) == kLowerLeftWindow);
    SidePaneResult l;
    l.slot = kLowerLeftWindow;
    l.left = true;
    l.normal = lowerNormal;
    RR_CHECK(MirrorSidePane(l).slot == kLowerRightWindow);
    RR_CHECK(!MirrorSidePane(l).left);
}

RR_TEST(Calibration_RoofGlassIsAPaneOfItsOwn) {
    // A glass roof hatch 0.46 m above the eye, x -0.35..0.35, z -0.6..0.1, seen looking up and to the right.
    const Vec3 eye{-0.775, 1.562, 0.296};
    const GlassQuad roof{{-0.35, 2.02, 0.10}, {0.70, 0.0, 0.0}, {0.0, 0.0, -0.70}};
    const CameraModel cam = MakeCamera(eye, Euler{-54.8 / 360.0, 25.8 / 360.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    const GlassFitInput in = QuadView(cam, {kDoorWindow, roof}, depth, coverage, 160, 90);
    const auto panes = FindGlassPanes(in);
    const SidePaneResult r = MeasurePane(in, panes, kRoofWindow);
    RR_CHECK(r.valid);
    RR_CHECK(r.slot == kRoofWindow);
    RR_CHECK(r.normal.y > 0.99);
    RR_CHECK_NEAR(r.offset, 2.02, 0.02);
    RR_CHECK(MirrorSlot(kRoofWindow) < 0); // centred glass: no mirror image
    // Glass facing up has no "up the glass": v runs forward, u across (to the left, so that n = v x u points up).
    const GlassPlane rp = SideWindowPlane(r.normal, r.offset, r.uMin, r.uMax, r.vMin, r.vMax);
    RR_CHECK(rp.basis.v.z < -0.99);
    RR_CHECK(rp.basis.u.x < -0.99);
    if (!r.cutUMin && !r.cutUMax) RR_CHECK_NEAR(r.uMax - r.uMin, 0.70, 0.05);
    if (!r.cutVMin && !r.cutVMax) RR_CHECK_NEAR(r.vMax - r.vMin, 0.70, 0.05);
    // Gravity lies across the glass: a level truck's roof glass gives drops no downhill direction.
    RR_CHECK(std::fabs(Dot(rp.basis.u, Vec3{0.0, -1.0, 0.0})) < 0.02);
    RR_CHECK(std::fabs(Dot(rp.basis.v, Vec3{0.0, -1.0, 0.0})) < 0.02);
}

RR_TEST(Calibration_RoofWindowRectangleLiesOnItsGlass) {
    // A roof hatch tilted 5.4 deg forward (the Scania R 2016's and S's: normal (0, 0.996, -0.094)), 0.80 x 0.50 m, its
    // centre 0.6 m ahead of the eye and 0.25 m to its right, seen looking up at it: the rectangle the panes are drawn in
    // (SideWindowPlane from the measured extents) lies on the glass - its corners on the hatch's corners.
    const Vec3 eye{-0.683, 1.254, 0.384};
    const double tilt = 5.4 * kPi / 180.0;
    const Vec3 along{0.0, std::sin(tilt), -std::cos(tilt)}; // forward along the glass, rising
    const Vec3 centre{-0.433, 2.29, -0.216};
    const GlassQuad hatch{centre - Vec3{0.40, 0.0, 0.0} - along * 0.25, {0.80, 0.0, 0.0}, along * 0.50};
    const CameraModel cam = MakeCamera(eye, Euler{0.0, 50.0 / 360.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    const GlassFitInput in = QuadView(cam, {hatch}, depth, coverage, 160, 90);
    const auto panes = FindGlassPanes(in);
    const SidePaneResult r = MeasurePane(in, panes, kRoofWindow);
    RR_CHECK(r.valid);
    if (!r.valid) return;
    const GlassPlane g = SideWindowPlane(r.normal, r.offset, r.uMin, r.uMax, r.vMin, r.vMax);
    const Vec3 rect[4] = {g.origin - g.basis.u * (0.5 * g.width), g.origin + g.basis.u * (0.5 * g.width),
                          g.origin - g.basis.u * (0.5 * g.width) + g.basis.v * g.height, g.origin + g.basis.u * (0.5 * g.width) + g.basis.v * g.height};
    const Vec3 glass[4] = {hatch.c, hatch.c + hatch.a, hatch.c + hatch.b, hatch.c + hatch.a + hatch.b};
    for (const Vec3& corner : rect) {
        double nearest = 1e9;
        for (const Vec3& q : glass) nearest = std::min(nearest, Length(corner - q));
        RR_CHECK(nearest < 0.04);
    }
}

RR_TEST(Calibration_CurvedWindshieldTopIsNoRoofWindow) {
    // The top of a windshield curving into the roof (the Volvo FH 2021's tinted band, its normal measured (-0.05, 0.89,
    // -0.46)): glass facing up and forward, 0.3 m above the eye, on an arc of 0.35 m radius whose outward normal turns from
    // 45 to 85 deg above the horizontal - 12 facets, 2 m wide. Seen looking ahead and a little up, as at rest: one pane,
    // taken for the roof by its normal, and no roof window (it is not flat: 5.5 mm spread here).
    const Vec3 eye{-0.775, 1.562, 0.296};
    const Vec3 centre{0.0, 1.62, -0.50};
    constexpr double kRadius = 0.35;
    auto onArc = [&](double deg) {
        const double a = deg * kPi / 180.0;
        return centre + Vec3{-1.0, kRadius * std::sin(a), -kRadius * std::cos(a)};
    };
    std::vector<GlassQuad> band;
    constexpr int kFacets = 12;
    for (int i = 0; i < kFacets; ++i) {
        const Vec3 p0 = onArc(45.0 + 40.0 * i / kFacets), p1 = onArc(45.0 + 40.0 * (i + 1) / kFacets);
        band.push_back({p0, {2.0, 0.0, 0.0}, p1 - p0});
    }
    const CameraModel cam = MakeCamera(eye, Euler{0.0, 12.0 / 360.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    const GlassFitInput in = QuadView(cam, band, depth, coverage, 160, 90);
    const auto panes = FindGlassPanes(in);
    RR_CHECK(!panes.empty());
    const SidePaneResult r = MeasurePane(in, panes, kRoofWindow);
    RR_CHECK(!r.valid);
    RR_CHECK(r.spread > kRoofFlat);
    RR_CHECK(std::string(r.reason) == "roof glass not flat (the windshield's top)");
}

RR_TEST(Calibration_DomedRoofHatchLyingLevelIsRoofGlass) {
    // A roof hatch domed a little (the Actros MegaSpace's scattered 4.1 mm about its plane, session s106), lying level 0.7 m
    // above the eye: 0.6 x 0.6 m, an arc of 2.5 m radius across its length (18 mm high) in 12 facets. Looked up at 40 deg:
    // roof glass all the same - more scattered than a flat window, but level, unlike the windshield's curved top.
    const Vec3 eye{-0.70, 1.55, 0.40};
    const double topY = eye.y + 0.70, midZ = eye.z - 0.45;
    constexpr double kRadius = 2.5, kHalf = 0.30;
    auto onDome = [&](double z) { return Vec3{eye.x - kHalf, topY + std::sqrt(kRadius * kRadius - z * z) - kRadius, midZ + z}; };
    std::vector<GlassQuad> hatch;
    constexpr int kFacets = 12;
    for (int i = 0; i < kFacets; ++i) {
        const double z0 = -kHalf + 2.0 * kHalf * i / kFacets, z1 = -kHalf + 2.0 * kHalf * (i + 1) / kFacets;
        hatch.push_back({onDome(z0), {2.0 * kHalf, 0.0, 0.0}, onDome(z1) - onDome(z0)});
    }
    const CameraModel cam = MakeCamera(eye, Euler{0.0, 40.0 / 360.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    const GlassFitInput in = QuadView(cam, hatch, depth, coverage, 160, 90);
    const auto panes = FindGlassPanes(in);
    RR_CHECK(!panes.empty());
    const SidePaneResult r = MeasurePane(in, panes, kRoofWindow);
    std::printf("    domed hatch: spread %.4f m, valid %d (%s), normal %+.3f %+.3f %+.3f, %.2f x %.2f m\n", r.spread, r.valid ? 1 : 0,
                r.reason ? r.reason : "", r.normal.x, r.normal.y, r.normal.z, r.uMax - r.uMin, r.vMax - r.vMin);
    RR_CHECK(r.spread > kRoofFlat);
    RR_CHECK(r.spread < kRoofCurved);
    RR_CHECK(r.valid);
}

// A car's rear window (American Truck Simulator, the Ford Bronco: 1.5 x 0.48 m of glass 1.9 m behind the driver, its top leaning
// forward), seen looking back over the right shoulder with the left rear door's window beside it: a pane of its own, in the
// rear slot - not a windshield (it faces the other way), not the door window's.
// American Truck Simulator's cars (session 146b, 2026-11-10; the user: "teve outros veículos no teste que não estava detectando
// o vidro da forma correta"). The Crown Victoria's door glass leans 29 deg in toward the roof: it was no door window by its
// normal, and both its door windows stayed without a pane. The Mustang's rear glass lies nearly flat: taken for roof glass,
// it was refused for not being above the eye.
RR_TEST(Calibration_CarGlassThatLeansFar) {
    {
        const Vec3 eye{-0.42, 1.77, 2.12};
        const Vec3 across{0.0, 0.0, -0.844}, up{0.487 * 0.458, 0.873 * 0.458, 0.0};
        const Vec3 centre = eye + Vec3{-0.331, -0.026, -0.346};
        const GlassQuad door{centre - across * 0.5 - up * 0.5, across, up};
        const CameraModel cam = MakeCamera(eye, Euler{80.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(cam, {door}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        bool left = false;
        for (const auto& p : panes) left = left || p.kind == GlassPane::Kind::LeftWindow;
        RR_CHECK(left);
        const SidePaneResult r = MeasurePane(in, panes, kLeftWindow);
        RR_CHECK(r.valid);
        RR_CHECK(r.normal.x < -0.8 && r.normal.y > 0.4); // out of the cabin, and up: the glass leans in
        const GlassPlane lp = SideWindowPlane(r.normal, r.offset, r.uMin, r.uMax, r.vMin, r.vMax);
        if (!r.cutVMin && !r.cutVMax) RR_CHECK_NEAR(lp.height, 0.458, 0.06);
        std::printf("    door glass leaning 29 deg: %s, %.2f x %.2f m, normal (%+.2f, %+.2f, %+.2f), %d cells%s\n", r.valid ? "a door window" : r.reason,
                    lp.width, lp.height, r.normal.x, r.normal.y, r.normal.z, r.cells, r.valid ? "" : " - REFUSED");
    }
    {
        // A fastback's rear glass, 1.3 m wide and 1.0 m long, 25 deg above the horizontal, behind the driver; seen looking back.
        const Vec3 eye{-0.39, 1.93, 2.15};
        const Vec3 a{1.30, 0.0, 0.0}, b{0.0, 0.42, -0.91};
        const Vec3 centre = eye + Vec3{0.39, -0.05, 1.45};
        const GlassQuad rear{centre - a * 0.5 - b * 0.5, a, b};
        const CameraModel cam = MakeCamera(eye, Euler{165.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(cam, {rear}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        bool rearKind = false, roofKind = false;
        for (const auto& p : panes) {
            rearKind = rearKind || p.kind == GlassPane::Kind::Rear;
            roofKind = roofKind || p.kind == GlassPane::Kind::Roof;
        }
        RR_CHECK(rearKind);
        RR_CHECK(!roofKind);
        const SidePaneResult r = MeasurePane(in, panes, kRearWindow);
        RR_CHECK(r.valid);
        RR_CHECK(r.normal.y > 0.7 && r.normal.z > 0.2); // up and back
        std::printf("    fastback rear glass: %s, normal (%+.2f, %+.2f, %+.2f), %d cells\n", r.valid ? "the rear window" : r.reason, r.normal.x,
                    r.normal.y, r.normal.z, r.cells);
    }
    {
        // The same glass above and ahead of the driver is roof glass, as before.
        const Vec3 eye{-0.39, 1.93, 2.15};
        const Vec3 a{0.80, 0.0, 0.0}, b{0.0, 0.12, -0.50};
        const Vec3 centre = eye + Vec3{0.39, 0.55, -0.10};
        const GlassQuad hatch{centre - a * 0.5 - b * 0.5, a, b};
        const CameraModel cam = MakeCamera(eye, Euler{0.0, 40.0 / 360.0, 0.0}, 1.4222, 0.8);
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(cam, {hatch}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        bool rearKind = false, roofKind = false;
        for (const auto& p : panes) {
            rearKind = rearKind || p.kind == GlassPane::Kind::Rear;
            roofKind = roofKind || p.kind == GlassPane::Kind::Roof;
        }
        std::printf("    hatch above the driver: %zu panes, roof %d, rear %d\n", panes.size(), roofKind, rearKind);
        RR_CHECK(!rearKind);
        RR_CHECK(roofKind || panes.empty());
    }
}

// A rear window whose ends come round toward the doors (the Crown Victoria's): the rectangle is that of all its glass, not of
// its flat middle - an end piece beyond it took no water.
RR_TEST(Calibration_CurvedRearWindowIsMeasuredWhole) {
    const Vec3 eye{-0.20, 1.77, 1.96};
    const Vec3 up{0.0, 0.50, -0.34}; // up the glass: leaning forward toward the roof
    const double zBack = 3.55;
    // The flat middle, 1.0 m wide, and an end either side: 0.25 m long, turned 20 deg toward the front.
    const double c = std::cos(20.0 * 3.14159265358979 / 180.0), sn = std::sin(20.0 * 3.14159265358979 / 180.0);
    const GlassQuad middle{{-0.50, 1.55, zBack}, {1.00, 0.0, 0.0}, up};
    const GlassQuad left{{-0.50 - 0.25 * c, 1.55, zBack - 0.25 * sn}, {0.25 * c, 0.0, 0.25 * sn}, up};
    const GlassQuad right{{0.50, 1.55, zBack}, {0.25 * c, 0.0, -0.25 * sn}, up};
    const CameraModel cam = MakeCamera(eye, Euler{176.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    GlassFitInput in = QuadView(cam, {middle, left, right}, depth, coverage, 160, 90);
    in.defaultEye = eye;
    const auto panes = FindGlassPanes(in);
    const SidePaneResult r = MeasurePane(in, panes, kRearWindow);
    RR_CHECK(r.valid);
    const GlassPlane rp = SideWindowPlane(r.normal, r.offset, r.uMin, r.uMax, r.vMin, r.vMax);
    std::printf("    curved rear window (1.00 m flat, two ends of 0.25 m at 20 deg: 1.47 m across): measured %.2f m wide, %d cells, cut u %d/%d\n", rp.width,
                r.cells, r.cutUMin, r.cutUMax);
    if (!r.cutUMin && !r.cutUMax) RR_CHECK(rp.width > 1.38);
}

// Glass with the cabin behind it is the cabin's own - a bus's partition behind the driver, facing back like a rear window - and no
// window (sim::kCabinGlassShare, shaders/calib.hlsl g_cabinGrid): the same view with the outside behind that glass gives the rear window.
RR_TEST(Calibration_GlassWithTheCabinBehindIsNoWindow) {
    const Vec3 eye{-0.40, 1.43, 2.11};
    const GlassQuad rear{{-0.75, 1.25, 4.05}, {1.50, 0.0, 0.0}, {0.0, 0.46, -0.12}};
    const CameraModel cam = MakeCamera(eye, Euler{170.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    GlassFitInput in = QuadView(cam, {rear}, depth, coverage, 160, 90);
    in.defaultEye = eye;
    std::vector<float> cabin(depth.size(), 1.0f);
    in.cabinBehind = cabin.data();
    const auto inside = FindGlassPanes(in);
    bool found = false;
    for (const auto& p : inside) {
        found = found || p.kind == GlassPane::Kind::Rear;
        if (p.kind == GlassPane::Kind::Rear) RR_CHECK_NEAR(p.cabinBehind, 1.0, 1e-6);
    }
    RR_CHECK(found);                                        // still seen as glass facing back...
    RR_CHECK(!MeasurePane(in, inside, kRearWindow).valid);  // ...and no window
    std::fill(cabin.begin(), cabin.end(), 0.1f);            // the outside behind it (a blade or a mirror of the cabin's in a corner)
    const auto outside = FindGlassPanes(in);
    RR_CHECK(MeasurePane(in, outside, kRearWindow).valid);
    // The cabin behind it again, but the game rains on that glass (its rear pane, where the glass lies): a window after all - some
    // trucks draw parts of their outside with the cabin (the DAF XF Euro 6's door window, session s170e).
    std::fill(cabin.begin(), cabin.end(), 1.0f);
    in.rainPanes.push_back({Vec3{0.0, 1.25 + 0.23, 4.05 - 0.06}, Vec3{1.0, 0.0, 0.0}, Normalize(Vec3{0.0, 0.46, -0.12}), Vec2{0.75, 0.24}});
    const auto rained = FindGlassPanes(in);
    RR_CHECK(MeasurePane(in, rained, kRearWindow).valid);
}

RR_TEST(Calibration_RearWindowIsAPaneOfItsOwn) {
    const Vec3 eye{-0.40, 1.43, 2.11};
    const GlassQuad rear{{-0.75, 1.25, 4.05}, {1.50, 0.0, 0.0}, {0.0, 0.46, -0.12}};
    const GlassQuad rearDoor{{-0.74, 1.20, 3.00}, {0.0, 0.0, -0.80}, {0.03, 0.50, 0.0}};
    const CameraModel cam = MakeCamera(eye, Euler{170.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
    std::vector<float> depth, coverage;
    GlassFitInput in = QuadView(cam, {rear, rearDoor}, depth, coverage, 160, 90);
    in.defaultEye = eye;
    const auto panes = FindGlassPanes(in);
    bool rearKind = false;
    for (const auto& p : panes) rearKind = rearKind || p.kind == GlassPane::Kind::Rear;
    RR_CHECK(rearKind);
    const SidePaneResult r = MeasurePane(in, panes, kRearWindow);
    RR_CHECK(r.valid);
    RR_CHECK(r.slot == kRearWindow);
    RR_CHECK(r.normal.z > 0.9); // out of the cabin: back
    RR_CHECK(MirrorSlot(kRearWindow) < 0);
    const GlassPlane rp = SideWindowPlane(r.normal, r.offset, r.uMin, r.uMax, r.vMin, r.vMax);
    RR_CHECK(rp.basis.v.y > 0.9); // up the glass
    if (!r.cutUMin && !r.cutUMax) RR_CHECK_NEAR(rp.width, 1.50, 0.08);
    if (!r.cutVMin && !r.cutVMax) RR_CHECK_NEAR(rp.height, std::sqrt(0.46 * 0.46 + 0.12 * 0.12), 0.06);
    // The rectangle lies on the glass: its middle within 2 cm of the quad's.
    const Vec3 mid = rp.origin + rp.basis.v * (0.5 * rp.height), want = rear.c + rear.a * 0.5 + rear.b * 0.5;
    if (r.complete) RR_CHECK(Length(mid - want) < 0.05);
    // No windshield in this view, and the door window behind the driver is still the left side's.
    RR_CHECK(!FitWindshield(in, panes).valid);
    std::printf("    rear window: %.2f x %.2f m, normal (%+.2f, %+.2f, %+.2f), %d cells, cut u %d/%d v %d/%d\n", rp.width, rp.height, r.normal.x, r.normal.y,
                r.normal.z, r.cells, r.cutUMin, r.cutUMax, r.cutVMin, r.cutVMax);
}

RR_TEST(Calibration_DoorWindowAgainstItsWindshield) {
    // The user's glass store, 2026-11-10 (Euro Truck Simulator 2). The Iveco Stralis: eye (-0.7447, 1.2547, 0.4522), windshield
    // bottom -0.37024 m, 0.86246 m high, rake 13.8119 deg. Its door window as first measured: plane 1.224 m out, 0.81 m high,
    // top at 1.626 m. What a truck switch stored instead: 1.139 m out, 1.185 x 1.205 m, top at 2.020 m - other glass, drawn
    // for a moment after the truck was loaded.
    const Vec3 eye{-0.7447, 1.2547, 0.4522};
    const double real = DoorWindowAboveWindshield(eye, -0.37024, 0.86246, 13.8119, {1.0, -0.0005, 0.003}, 1.224, -0.416, 0.686, 0.814, 1.626);
    const double other = DoorWindowAboveWindshield(eye, -0.37024, 0.86246, 13.8119, {1.0, -0.00046, 0.0}, 1.13938, -0.41243, 0.77281, 0.81506, 2.02032);
    std::printf("    Stralis: its door window's top %+.3f m against the windshield's, the other glass %+.3f m\n", real, other);
    RR_CHECK(real < 0.0 && real > -0.30);
    RR_CHECK(other > kDoorAboveWindshield);
    // The MAN TGX's line of the same store: its XXL cab's own glass, the door's with the window above it in one pane
    // (1.416 x 1.199 m; measured again in session s151c, 1.40 x 1.17 m on both sides) - the highest real one, and kept.
    const double man = DoorWindowAboveWindshield({-0.7951, 1.4123, 0.5122}, -0.46639, 1.05606, 11.6989, {1.0, -0.000497, -0.000003}, 1.21081, -0.45471,
                                                 0.96115, 0.85960, 2.05890);
    std::printf("    MAN TGX (XXL cab): its glass %+.3f m\n", man);
    RR_CHECK(man > 0.0 && man < kDoorAboveWindshield - 0.05);
    RR_CHECK(other > kDoorAboveWindshield + 0.10);
    // The Scania R's right door window of that store, the highest real one against its windshield: 3 cm below its top.
    const double scania = DoorWindowAboveWindshield({-0.6726, 1.2139, 0.3115}, -0.46399, 0.76978, 5.0907, {0.999837, -0.000296, -0.018040}, 1.14539, -0.32531,
                                                    0.55490, 0.74301, 1.48816);
    std::printf("    Scania R: its door window %+.3f m\n", scania);
    RR_CHECK(scania < 0.0 && scania > -0.10);
}

// A sleeper's side window (American Truck Simulator, the user's reports of 2026-11-10; planes and places as measured in session
// 159a): behind the driver's door, on the door window's plane past a long stretch of wall (Kenworth T680 and W900, Volvo VNL
// 2025: the door's pane used to stretch 1.8 to 2.9 m along the cab) or on a wall of its own farther out (International
// LoneStar: 16 cm, its glass in no pane and dry). Each is the sleeper slot's; the door window keeps its own glass.
// More panes in one view than the six the search stopped at: every one is found (the small windows came last and were left out).
RR_TEST(Calibration_MoreThanSixPanesInOneView) {
    const Vec3 eye{-0.5, 1.4, 0.0};
    const Vec3 up{0.0, 1.0, 0.0}, back{0.0, 0.0, 1.0};
    const CameraModel cam = MakeCamera(eye, Euler{90.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8); // looking left
    std::vector<GlassQuad> quads;
    // Eight flat pieces of side glass, each on a plane of its own (10 cm apart: far outside a flat pane's 1.2 cm band).
    for (int i = 0; i < 8; ++i) {
        const double x = -1.6 - 0.10 * i, z0 = -1.20 + 0.33 * i, y0 = (i % 2) ? 1.50 : 1.00;
        quads.push_back(GlassQuad{Vec3{x, y0, z0}, back * 0.30, up * 0.36});
    }
    std::vector<float> depth, coverage;
    GlassFitInput in = QuadView(cam, quads, depth, coverage, 160, 90);
    in.defaultEye = eye;
    const auto panes = FindGlassPanes(in);
    int side = 0;
    for (const auto& p : panes) side += p.kind == GlassPane::Kind::LeftWindow ? 1 : 0;
    std::printf("    %zu panes found, %d of them side glass\n", panes.size(), side);
    RR_CHECK(side >= 8);
}

// A small piece of a car's leaning side glass (a rear door's window from the driver's seat): a pane, as a truck's upright one is.
RR_TEST(Calibration_SmallLeaningSideGlassIsAPane) {
    const Vec3 eye{-0.3, 1.2, 0.0};
    const Vec3 back{0.0, 0.0, 1.0}, lean{0.49, 0.87, 0.0}; // the glass leans in toward the roof: normal (-0.87, +0.49, 0)
    const CameraModel cam = MakeCamera(eye, Euler{115.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8); // over the left shoulder
    std::vector<float> depth, coverage;
    GlassFitInput in = QuadView(cam, {GlassQuad{Vec3{-0.95, 1.05, 0.90}, back * 0.25, lean * 0.22}}, depth, coverage, 160, 90);
    in.defaultEye = eye;
    const auto panes = FindGlassPanes(in);
    RR_CHECK(panes.size() == 1);
    if (!panes.empty()) {
        std::printf("    %zu cells, normal (%+.2f, %+.2f, %+.2f)\n", panes[0].cells.size(), panes[0].normal.x, panes[0].normal.y, panes[0].normal.z);
        RR_CHECK(panes[0].cells.size() >= 30 && panes[0].cells.size() < 120); // under the 120 cells a pane needs otherwise
        RR_CHECK(panes[0].kind == GlassPane::Kind::LeftWindow);
    }
}

RR_TEST(Calibration_SleeperWindowBehindTheDoor) {
    const Vec3 eye{-0.5, 1.4, 0.0};
    const Vec3 up{0.0, 1.0, 0.0}, back{0.0, 0.0, 1.0};
    auto quad = [&](double x, double z0, double z1, double y0, double y1) { return GlassQuad{Vec3{x, y0, z0}, back * (z1 - z0), up * (y1 - y0)}; };
    const CameraModel cam = MakeCamera(eye, Euler{115.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8); // over the left shoulder
    {
        // One plane: the door's glass ends 5 cm ahead of the eye, the sleeper's begins 0.9 m behind it.
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(cam, {quad(-1.06, -0.90, -0.05, 1.15, 1.70), quad(-1.06, 0.90, 1.30, 1.25, 1.65)}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        const SidePaneResult door = MeasurePane(in, panes, kLeftWindow), sleeper = MeasurePane(in, panes, kLeftSleeperWindow);
        RR_CHECK(sleeper.valid);
        RR_CHECK_NEAR(sleeper.uMax - sleeper.uMin, 0.40, 0.08);
        RR_CHECK_NEAR(sleeper.vMax - sleeper.vMin, 0.40, 0.06);
        RR_CHECK(door.cells > 0 && door.uMax - door.uMin < 0.95); // its own glass, not the 2.2 m of the wall
        RR_CHECK(!MeasurePane(in, panes, kRightSleeperWindow).valid);
        std::printf("    one plane: door %.2f m long (%d cells, %s), sleeper %.2f x %.2f m (%d cells)\n", door.uMax - door.uMin, door.cells,
                    door.valid ? "valid" : door.reason, sleeper.uMax - sleeper.uMin, sleeper.vMax - sleeper.vMin, sleeper.cells);
    }
    {
        // A sleeper wider than the cab: its window on a plane 16 cm farther out.
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(cam, {quad(-1.06, -0.90, -0.05, 1.15, 1.70), quad(-1.22, 0.70, 1.20, 1.30, 1.63)}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        const SidePaneResult door = MeasurePane(in, panes, kLeftWindow), sleeper = MeasurePane(in, panes, kLeftSleeperWindow);
        RR_CHECK(sleeper.valid);
        RR_CHECK_NEAR(sleeper.offset, 1.22, 0.02);
        RR_CHECK_NEAR(sleeper.uMax - sleeper.uMin, 0.50, 0.08);
        RR_CHECK(door.cells > 0 && door.uMax - door.uMin < 0.95);
        std::printf("    its own plane: sleeper %.2f x %.2f m, %.2f m from the centre line (%d cells)\n", sleeper.uMax - sleeper.uMin,
                    sleeper.vMax - sleeper.vMin, sleeper.offset, sleeper.cells);
    }
    {
        // The sleeper's window alone in view (the head turned farther back): it is no door window.
        const CameraModel back2 = MakeCamera(eye, Euler{150.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(back2, {quad(-1.22, 0.70, 1.20, 1.30, 1.63)}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        RR_CHECK(MeasurePane(in, panes, kLeftSleeperWindow).valid);
        RR_CHECK(MeasurePane(in, panes, kLeftWindow).cells == 0);
    }
    {
        // A cab without a sleeper window: the door window as before, nothing in the sleeper slot.
        const CameraModel side = MakeCamera(eye, Euler{80.0 / 360.0, 0.0, 0.0}, 1.4222, 0.8);
        std::vector<float> depth, coverage;
        GlassFitInput in = QuadView(side, {quad(-1.06, -0.90, 0.10, 1.15, 1.70)}, depth, coverage, 160, 90);
        in.defaultEye = eye;
        const auto panes = FindGlassPanes(in);
        const SidePaneResult door = MeasurePane(in, panes, kLeftWindow);
        RR_CHECK(door.valid);
        RR_CHECK(!MeasurePane(in, panes, kLeftSleeperWindow).valid);
    }
}
