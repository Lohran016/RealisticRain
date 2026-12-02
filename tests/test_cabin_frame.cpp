// The game's own cabin camera (a cabin draw's vertex-shader constants) and the engine's glass panes (sim/cabin_frame.h).
// The numbers of the "Captured" tests are the game's: Euro Truck Simulator 2 1.62.3.3, the Scania Touring, harness dump_glass
// of 2026-11-13 (session gp01).

#include <algorithm>
#include <cmath>
#include <iterator>

#include "simulation/cabin_frame.h"
#include "test_framework.h"

using namespace rr;
using namespace rr::sim;

namespace {

// c0..c7 of a cabin glass draw with the head turned 59.4 deg to the left and 5.2 deg down (gp01_left, draw 96).
const float kLeftDraw[32] = {0.509041071f,   -0.000138391813f, -0.860741913f,  -0.216912389f, -0.0784096941f, 0.995834649f,   -0.0465314575f, 0.112836242f,
                             0.857163012f,   0.0911769718f,    0.506909847f,   0.139139682f,  0.0f,           0.0f,           0.0f,           1.0f,
                             0.545237601f,   -0.000148232473f, -0.921946943f,  -0.232336432f, -0.149307013f,  1.89625919f,    -0.0886047706f, 0.214861736f,
                             0.00575278373f, 0.000611927244f,  0.00340208667f, 0.101604968f,  -0.857163012f,  -0.0911769718f, -0.506909847f,  -0.139139682f};

// The constants a camera would give: rows of model-to-view (z backward) and of model-to-clip for a projection with the given
// half-angle tangents and centre offset.
void MakeDraw(const CameraModel& cam, const Vec3& modelOrigin, double offX, double offY, float out[32]) {
    const Vec3 rows[3] = {cam.right, cam.up, -cam.forward};
    const Vec3 eyeModel = cam.eye - modelOrigin;
    double t[3];
    for (int i = 0; i < 3; ++i) {
        t[i] = -Dot(rows[i], eyeModel);
        out[i * 4 + 0] = static_cast<float>(rows[i].x);
        out[i * 4 + 1] = static_cast<float>(rows[i].y);
        out[i * 4 + 2] = static_cast<float>(rows[i].z);
        out[i * 4 + 3] = static_cast<float>(t[i]);
    }
    out[12] = out[13] = out[14] = 0.0f;
    out[15] = 1.0f;
    const Vec3 w = cam.forward;
    const double wt = -t[2];
    const double ax = 1.0 / cam.tanHalfFovX, ay = 1.0 / cam.tanHalfFovY;
    const Vec3 x = cam.right * ax + w * offX, y = cam.up * ay + w * offY;
    const double xt = ax * t[0] + offX * wt, yt = ay * t[1] + offY * wt;
    const double clip[4][4] = {{x.x, x.y, x.z, xt}, {y.x, y.y, y.z, yt}, {w.x * -0.0067, w.y * -0.0067, w.z * -0.0067, 0.1}, {w.x, w.y, w.z, wt}};
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) out[16 + r * 4 + k] = static_cast<float>(clip[r][k]);
}

EnginePane TouringWindshield() {
    EnginePane p;
    p.pos = {0.644926012, 0.138932005, -0.898459971};
    p.qw = 0.993592143;
    p.qx = 0.113025017;
    p.half = {1.23515499, 0.923300028};
    p.edgeDeg = 50.0;
    p.liveDrops = 13606;
    p.wiperCount = 2;
    p.wiper[0] = {{-0.749392271, -0.729160666}, {0.217906475, -0.487851441}, {-0.749392271, -0.729160666}, {0.217906475, -0.487851441}, true, 24, 1.0};
    p.wiper[1] = {{0.740523458, -0.816268623}, {-0.246227711, -0.665927887}, {0.740523458, -0.816268623}, {-0.246227711, -0.665927887}, true, 28, 1.0};
    return p;
}

EnginePane SidePane(const Vec3& pos, double qw, double qy, const Vec2& half) {
    EnginePane p;
    p.pos = pos;
    p.qw = qw;
    p.qy = qy;
    p.half = half;
    return p;
}

} // namespace

RR_TEST(CabinFrame_CapturedDrawDecodes) {
    CabinDraw d;
    RR_CHECK(DecodeCabinDraw(kLeftDraw, d));
    // The projection the plugin had read for that frame from the game's projection matrix.
    RR_CHECK_NEAR(d.tanHalfFovX, 0.933613, 2e-5);
    RR_CHECK_NEAR(d.tanHalfFovY, 0.525157, 2e-5);
    RR_CHECK_NEAR(d.offCentreX, 0.0, 1e-5);
    RR_CHECK_NEAR(d.offCentreY, 0.0, 1e-5);
    // The eye in the interior model: the head moved back and down by the game's own look-left movement.
    const Vec3 eye = EyeInModel(d);
    RR_CHECK_NEAR(eye.x, 0.0, 1e-3);
    RR_CHECK_NEAR(eye.y, -0.1251, 1e-3);
    RR_CHECK_NEAR(eye.z, -0.2520, 1e-3);
}

RR_TEST(CabinFrame_CapturedDrawAgreesWithTheTelemetryCameraAtRest) {
    // That frame's camera as the plugin modelled it from the telemetry (the head still for over a second): the game's own is the
    // same within 2 mm and 0.05 deg (the modelled axes above are rounded to six places: 0.02 deg of that is the rounding) - and
    // stays right when the telemetry is not (a turning head, a head tracker).
    CabinDraw d;
    RR_CHECK(DecodeCabinDraw(kLeftDraw, d));
    const Vec3 defaultEye{-0.645, -0.8, -2.7};
    CameraModel modelled;
    modelled.eye = {-0.645, -0.926, -2.952};
    modelled.right = Normalize(Vec3{0.509041, 0.0, -0.860742});
    modelled.up = Normalize(Vec3{-0.07843, 0.99584, -0.046384});
    modelled.forward = Normalize(Vec3{-0.857161, -0.091119, -0.506924});
    const CameraModel game = CameraOf(d, defaultEye);
    const CameraGap gap = GapBetween(game, modelled);
    RR_CHECK(gap.mm < 2.0);
    RR_CHECK(gap.deg < 0.05);
    // The map between the two views is then the identity, within those.
    const ViewMap map = GameToModelled(game, modelled);
    RR_CHECK_NEAR(map.r[0].x, 1.0, 1e-6);
    RR_CHECK_NEAR(map.r[1].y, 1.0, 1e-6);
    RR_CHECK_NEAR(map.r[2].z, 1.0, 1e-6);
    RR_CHECK(Length(map.t) < 0.002);
}

RR_TEST(CabinFrame_DecodeRecoversAnyCamera) {
    // A camera somewhere in the cabin, turned and rolled, symmetric and off centre (a headset's eye).
    const Vec3 origin{-0.7, 1.5, 0.3};
    for (int k = 0; k < 4; ++k) {
        CameraModel cam = MakeCamera(origin + Vec3{0.05 * k, -0.02 * k, 0.11 * k}, Euler{0.07 * k, -0.03 * k, 0.01 * k}, 0.9 + 0.1 * k, 0.5 + 0.05 * k);
        const double offX = k == 3 ? 0.137 : 0.0, offY = k == 3 ? -0.052 : 0.0;
        float c[32];
        MakeDraw(cam, origin, offX, offY, c);
        CabinDraw d;
        RR_CHECK(DecodeCabinDraw(c, d));
        const CameraModel got = CameraOf(d, origin);
        RR_CHECK(Length(got.eye - cam.eye) < 1e-5);
        RR_CHECK(Length(got.right - cam.right) < 1e-5);
        RR_CHECK(Length(got.up - cam.up) < 1e-5);
        RR_CHECK(Length(got.forward - cam.forward) < 1e-5);
        RR_CHECK_NEAR(d.tanHalfFovX, cam.tanHalfFovX, 1e-5);
        RR_CHECK_NEAR(d.tanHalfFovY, cam.tanHalfFovY, 1e-5);
        RR_CHECK_NEAR(d.offCentreX, offX, 1e-5);
        RR_CHECK_NEAR(d.offCentreY, offY, 1e-5);
    }
}

RR_TEST(CabinFrame_DecodeRejectsOtherLayouts) {
    CabinDraw d;
    float c[32];
    // Not a rotation (a skinned mesh's bone palette, a scale).
    std::copy(std::begin(kLeftDraw), std::end(kLeftDraw), c);
    c[0] *= 1.2f;
    RR_CHECK(!DecodeCabinDraw(c, d));
    // The fourth constant is not (0, 0, 0, 1).
    std::copy(std::begin(kLeftDraw), std::end(kLeftDraw), c);
    c[15] = 0.0f;
    RR_CHECK(!DecodeCabinDraw(c, d));
    // The clip rows belong to another view.
    std::copy(std::begin(kLeftDraw), std::end(kLeftDraw), c);
    c[28] = 0.0f, c[29] = 0.0f, c[30] = -1.0f;
    RR_CHECK(!DecodeCabinDraw(c, d));
    // A mirrored view (left-handed rows).
    std::copy(std::begin(kLeftDraw), std::end(kLeftDraw), c);
    for (int k = 0; k < 4; ++k) c[k] = -c[k], c[16 + k] = -c[16 + k];
    RR_CHECK(!DecodeCabinDraw(c, d));
    // Not numbers.
    std::copy(std::begin(kLeftDraw), std::end(kLeftDraw), c);
    c[5] = std::nanf("");
    RR_CHECK(!DecodeCabinDraw(c, d));
    RR_CHECK(!DecodeCabinDraw(nullptr, d));
}

RR_TEST(CabinFrame_GameToModelledCarriesAPoint) {
    // The same cabin point seen by both cameras: the map takes its game-view coordinates to the modelled view's.
    const CameraModel game = MakeCamera(Vec3{-0.6, 1.4, 0.2}, Euler{0.11, -0.02, 0.005}, 0.9, 0.5);
    const CameraModel modelled = MakeCamera(Vec3{-0.75, 1.52, 0.31}, Euler{0.07, -0.035, 0.0}, 0.9, 0.5);
    const ViewMap map = GameToModelled(game, modelled);
    const Vec3 point{0.3, 1.9, -1.4};
    auto view = [&](const CameraModel& c) { return Vec3{Dot(point - c.eye, c.right), Dot(point - c.eye, c.up), Dot(point - c.eye, c.forward)}; };
    const Vec3 g = view(game), m = view(modelled);
    const Vec3 got = Vec3{Dot(map.r[0], g), Dot(map.r[1], g), Dot(map.r[2], g)} + map.t;
    RR_CHECK(Length(got - m) < 1e-9);
}

RR_TEST(CabinFrame_CapturedPaneFrame) {
    const EnginePane p = TouringWindshield();
    RR_CHECK(PlausiblePane(p));
    const Vec3 defaultEye{-0.645, -0.8, -2.7};
    const PaneFrame f = FrameInCabin(p, defaultEye);
    // Raked back 13 deg: its up axis leans to the back of the cabin, its normal looks at the driver.
    RR_CHECK_NEAR(f.x.x, 1.0, 1e-6);
    RR_CHECK_NEAR(f.y.y, 0.9745, 1e-4);
    RR_CHECK_NEAR(f.y.z, 0.2246, 1e-4);
    RR_CHECK_NEAR(f.n.y, -0.2246, 1e-4);
    RR_CHECK_NEAR(f.n.z, 0.9745, 1e-4);
    RR_CHECK_NEAR(f.origin.x, -0.645 + 0.644926, 1e-6);
    RR_CHECK_NEAR(f.origin.z, -2.7 - 0.89846, 1e-6);
    RR_CHECK_NEAR(f.half.x, 1.235155, 1e-6);
}

RR_TEST(CabinFrame_RaindropDrawTellsTheInteriorModel) {
    // One of the game's raindrop draws carries its pane's frame in view space (pane-to-view rows). Through the camera of a mesh
    // of the interior model the engine's pane lands exactly there; through the camera of a mesh of another model (its origin
    // elsewhere) it does not - whatever the telemetry says of the head.
    const EnginePane pane = TouringWindshield();
    const Vec3 origin{-0.645, -0.8, -2.7};
    const CameraModel cam = MakeCamera(origin + Vec3{0.31, -0.12, -0.25}, Euler{0.13, -0.02, 0.004}, 0.93, 0.52); // a head tracker's pose
    float mesh[32];
    MakeDraw(cam, origin, 0.0, 0.0, mesh);
    CabinDraw d;
    RR_CHECK(DecodeCabinDraw(mesh, d));
    // The raindrop draw's rows for that pane and camera: the pane's axes in the columns, its centre in the fourth (z backward).
    const PaneFrame f = FrameInCabin(pane, origin);
    const Vec3 rows[3] = {cam.right, cam.up, -cam.forward};
    float paneRows[12];
    for (int r = 0; r < 3; ++r) {
        paneRows[r * 4 + 0] = static_cast<float>(Dot(rows[r], f.x));
        paneRows[r * 4 + 1] = static_cast<float>(Dot(rows[r], f.y));
        paneRows[r * 4 + 2] = static_cast<float>(Dot(rows[r], f.n));
        paneRows[r * 4 + 3] = static_cast<float>(Dot(rows[r], f.origin - cam.eye));
    }
    const PaneMismatch same = MismatchToDropDraw(d, pane, paneRows);
    RR_CHECK(same.m < 1e-5);
    RR_CHECK(same.deg < 0.01);
    // A mesh of a model whose origin lies 0.4 m from the interior's: the pane lands 0.4 m off.
    float other[32];
    MakeDraw(cam, origin + Vec3{0.4, 0.0, 0.0}, 0.0, 0.0, other);
    CabinDraw od;
    RR_CHECK(DecodeCabinDraw(other, od));
    const PaneMismatch off = MismatchToDropDraw(od, pane, paneRows);
    RR_CHECK_NEAR(off.m, 0.4, 1e-4);
    // Rows that are no frame.
    float none[12] = {};
    RR_CHECK(MismatchToDropDraw(d, pane, none).m > 1e8);
}

RR_TEST(CabinFrame_OpenableWindowTravel) {
    // The Scania Touring's sliding driver window as the engine holds it, closed and lowered 14.6 cm (session gp03): the engine moves
    // the pane with the glass, and keeps where it stands closed.
    const double s = 0.70710678;
    EnginePane p = SidePane({-0.5794, -0.2530, -0.4483}, s, s, {0.23183, 0.264395});
    RR_CHECK(Length(PaneTravel(p)) < 1e-12); // not a window that opens: no travel
    p.openable = true;
    p.closedPos = p.pos;
    RR_CHECK(Length(PaneTravel(p)) < 1e-12);
    p.pos = {-0.5794, -0.3991, -0.4491};
    const Vec3 t = PaneTravel(p);
    RR_CHECK_NEAR(t.y, -0.1461, 1e-4); // down the pane
    RR_CHECK_NEAR(t.x, 0.0008, 2e-4); // (and a millimetre along it: the left wall's pane runs toward the front)
    RR_CHECK_NEAR(t.z, 0.0, 1e-4);
    RR_CHECK(PlausiblePane(p));
    p.pos.y = -4.0; // no window travels four metres
    RR_CHECK(!PlausiblePane(p));
}

RR_TEST(CabinFrame_ImplausiblePanesAreRefused) {
    EnginePane p = TouringWindshield();
    p.qw = 0.5; // not a unit quaternion: other memory
    RR_CHECK(!PlausiblePane(p));
    p = TouringWindshield();
    p.half.x = 40.0;
    RR_CHECK(!PlausiblePane(p));
    p = TouringWindshield();
    p.wiper[0].p1 = {3.0, 0.5}; // a blade three times its length
    RR_CHECK(!PlausiblePane(p));
    p = TouringWindshield();
    p.wiperCount = 9;
    RR_CHECK(!PlausiblePane(p));
    p = TouringWindshield();
    p.pos.y = std::nan("");
    RR_CHECK(!PlausiblePane(p));
}

RR_TEST(CabinFrame_WindshieldAmongThePanes) {
    // The Scania Touring's panes as the engine holds them: the windshield, the driver's two, the door's two, three salon panes
    // a side and the rear window (which faces forward).
    const double s = 0.70710678;
    EnginePane panes[12] = {TouringWindshield(),
                            SidePane({-0.595, -0.086, -0.544}, s, s, {0.375, 0.484}),
                            SidePane({-0.579, -0.253, -0.448}, s, s, {0.232, 0.264}),
                            SidePane({1.882, -0.110, -0.548}, s, -s, {0.320, 0.420}),
                            SidePane({1.870, -1.221, -0.527}, s, -s, {0.320, 0.135}),
                            SidePane({1.883, 0.547, 0.772}, s, -s, {0.800, 0.715}),
                            SidePane({1.872, 0.702, 3.272}, s, -s, {1.700, 0.560}),
                            SidePane({1.872, 0.702, 8.373}, s, -s, {3.400, 0.560}),
                            SidePane({-0.593, 0.559, 0.772}, s, s, {0.800, 0.715}),
                            SidePane({-0.593, 0.559, 3.272}, s, s, {1.700, 0.560}),
                            SidePane({-0.593, 0.559, 8.373}, s, s, {3.400, 0.560}),
                            SidePane({0.645, 0.817, 12.067}, 0.0, 1.0, {0.900, 0.407})};
    for (const EnginePane& p : panes) RR_CHECK(PlausiblePane(p));
    int w[2] = {-1, -1};
    RR_CHECK_EQ(WindshieldPanes(panes, 12, w), 1);
    RR_CHECK_EQ(w[0], 0);
    // The left wall's panes face the cabin's inside (+x), the right wall's -x, the rear window forward.
    RR_CHECK(FrameInCabin(panes[1], Vec3{}).n.x > 0.99);
    RR_CHECK(FrameInCabin(panes[3], Vec3{}).n.x < -0.99);
    RR_CHECK(FrameInCabin(panes[11], Vec3{}).n.z < -0.99);
    // Without declared wipers the largest pane ahead is the windshield.
    panes[0].wiperCount = 0;
    RR_CHECK_EQ(WindshieldPanes(panes, 12, w), 1);
    RR_CHECK_EQ(w[0], 0);
    // A windshield in two halves, each with one wiper: the left half first.
    EnginePane halves[2] = {TouringWindshield(), TouringWindshield()};
    halves[0].pos.x = 0.45, halves[0].half.x = 0.4, halves[0].wiperCount = 1;
    halves[1].pos.x = -0.45, halves[1].half.x = 0.4, halves[1].wiperCount = 1;
    RR_CHECK_EQ(WindshieldPanes(halves, 2, w), 2);
    RR_CHECK_EQ(w[0], 1);
    RR_CHECK_EQ(w[1], 0);
}

// The Scania S's two blades as the engine held them at three Presents in a row (session gp04, frames 14002-14004) and the
// lanes the raindrop draws of the frames after them carried (frames 14003-14005): the lane is the blade read at the Present
// before the draw, led 15 mm the way the blade travels.
namespace {
EngineWiper Blade(double x0, double y0, double x1, double y1) {
    EngineWiper w;
    w.p0 = {x0, y0};
    w.p1 = {x1, y1};
    w.valid = true;
    w.length = 0.7;
    return w;
}
} // namespace

RR_TEST(CabinFrame_LaneOfTheEnginesBlade) {
    const EngineWiper e2 = Blade(-0.04722, -0.25334, 0.22653, 0.39088), e3 = Blade(-0.04188, -0.25321, 0.24503, 0.38526),
                      e4 = Blade(-0.03666, -0.25319, 0.26297, 0.37941);
    Vec2 start, dir;
    RR_CHECK(LaneOfBlade(e3, e2, start, dir));
    // (the draw of frame 14004: start (-0.02726, -0.25657), top (0.25965, 0.38190) - the trace's five digits)
    RR_CHECK_NEAR(start.x, -0.02726, 3e-5);
    RR_CHECK_NEAR(start.y, -0.25657, 3e-5);
    RR_CHECK_NEAR(start.x + dir.x, 0.25965, 3e-5);
    RR_CHECK_NEAR(start.y + dir.y, 0.38190, 3e-5);
    RR_CHECK(LaneOfBlade(e4, e3, start, dir));
    // (frame 14005: start (-0.02211, -0.25685), top (0.27752, 0.37575))
    RR_CHECK_NEAR(start.x, -0.02211, 3e-5);
    RR_CHECK_NEAR(start.y, -0.25685, 3e-5);
    RR_CHECK_NEAR(start.x + dir.x, 0.27752, 3e-5);
    RR_CHECK_NEAR(start.y + dir.y, 0.37575, 3e-5);
    // The lead is kLaneLead along the travel, whatever the blade's step.
    RR_CHECK_NEAR(Length(start - e4.p0), kLaneLead, 1e-9);
    // A blade that stands gives no lane, as the game leaves it out.
    RR_CHECK(!LaneOfBlade(e4, e4, start, dir));
}

RR_TEST(CabinFrame_TheLaneCarriesThePanesOwnLead) {
    // The lead is the pane's glass config's drops_moving_offset (read from the engine: EnginePane::dropsMovingOffset): ATS's 10 mm put
    // its lanes exactly 5.000 mm off the 15 mm the plugin assumed (sessions a334-a356).
    const EngineWiper e3 = Blade(-0.04188, -0.25321, 0.24503, 0.38526), e4 = Blade(-0.03666, -0.25319, 0.26297, 0.37941);
    Vec2 start15, dir15, start10, dir10;
    RR_CHECK(LaneOfBlade(e4, e3, start15, dir15));
    RR_CHECK(LaneOfBlade(e4, e3, start10, dir10, 0.010));
    RR_CHECK_NEAR(Length(start10 - e4.p0), 0.010, 1e-9);
    RR_CHECK_NEAR(Length(start15 - start10), 0.005, 1e-9);
    RR_CHECK_NEAR(dir10.x, dir15.x, 1e-12);
    RR_CHECK_NEAR(dir10.y, dir15.y, 1e-12);
    EnginePane p;
    RR_CHECK_NEAR(LaneLeadOf(p), kLaneLead, 1e-12); // (not read)
    p.dropsMovingOffset = 0.010;
    RR_CHECK_NEAR(LaneLeadOf(p), 0.010, 1e-12);
    p.dropsMovingOffset = 0.0; // (a config that clears no lead: none, as the game would)
    RR_CHECK_NEAR(LaneLeadOf(p), 0.0, 1e-12);
}

RR_TEST(CabinFrame_SoundWiper) {
    const Vec2 half{1.35, 0.6};
    RR_CHECK(SoundWiper(Blade(-0.04722, -0.25334, 0.22653, 0.39088), half));
    // Never set: a vehicle whose wipers have not moved since it was loaded.
    RR_CHECK(!SoundWiper(Blade(0.0, 0.0, 0.0, 0.0), half));
    // A blade seen a little shorter (leaning off the pane's plane) is one; half its length is not.
    RR_CHECK(SoundWiper(Blade(0.0, 0.0, 0.0, 0.66), half));
    RR_CHECK(!SoundWiper(Blade(0.0, 0.0, 0.0, 0.35), half));
    // Longer than the blade, off the pane by metres, or no number.
    RR_CHECK(!SoundWiper(Blade(0.0, 0.0, 0.0, 0.80), half));
    RR_CHECK(!SoundWiper(Blade(3.0, 0.0, 3.0, 0.7), half));
    RR_CHECK(!SoundWiper(Blade(0.0, std::nan(""), 0.0, 0.7), half));
    EngineWiper odd = Blade(0.0, 0.0, 0.0, 0.7);
    odd.length = 30.0;
    RR_CHECK(!SoundWiper(odd, half));
}

RR_TEST(CabinFrame_ModelOriginOnlyWithTheVehicleStanding) {
    // The user's Scania Touring, 2026-11-16: driving, the game's camera stood 4 to 15 mm off the model for half a second at a
    // time (the seat, a brake, a bend) and each such stretch was taken for the model's origin - the water of every pane moved.
    ModelOriginFit fit;
    Vec3 shift;
    double spread = 0.0;
    const Vec3 none{};
    const Vec3 sway{0.0, -0.0104, 0.0003}; // (the log's "(-0.2, -10.4, +0.3) mm", steady within 0.7 mm)
    double t = 0.0;
    bool taken = false;
    for (int i = 0; i < 2000; ++i, t += 0.0125) taken = taken || fit.Add(sway, 22.0, t, none, shift, spread);
    RR_CHECK(!taken);
    RR_CHECK_EQ(fit.Samples(), 0);
    // Standing, the same difference is the model's: taken, but not in the first two seconds after the stop (the cabin rocks).
    int at = -1;
    for (int i = 0; i < 400 && at < 0; ++i, t += 0.0125)
        if (fit.Add(sway, 0.01, t, none, shift, spread)) at = i;
    RR_CHECK(at >= static_cast<int>(ModelOriginFit::kRestFor / 0.0125) + ModelOriginFit::kSamples - 2);
    RR_CHECK_NEAR(shift.y, -0.0104, 1e-9);
    RR_CHECK(spread < 1e-9);
    // In use, the same reading changes nothing more.
    taken = false;
    for (int i = 0; i < 400; ++i, t += 0.0125) taken = taken || fit.Add(sway, 0.0, t, shift, shift, spread);
    RR_CHECK(!taken);
    // Moving off forgets the stop's views: a few of them and the next stop's first do not make a set.
    fit.Reset();
    t += 10.0;
    for (int i = 0; i < 200; ++i, t += 0.0125) fit.Add(sway, 0.0, t, none, shift, spread); // (2.5 s: 40 views in, the set done)
    for (int i = 0; i < 30; ++i, t += 0.0125) fit.Add(none, 0.0, t, shift, shift, spread);
    RR_CHECK(fit.Samples() > 0);
    fit.Add(none, 3.0, t, shift, shift, spread);
    RR_CHECK_EQ(fit.Samples(), 0);
}

RR_TEST(CabinFrame_ModelOriginDeadZoneAndSpread) {
    ModelOriginFit fit;
    Vec3 shift{1.0, 1.0, 1.0};
    double spread = 0.0;
    const Vec3 none{};
    // The engine's shake, a millimetre or two (session gp03: medians of -2.1 to +1.5 mm): no difference, nothing taken.
    bool taken = false;
    double t = 0.0;
    for (int i = 0; i < 600; ++i, t += 0.0125)
        taken = taken || fit.Add(Vec3{0.0, (i % 2 ? 0.0021 : -0.0015), 0.0}, 0.0, t, none, shift, spread);
    RR_CHECK(!taken);
    // An origin in use and the camera back on the model: the origin goes back to the default eye.
    const Vec3 inUse{0.0, -0.010, 0.0};
    for (int i = 0; i < 600 && !taken; ++i, t += 0.0125) taken = fit.Add(Vec3{0.0, 0.0005, 0.0}, 0.0, t, inUse, shift, spread);
    RR_CHECK(taken);
    RR_CHECK_NEAR(Length(shift), 0.0, 1e-12);
    // Views that do not agree (the cabin still rocking, 8 mm end to end) are no measure.
    fit.Reset();
    taken = false;
    for (int i = 0; i < 600; ++i, t += 0.0125)
        taken = taken || fit.Add(Vec3{0.0, 0.020 + 0.004 * std::sin(i * 0.37), 0.0}, 0.0, t, none, shift, spread);
    RR_CHECK(!taken);
    // Nothing absurd either (another model's mesh taken for the interior's).
    fit.Reset();
    taken = false;
    for (int i = 0; i < 600; ++i, t += 0.0125) taken = taken || fit.Add(Vec3{0.3, 0.0, 0.0}, 0.0, t, none, shift, spread);
    RR_CHECK(!taken);
}
