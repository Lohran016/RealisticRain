#include "test_framework.h"

#include <cmath>
#include <cstdio>

#include "simulation/game_blades.h"
#include "utils/random.h"

using namespace rr;
using namespace rr::sim;

namespace {

constexpr double kDeg = kPi / 180.0;

// A blade as the game moves it on the DAF XF E6 (fitted to its own constants, game log 2026-10-29): the middle runs on a
// circle of 0.46 m round the pivot, the 0.54 m blade lies 18.5 to 21.6 deg behind the arm through its middle (it turns a
// little on the arm over the stroke), parked lying to the right.
GameBlade DafBlade(Vec2 pivot, double armDeg) {
    const double phi = armDeg * kDeg;
    const double lag = (21.6 - 3.1 * (armDeg - 20.0) / 84.0) * kDeg;
    const Vec2 mid = pivot + Vec2{std::cos(phi), std::sin(phi)} * 0.46;
    const Vec2 dir = Vec2{std::cos(phi - lag), std::sin(phi - lag)} * 0.54;
    return {mid - dir * 0.5, dir};
}

// Distance from `p` to the line of an arm's blade at `angle` (the simulation's model: beside the arm's line by its offset).
double OffBladeLine(const WiperArm& arm, double angle, Vec2 p) {
    const Vec2 u{std::cos(angle), std::sin(angle)}, n{-u.y, u.x};
    return std::fabs(Dot(p - arm.pivot, n) - arm.offset);
}

void FeedStroke(GameBladeFit& fit, int lane, Vec2 pivot, double fromDeg, double toDeg) {
    for (double a = fromDeg; a <= toDeg + 1e-9; a += 1.0) fit.Add(lane, DafBlade(pivot, a));
}

} // namespace

RR_TEST(GameBlades_ThreeDafArmsFromTheirStrokes) {
    const Vec2 pivots[3] = {{-1.090, -0.492}, {-0.463, -0.500}, {0.151, -0.505}};
    GameBladeFit fit;
    for (int k = 0; k < 3; ++k) FeedStroke(fit, k, pivots[k], 20.0, 104.0);
    RR_CHECK(fit.Lanes() == 3);
    PaneToGlass identity;
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(fit.Fit(identity, arms, &report));
    RR_CHECK(arms.size() == 3);
    for (int k = 0; k < 3 && k < static_cast<int>(arms.size()); ++k) {
        RR_CHECK_NEAR(arms[k].pivot.x, pivots[k].x, 1e-6);
        RR_CHECK_NEAR(arms[k].pivot.y, pivots[k].y, 1e-6);
        RR_CHECK(arms[k].offset > 0.14 && arms[k].offset < 0.18);
        RR_CHECK(arms[k].inner > 0.15 && arms[k].inner < arms[k].length && arms[k].length < 0.78);
        // Each frame's angle from the blade's middle puts the model's line through it, and within a centimetre of the
        // game's blade ends.
        for (double a : {20.0, 45.0, 70.0, 104.0}) {
            const GameBlade g = DafBlade(pivots[k], a);
            const Vec2 mid = g.start + g.dir * 0.5;
            const double angle = ArmAngleThrough(mid, arms[k].pivot, arms[k].offset);
            RR_CHECK(OffBladeLine(arms[k], angle, mid) < 1e-6);
            RR_CHECK(OffBladeLine(arms[k], angle, g.start) < 0.01);
            RR_CHECK(OffBladeLine(arms[k], angle, g.start + g.dir) < 0.01);
        }
        // Parked at the bottom (the lower end of the stroke), sweeping up counter-clockwise.
        RR_CHECK(arms[k].sweepAngle > 80.0 * kDeg && arms[k].sweepAngle < 88.0 * kDeg);
        const GameBlade parked = DafBlade(pivots[k], 20.0);
        RR_CHECK_NEAR(arms[k].parkAngle, ArmAngleThrough(parked.start + parked.dir * 0.5, arms[k].pivot, arms[k].offset), 1e-6);
    }
}

RR_TEST(GameBlades_FirstArmsFromTheFirstDegrees) {
    // A vehicle with no stored arms: the blades leave park and nothing wipes until arms are fitted. The whole-stroke fit wants
    // 30 degrees of every lane; the early one gives the same pivots from the first 12, a frame's turn of 2 degrees at a time.
    const Vec2 pivots[3] = {{-1.090, -0.492}, {-0.463, -0.500}, {0.151, -0.505}};
    GameBladeFit fit;
    std::vector<WiperArm> arms;
    std::string report;
    for (int k = 0; k < 3; ++k)
        for (double a = 20.0; a <= 28.0 + 1e-9; a += 2.0) fit.Add(k, DafBlade(pivots[k], a));
    RR_CHECK(!fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(!fit.FitEarly(PaneToGlass{}, arms, &report)); // 5 samples, 8 degrees: not yet
    for (int k = 0; k < 3; ++k)
        for (double a = 30.0; a <= 34.0 + 1e-9; a += 2.0) fit.Add(k, DafBlade(pivots[k], a));
    RR_CHECK(!fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(fit.FitEarly(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.size() == 3);
    for (int k = 0; k < 3 && k < static_cast<int>(arms.size()); ++k) {
        RR_CHECK(Length(arms[k].pivot - pivots[k]) < 1e-5);
        // Parked where the blades stood, the stroke as far as they have got; and over the rest of the stroke the wall these arms
        // put through the blade's middle keeps near its ends: within a centimetre up to 70 degrees, 1.5 cm at the far end (this
        // blade turns 3 degrees on its arm over the stroke, and the first degrees do not show that - the arms of the whole stroke
        // that follow at the far end do).
        const GameBlade parked = DafBlade(pivots[k], 20.0);
        RR_CHECK_NEAR(arms[k].parkAngle, ArmAngleThrough(parked.start + parked.dir * 0.5, arms[k].pivot, arms[k].offset), 1e-6);
        RR_CHECK(arms[k].sweepAngle > 12.0 * kDeg && arms[k].sweepAngle < 16.0 * kDeg);
        for (double a : {40.0, 70.0, 104.0}) {
            const GameBlade g = DafBlade(pivots[k], a);
            const double angle = ArmAngleThrough(g.start + g.dir * 0.5, arms[k].pivot, arms[k].offset);
            const double limit = a > 100.0 ? 0.015 : 0.01;
            RR_CHECK(OffBladeLine(arms[k], angle, g.start) < limit);
            RR_CHECK(OffBladeLine(arms[k], angle, g.start + g.dir) < limit);
        }
    }
}

RR_TEST(GameBlades_EarlyArmsLeaveOutTheTruckBefore) {
    // A blade of the truck before, read in the second after a switch, then this truck's blades from park: so short an arc bends
    // to a circle through any far sample, so only the lane's last unbroken run counts.
    const Vec2 pivot{-0.463, -0.500};
    GameBladeFit clean, mixed;
    mixed.Add(0, DafBlade({0.30, -0.20}, 75.0));
    for (double a = 20.0; a <= 36.0 + 1e-9; a += 2.0) {
        clean.Add(0, DafBlade(pivot, a));
        mixed.Add(0, DafBlade(pivot, a));
    }
    std::vector<WiperArm> armsClean, armsMixed;
    std::string report;
    RR_CHECK(clean.FitEarly(PaneToGlass{}, armsClean, &report));
    RR_CHECK(mixed.FitEarly(PaneToGlass{}, armsMixed, &report));
    RR_CHECK(armsClean.size() == 1 && armsMixed.size() == 1);
    if (armsClean.empty() || armsMixed.empty()) return;
    RR_CHECK(Length(armsClean[0].pivot - pivot) < 1e-5);
    RR_CHECK(Length(armsMixed[0].pivot - pivot) < 1e-5);
    RR_CHECK_NEAR(armsMixed[0].sweepAngle, armsClean[0].sweepAngle, 1e-9);
}

RR_TEST(GameBlades_MappedOntoTheGlass) {
    // The game's pane sits 0.19 m left of and 0.42 m below our glass origin and leans 0.6 deg more: the pivots and the
    // lines follow the map, also when it mirrors the pane (another truck's pane axis pointing left).
    const Vec2 pivot{-0.463, -0.500};
    GameBladeFit fit;
    FeedStroke(fit, 0, pivot, 20.0, 104.0);
    for (double mirror : {1.0, -1.0}) {
        PaneToGlass map;
        const double c = std::cos(0.6 * kDeg);
        map.m[0] = mirror;
        map.m[1] = 0.0;
        map.m[2] = 0.0;
        map.m[3] = c;
        map.b = {0.19 * mirror, 0.42};
        std::vector<WiperArm> arms;
        RR_CHECK(fit.Fit(map, arms));
        RR_CHECK(arms.size() == 1);
        if (arms.empty()) continue;
        const Vec2 expect = map.Apply(pivot);
        RR_CHECK(Length(arms[0].pivot - expect) < 0.002);
        for (double a : {25.0, 60.0, 100.0}) {
            const GameBlade g = DafBlade(pivot, a);
            const Vec2 mid = map.Apply(g.start + g.dir * 0.5);
            const double angle = ArmAngleThrough(mid, arms[0].pivot, arms[0].offset);
            RR_CHECK(OffBladeLine(arms[0], angle, mid) < 1e-6);
            RR_CHECK(OffBladeLine(arms[0], angle, map.Apply(g.start)) < 0.012);
        }
        RR_CHECK(mirror > 0.0 ? arms[0].offset > 0.0 : arms[0].offset < 0.0);
    }
}

RR_TEST(GameBlades_StrokeAcross180Degrees) {
    // A right-hand-drive truck's mirrored blade: parked pointing left a little below the horizontal, sweeping clockwise
    // up through 180 deg - one short stroke, not a turn the long way round.
    const Vec2 pivot{0.463, -0.500};
    GameBladeFit fit;
    for (double a = -5.0; a <= 80.0 + 1e-9; a += 1.0) {
        const GameBlade g = DafBlade({-pivot.x, pivot.y}, a);
        fit.Add(0, {{-g.start.x, g.start.y}, {-g.dir.x, g.dir.y}}); // mirrored about x = 0
    }
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.size() == 1);
    if (arms.empty()) return;
    RR_CHECK(Length(arms[0].pivot - pivot) < 1e-6);
    RR_CHECK(arms[0].sweepAngle < -80.0 * kDeg && arms[0].sweepAngle > -90.0 * kDeg);
    // Parked where the mirrored blade parks (its arm about 205 deg = -155 deg), the stroke ending past 180 deg at about 120.
    const GameBlade parked = DafBlade({-pivot.x, pivot.y}, -5.0);
    const Vec2 mid{-(parked.start.x + 0.5 * parked.dir.x), parked.start.y + 0.5 * parked.dir.y};
    RR_CHECK_NEAR(arms[0].parkAngle, ArmAngleThrough(mid, arms[0].pivot, arms[0].offset), 1e-6);
    RR_CHECK(arms[0].parkAngle < -0.5 * kPi);
    const double end = std::remainder(arms[0].parkAngle + arms[0].sweepAngle, 2.0 * kPi);
    RR_CHECK(end > 0.5 * kPi && end < kPi);
}

RR_TEST(GameBlades_PlaneMapOfTheGamesPane) {
    GlassPlane glass;
    glass.origin = {0.0, 0.9, -1.2};
    glass.basis = MakeWindshieldBasis(11.1);
    const Vec3 paneX = glass.basis.u, paneY = glass.basis.v;
    const Vec3 origin = glass.origin + glass.basis.u * 0.17 + glass.basis.v * 0.38 + glass.basis.n * 0.02;
    const PaneToGlass map = MapPaneToGlass(origin, paneX, paneY, glass);
    RR_CHECK_NEAR(map.m[0], 1.0, 1e-9);
    RR_CHECK_NEAR(map.m[1], 0.0, 1e-9);
    RR_CHECK_NEAR(map.m[2], 0.0, 1e-9);
    RR_CHECK_NEAR(map.m[3], 1.0, 1e-9);
    RR_CHECK_NEAR(map.b.x, 0.17, 1e-9);
    RR_CHECK_NEAR(map.b.y, 0.38, 1e-9);
}

RR_TEST(GameBlades_WaitsForEnoughStroke) {
    GameBladeFit fit;
    FeedStroke(fit, 0, {-1.09, -0.49}, 20.0, 40.0); // 20 deg seen
    FeedStroke(fit, 1, {-0.46, -0.50}, 20.0, 104.0);
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(!fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.empty());
    FeedStroke(fit, 0, {-1.09, -0.49}, 41.0, 60.0);
    RR_CHECK(fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.size() == 2);
}

RR_TEST(GameBlades_SkipsRepeatsAndParkedLanes) {
    GameBladeFit fit;
    const GameBlade g = DafBlade({-1.09, -0.49}, 30.0);
    fit.Add(0, g);
    fit.Add(0, g); // a frame with the blade where it was: nothing new
    fit.Add(0, GameBlade{{-1.0, -0.3}, {0.0, 0.0}}); // a parked lane reads as zeros
    fit.Add(4, g);
    RR_CHECK(fit.Samples(0) == 1);
    RR_CHECK(fit.Lanes() == 1);
}

RR_TEST(GameBlades_RejectsASlidingBlade) {
    // A blade that slides across the glass without turning, along a slight bow (no pivot within reach to find).
    GameBladeFit fit;
    for (int i = 0; i < 60; ++i) {
        const double x = -1.0 + 0.02 * i;
        fit.Add(0, GameBlade{{x, -0.3 + 0.01 * x * x}, {0.05, 0.53}});
    }
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(!fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.empty());
    RR_CHECK(report.find("not a turning blade") != std::string::npos);
}

RR_TEST(GameBlades_AnotherTrucksBladeLeftOut) {
    // The second after a truck switch: the game still drew the truck before, and its blade went into this truck's lane 0
    // (2026-11-04: the FH16 2012's right blade, pivot +0.15 m, in the FH16's lane 0, pivot -0.79 m - the lane's middle 7.8 mm
    // rms off its circle and refused). A few such samples are left out and the lane keeps its own pivot.
    const Vec2 own{-0.794, -0.100}, other{0.146, -0.110};
    GameBladeFit fit;
    for (double a = 20.0; a <= 26.0 + 1e-9; a += 1.0) fit.Add(0, DafBlade(other, a)); // the truck before, first
    FeedStroke(fit, 0, own, 20.0, 104.0);
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(report.find("samples off its circle left out") != std::string::npos);
    RR_CHECK(arms.size() == 1);
    if (arms.size() == 1) {
        RR_CHECK_NEAR(arms[0].pivot.x, own.x, 1e-6);
        RR_CHECK_NEAR(arms[0].pivot.y, own.y, 1e-6);
    }
}

RR_TEST(GameBlades_LinkageBladeTurnsAboutAPointOfItsOwn) {
    // A blade on a linkage (the Volvo FH16's driver's blade, 2026-11-04): its 0.9 m line turns 50 deg about a point below
    // the glass, 0.12 m beside it, while sliding along itself by up to 12 cm - its middle runs on no circle round any pivot,
    // and an arm through the centre of the middle's best circle had the blade's ends well off. The arm is taken round the
    // point the line turns about: the model's line meets the game's blade at its ends too.
    const Vec2 q{-0.60, -0.90};
    constexpr double kOffset = 0.12;
    auto blade = [&](double deg) {
        const double psi = deg * kDeg;
        const Vec2 u{std::cos(psi), std::sin(psi)}, n{-u.y, u.x};
        const double s = 0.95 + 0.12 * std::sin(2.0 * (psi - 60.0 * kDeg));
        const Vec2 mid = q + n * kOffset + u * s;
        return GameBlade{mid - u * 0.45, u * 0.9};
    };
    GameBladeFit fit;
    for (double a = 60.0; a <= 110.0 + 1e-9; a += 1.0) fit.Add(0, blade(a));
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(fit.Fit(PaneToGlass{}, arms, &report));
    RR_CHECK(arms.size() == 1);
    RR_CHECK(report.find("the point the blade turns about") != std::string::npos);
    if (arms.size() == 1) {
        RR_CHECK_NEAR(arms[0].pivot.x, q.x, 1e-3);
        RR_CHECK_NEAR(arms[0].pivot.y, q.y, 1e-3);
        RR_CHECK_NEAR(std::fabs(arms[0].offset), kOffset, 1e-3);
        for (double a : {60.0, 75.0, 90.0, 110.0}) {
            const GameBlade g = blade(a);
            const Vec2 mid = g.start + g.dir * 0.5;
            const double angle = ArmAngleThrough(mid, arms[0].pivot, arms[0].offset);
            RR_CHECK(OffBladeLine(arms[0], angle, g.start) < 0.002);
            RR_CHECK(OffBladeLine(arms[0], angle, g.start + g.dir) < 0.002);
        }
        // The arm reaches the blade's ends over the whole stroke: from its nearest inner end (slid 0.95 m along the line, 0.45
        // back) to its farthest outer one (1.07 m, 0.45 on), 0.12 m beside the point.
        RR_CHECK_NEAR(arms[0].inner, std::hypot(kOffset, 0.95 - 0.45), 0.005);
        RR_CHECK_NEAR(arms[0].length, std::hypot(kOffset, 1.07 + 0.45), 0.005);
        // Such an arm stays its blade's arm over the whole stroke: the blade's ends slide 12 cm along its line, within the
        // radii the fit kept (found by review, 2026-11-14: judged against one radius each, the arm was dropped at every stroke).
        for (double a = 60.0; a <= 110.0 + 1e-9; a += 2.5) {
            const GameBlade g = blade(a);
            bool laid = false;
            double offset = 0.0, inner = 0.0, tip = 0.0;
            RR_CHECK(BladeOffArm({g.start, g.start + g.dir}, arms[0], &laid, &offset, &inner, &tip) < 0.005);
            RR_CHECK(laid);
            RR_CHECK(inner >= arms[0].inner - 0.005 && tip <= arms[0].length + 0.005);
        }
    }
}

namespace {

// One frame's turn of a blade sweeping 100 deg in a raised-cosine stroke of `strokeFrames` frames, frame k of it.
double StrokeTurn(int k, int strokeFrames) {
    const double sweep = 100.0 * kDeg;
    auto at = [&](int f) { return 0.5 * sweep * (1.0 - std::cos(kPi * f / strokeFrames)); };
    return ((k / strokeFrames) % 2 == 0 ? 1.0 : -1.0) * (at(k % strokeFrames + 1) - at(k % strokeFrames));
}

constexpr double kStroke = 100.0 * kDeg;

} // namespace

RR_TEST(DrawnBlade_OffsetAlongTheStroke) {
    // As measured on the DAF XF: the blade drawn 1.25 deg behind the game's on every arm, sd 1.3 deg frame to frame.
    Pcg32 rng(7);
    DrawnBladeOffset off;
    RR_CHECK(!off.Known());
    RR_CHECK_EQ(off.Target(), 0.0);
    for (int k = 0; k < 160 * 10; ++k) // ten wipe cycles of fast strokes on two arms (the ring keeps the last five of each)
        for (int arm = 0; arm < 2; ++arm) off.Add(arm, kStroke, StrokeTurn(k, 80), -1.25 * kDeg + 1.3 * kDeg * rng.Normal());
    RR_CHECK(off.Known());
    RR_CHECK_NEAR(off.Target(), -1.25 * kDeg, 0.15 * kDeg);
    // Reached at a slow rate: 0.02 rad/s.
    RR_CHECK_NEAR(off.Step(0.5), -0.01, 1e-12);
    for (int k = 0; k < 100; ++k) off.Step(0.1);
    RR_CHECK_NEAR(off.Applied(), off.Target(), 1e-12);
}

RR_TEST(DrawnBlade_OffsetsFixedInSpaceCancel) {
    // An offset fixed in space (the blade's body seen with parallax, the arm beside it) is ahead on one stroke and behind on
    // the other: over whole cycles it leaves no offset along the stroke.
    DrawnBladeOffset off;
    for (int k = 0; k < 160 * 4; ++k) {
        const double turn = StrokeTurn(k, 80);
        off.Add(0, kStroke, turn, (turn > 0.0 ? 1.0 : -1.0) * 1.5 * kDeg);
    }
    RR_CHECK(off.Known());
    RR_CHECK_NEAR(off.Target(), 0.0, 0.05 * kDeg);
}

RR_TEST(DrawnBlade_StraysBoundedAndPoorArmsLeftOut) {
    Pcg32 rng(3);
    DrawnBladeOffset off;
    for (int k = 0; k < 160 * 10; ++k) {
        const double turn = StrokeTurn(k, 80);
        double seen = -1.0 * kDeg + 0.8 * kDeg * rng.Normal();
        if (k % 10 == 0) seen = 5.0 * kDeg;  // a neighbour's blade within kAccept: once the offset is known, counted at the clamp
        if (k % 17 == 0) seen = 20.0 * kDeg; // beyond kAccept: dropped
        off.Add(0, kStroke, turn, seen);
        off.Add(1, kStroke, turn, 3.0 * kDeg + 7.4 * kDeg * rng.Normal()); // seen behind a pillar: its cycles do not count
    }
    RR_CHECK(off.Known());
    // The strays pull by at most a tenth of the clamp: -1.0 * 0.9 + 0.1 * (estimate + 2 deg) settles at about -0.78 deg.
    RR_CHECK_NEAR(off.Target(), -0.78 * kDeg, 0.15 * kDeg);
    // A frame without a turn adds nothing.
    const double before = off.Target();
    for (int k = 0; k < 1000; ++k) off.Add(0, kStroke, 0.0, -3.0 * kDeg);
    RR_CHECK_EQ(off.Target(), before);
    // Never more than kMaxOffset.
    DrawnBladeOffset far;
    for (int k = 0; k < 160 * 4; ++k) far.Add(0, kStroke, StrokeTurn(k, 80), -0.11);
    RR_CHECK_NEAR(far.Target(), -DrawnBladeOffset::kMaxOffset, 1e-12);
}

RR_TEST(DrawnBladeMap_OffsetOverTheStrokeAndLag) {
    // As the Volvo FH16's left blade read (sessions wb01-wb02): the blade drawn some 6.9 deg past the game's by park, crossing it two
    // thirds of the way out and 1.6 deg short at the far end, and 1.45 deg behind along the stroke; frame-to-frame noise 1 deg, and
    // now and then the neighbour's blade.
    Pcg32 rng(11);
    DrawnBladeMap map;
    const double lo = -1.0 * kDeg, hi = 95.0 * kDeg;
    map.SetStroke(0, lo, hi);
    auto space = [&](double angle) { return (6.9 - 8.5 * (angle - lo) / (hi - lo)) * kDeg; };
    const double along = -1.45 * kDeg;
    float table[DrawnBladeMap::kBins];
    double lag = 0.0;
    RR_CHECK(!map.Table(0, table, lag));
    for (int cycle = 0; cycle < 6; ++cycle)
        for (int dir = 0; dir < 2; ++dir)
            for (int k = 0; k <= 120; ++k) {
                const double angle = dir == 0 ? lo + (hi - lo) * k / 120.0 : hi - (hi - lo) * k / 120.0;
                const double turn = dir == 0 ? 0.01 : -0.01;
                const double drawnMinusGame = space(angle) + (dir == 0 ? along : -along) + 1.0 * kDeg * rng.Normal();
                double seenAhead = dir == 0 ? drawnMinusGame : -drawnMinusGame;
                if (k % 13 == 0 && cycle > 1) seenAhead = 9.0 * kDeg; // the neighbour's blade: off the bin's median, left out
                map.Add(0, angle, turn, seenAhead);
            }
    RR_CHECK(map.Table(0, table, lag));
    RR_CHECK_EQ(map.KnownBins(0), DrawnBladeMap::kBins);
    for (int k = 0; k < DrawnBladeMap::kBins; ++k) RR_CHECK_NEAR(table[k], space(lo + (hi - lo) * (k + 0.5) / DrawnBladeMap::kBins), 0.6 * kDeg);
    RR_CHECK_NEAR(lag, along, 0.4 * kDeg);
    // A frame without a turn, or a reading past kAccept, adds nothing; another stroke starts the arm over.
    map.Add(0, 50.0 * kDeg, 0.0, 3.0 * kDeg);
    map.Add(0, 50.0 * kDeg, 0.01, 30.0 * kDeg);
    RR_CHECK_EQ(map.KnownBins(0), DrawnBladeMap::kBins);
    map.SetStroke(0, lo + 5.0 * kDeg, hi);
    RR_CHECK_EQ(map.KnownBins(0), 0);
}

RR_TEST(DrawnBladeMap_RightOnTheFirstStrokesWayUp) {
    // A vehicle never seen: the first stroke going up, read only over its first half (three readings a bin), the FH16's left blade.
    // The far end - by the pillar, where the ridge is left - comes from the line through the first half and the prior lag.
    Pcg32 rng(5);
    DrawnBladeMap map;
    const double lo = -1.0 * kDeg, hi = 95.0 * kDeg;
    map.SetStroke(0, lo, hi);
    auto space = [&](double angle) { return (4.5 - 7.5 * (angle - lo) / (hi - lo)) * kDeg; };
    float table[DrawnBladeMap::kBins];
    double lag = 0.0;
    for (int k = 0; k <= 24; ++k) {
        const double angle = lo + 0.5 * (hi - lo) * (k + 0.5) / 25.0;
        map.Add(0, angle, 0.012, space(angle) + DrawnBladeMap::kPriorLag + 0.3 * kDeg * rng.Normal());
    }
    RR_CHECK(map.Table(0, table, lag));
    RR_CHECK_EQ(map.KnownBins(0), 0); // none read both ways: nothing kept yet
    RR_CHECK_NEAR(lag, DrawnBladeMap::kPriorLag, 1e-12);
    for (int k = 0; k < DrawnBladeMap::kBins; ++k) RR_CHECK_NEAR(table[k], space(lo + (hi - lo) * (k + 0.5) / DrawnBladeMap::kBins), 0.5 * kDeg);
}

RR_TEST(DrawnBladeMap_NoLagWhereThePictureBladeIsFed) {
    // The engine's blades with the water on the flat of the pane: the wall already follows the blade the picture shows, and what the
    // tracker reads is the far blade's parallax alone - fixed in space, no lag. Read one way only (the first stroke up), the table
    // taken with no prior lag is that offset; with the lanes' prior it would stand 1.5 deg off.
    Pcg32 rng(11);
    DrawnBladeMap map;
    const double lo = 2.0 * kDeg, hi = 82.0 * kDeg;
    map.SetStroke(1, lo, hi);
    auto space = [&](double angle) { return (-0.6 - 1.6 * (angle - lo) / (hi - lo)) * kDeg; };
    float table[DrawnBladeMap::kBins];
    double lag = 1.0;
    for (int k = 0; k <= 47; ++k) {
        const double angle = lo + (hi - lo) * (k + 0.5) / 48.0;
        map.Add(1, angle, 0.015, space(angle) + 0.15 * kDeg * rng.Normal());
    }
    RR_CHECK(map.Table(1, table, lag, 0.0));
    RR_CHECK_NEAR(lag, 0.0, 1e-12);
    for (int k = 0; k < DrawnBladeMap::kBins; ++k) RR_CHECK_NEAR(table[k], space(lo + (hi - lo) * (k + 0.5) / DrawnBladeMap::kBins), 0.3 * kDeg);
    RR_CHECK(map.Table(1, table, lag)); // (the lanes' prior: the same readings, 1.5 deg off)
    RR_CHECK_NEAR(table[8] - space(lo + (hi - lo) * 8.5 / DrawnBladeMap::kBins), -DrawnBladeMap::kPriorLag, 0.3 * kDeg);
    // Both ways read: the mean of the two is the offset, whatever lag is left in them.
    for (int n = 0; n < 2; ++n)
        for (int k = 0; k <= 47; ++k) {
            const double angle = lo + (hi - lo) * (k + 0.5) / 48.0;
            // (0.4 deg of lag left, behind along the motion either way: up it reads drawn minus game, down game minus drawn)
            map.Add(1, angle, -0.015, -space(angle) - 0.4 * kDeg + 0.15 * kDeg * rng.Normal());
            map.Add(1, angle, 0.015, space(angle) - 0.4 * kDeg + 0.15 * kDeg * rng.Normal());
        }
    RR_CHECK(map.Table(1, table, lag, 0.0));
    for (int k = 0; k < DrawnBladeMap::kBins; ++k) RR_CHECK_NEAR(table[k], space(lo + (hi - lo) * (k + 0.5) / DrawnBladeMap::kBins), 0.3 * kDeg);
}

namespace {
WiperArm PlainArm(Vec2 pivot, double offset, double inner, double tip) {
    WiperArm arm;
    arm.pivot = pivot;
    arm.offset = offset;
    arm.inner = inner;
    arm.length = tip;
    return arm;
}
} // namespace

RR_TEST(SeenOnNeighbourBlade_CoachBladesSideBySideAtPark) {
    // The arms fitted to the game's blades in session e381 (2026-11-15), readings out of its dumps. Wipers that turn against each
    // other: near park each blade lies within the other arm's reach, and one arm's tracker read the other's blade.
    const WiperArm touringL = PlainArm({-0.967, -0.070}, 0.199, 0.333, 1.290), touringR = PlainArm({1.008, -0.071}, -0.128, 0.316, 1.298);
    const WiperArm volvoL = PlainArm({-0.906, -0.075}, 0.201, 0.320, 1.270), volvoR = PlainArm({0.999, -0.084}, -0.123, 0.294, 1.279);
    const WiperArm manL = PlainArm({-0.954, -0.196}, 0.176, 0.345, 1.309), manR = PlainArm({0.883, -0.193}, -0.280, 0.386, 1.298);
    // Scania Touring, the driver's blade at 5.2 deg "seen" 5.2 deg behind while the other stood at 177.5: the other blade.
    RR_CHECK(SeenOnNeighbourBlade(touringL, (5.2 - 5.2) * kDeg, touringR, 177.5 * kDeg));
    RR_CHECK(SeenOnNeighbourBlade(touringL, (9.5 - 8.5) * kDeg, touringR, 174.5 * kDeg));
    // ... and its passenger blade at park, read 5.9 deg off with the driver's at 0.9 deg.
    RR_CHECK(SeenOnNeighbourBlade(touringR, (-179.7 - 5.9) * kDeg, touringL, 0.9 * kDeg));
    // Volvo 9700: 10.8 deg behind at 9.1 deg; MAN Lion's: 5.3 deg ahead at 4.7 deg (the far end of the other blade).
    RR_CHECK(SeenOnNeighbourBlade(volvoL, (9.1 - 10.8) * kDeg, volvoR, 176.7 * kDeg));
    RR_CHECK(SeenOnNeighbourBlade(manL, (4.7 + 5.3) * kDeg, manR, 172.3 * kDeg));
    // The MAN's passenger blade read 3 deg off at its park end is NOT the driver's blade (that one lies 10 deg and more away as
    // this arm reads it): the arm's own, the glass far off its pane down there.
    RR_CHECK(!SeenOnNeighbourBlade(manR, (177.5 - 3.0) * kDeg, manL, 1.4 * kDeg));
    // Mid stroke the blades are far apart: a reading at the arm's own blade is its own.
    RR_CHECK(!SeenOnNeighbourBlade(touringL, 46.0 * kDeg, touringR, 135.0 * kDeg));
    RR_CHECK(!SeenOnNeighbourBlade(volvoR, 120.0 * kDeg, volvoL, 60.0 * kDeg));
    // A pantograph either side is not judged (its blade keeps one direction: another geometry).
    WiperArm panto = touringR;
    panto.pantoRadius = 0.6;
    RR_CHECK(!SeenOnNeighbourBlade(touringL, 0.0, panto, 177.5 * kDeg));
    RR_CHECK(!SeenOnNeighbourBlade(panto, 0.0, touringL, 0.9 * kDeg));
}

RR_TEST(SeenOnNeighbourBlade_NeverOnATrucksTandemBlades) {
    // Blades that turn the same way (the Scania S and the Actros of session e381): through the whole stroke, with the blade read
    // anywhere from 3 deg behind to 5 deg ahead of the game's (the far blade's parallax reaches 4.4 deg there), no reading lies on
    // the other blade - the table of the blade drawn keeps every reading of a truck.
    const WiperArm scaniaP = PlainArm({-0.038, 0.088}, 0.109, 0.258, 0.941), scaniaD = PlainArm({-0.956, 0.092}, 0.138, 0.287, 0.945);
    const WiperArm actrosP = PlainArm({-0.004, 0.005}, 0.206, 0.341, 0.993), actrosD = PlainArm({-0.942, 0.012}, 0.208, 0.336, 0.986);
    int other = 0;
    for (int deg = 0; deg <= 110; deg += 2)
        for (double off : {-3.0, -1.0, 0.0, 1.0, 3.0, 5.0}) {
            other += SeenOnNeighbourBlade(scaniaP, (deg + off) * kDeg, scaniaD, deg * kDeg) ? 1 : 0;
            other += SeenOnNeighbourBlade(scaniaD, (deg + off) * kDeg, scaniaP, deg * kDeg) ? 1 : 0;
            other += SeenOnNeighbourBlade(actrosP, (deg + off) * kDeg, actrosD, deg * kDeg) ? 1 : 0;
            other += SeenOnNeighbourBlade(actrosD, (deg + off) * kDeg, actrosP, deg * kDeg) ? 1 : 0;
        }
    RR_CHECK_EQ(other, 0);
}

RR_TEST(DrawnBladeMap_ExpectedFromTheBinsRead) {
    // What the arm's own blade reads like about an angle, from the readings kept: for telling a neighbour's blade (a jump from the
    // bins beside it) from the arm's own far off the game's (the Kenworth W900's passenger blade, session a383: -1.1, -2.1, -2.9,
    // -3.6 deg from bin to bin toward park).
    DrawnBladeMap map;
    const double lo = 0.0, hi = 1.6; // 0.1 rad a bin
    map.SetStroke(0, lo, hi);
    double e = 9.0;
    RR_CHECK(!map.Expected(0, 0.55, 0.01, e)); // nothing read
    auto feed = [&](DrawnBladeMap& m, int bin, double up) {
        for (int n = 0; n < DrawnBladeMap::kMinSamples; ++n) m.Add(0, lo + (bin + 0.5) * 0.1, 0.01, up);
    };
    feed(map, 10, -0.2 * kDeg);
    feed(map, 11, -1.1 * kDeg);
    feed(map, 12, -2.0 * kDeg);
    // The bin's own median once it is known.
    RR_CHECK(map.Expected(0, 1.15, 0.01, e));
    RR_CHECK_NEAR(e, -1.1 * kDeg, 1e-9);
    // The other way nothing is read: each way is told apart (they differ by the lag).
    RR_CHECK(!map.Expected(0, 1.15, -0.01, e));
    // One and two bins past the last one read: the line through the two nearest (-0.9 deg a bin).
    RR_CHECK(map.Expected(0, 1.35, 0.01, e));
    RR_CHECK_NEAR(e, -2.9 * kDeg, 1e-9);
    RR_CHECK(map.Expected(0, 1.45, 0.01, e));
    RR_CHECK_NEAR(e, -3.8 * kDeg, 1e-9);
    // Three bins past: nothing known that near.
    RR_CHECK(!map.Expected(0, 1.55, 0.01, e));
    // Before the bins read, the same from the other side.
    RR_CHECK(map.Expected(0, 0.95, 0.01, e));
    RR_CHECK_NEAR(e, 0.7 * kDeg, 1e-9);
    // A steeper run is carried on by kExpectSlope a bin at most (a neighbour's cluster must not be reached step by step).
    DrawnBladeMap steep;
    steep.SetStroke(0, lo, hi);
    feed(steep, 5, 0.0);
    feed(steep, 6, -5.0 * kDeg);
    RR_CHECK(steep.Expected(0, 0.45, 0.01, e));
    RR_CHECK_NEAR(e, DrawnBladeMap::kExpectSlope, 1e-9);
    // One bin known alone: its own value, up to kExpectReach bins away.
    DrawnBladeMap one;
    one.SetStroke(0, lo, hi);
    feed(one, 3, 1.0 * kDeg);
    RR_CHECK(one.Expected(0, 0.55, 0.01, e));
    RR_CHECK_NEAR(e, 1.0 * kDeg, 1e-9);
    RR_CHECK(!one.Expected(0, 0.65, 0.01, e));
}

RR_TEST(DrawnBladeMap_UnknownBinsFilledAndClamped) {
    // Only the middle of the stroke seen (the rest hidden): a gap between bins read takes the line between them, the bins beyond the
    // line fitted through them; never past kMaxSpatial.
    DrawnBladeMap map;
    map.SetStroke(1, 0.0, 1.6);
    auto feed = [&](double angle, double drawnMinusGame) {
        for (int n = 0; n < DrawnBladeMap::kMinSamples; ++n) {
            map.Add(1, angle, 0.01, drawnMinusGame);
            map.Add(1, angle, -0.01, -drawnMinusGame);
        }
    };
    feed(0.65, 0.02);  // bin 6
    feed(0.95, 0.05);  // bin 9
    feed(1.15, 0.07);  // bin 11
    float table[DrawnBladeMap::kBins];
    double lag = 1.0;
    RR_CHECK(map.Table(1, table, lag));
    RR_CHECK_EQ(map.KnownBins(1), 3);
    RR_CHECK_NEAR(table[6], 0.02, 1e-6);
    RR_CHECK_NEAR(table[7], 0.03, 1e-6);
    RR_CHECK_NEAR(table[8], 0.04, 1e-6);
    RR_CHECK_NEAR(table[10], 0.06, 1e-6);
    RR_CHECK_NEAR(table[0], -0.04, 1e-6);  // the line carried on
    RR_CHECK_NEAR(table[15], 0.11, 1e-6);
    RR_CHECK_NEAR(lag, 0.0, 1e-9);           // three bins read both ways: their lag, not the prior
    RR_CHECK(!map.Table(0, table, lag));     // an arm never fed
    RR_CHECK_NEAR(lag, DrawnBladeMap::kPriorLag, 1e-12);
    // Past kMaxSpatial: clamped.
    DrawnBladeMap far;
    float big[DrawnBladeMap::kBins];
    for (float& v : big) v = 0.3f;
    far.Seed(0, 0.0, 1.6, 0.0, big);
    RR_CHECK(far.Table(0, table, lag));
    RR_CHECK_NEAR(table[3], DrawnBladeMap::kMaxSpatial, 1e-6);
    // A table kept for the vehicle comes back as it was.
    DrawnBladeMap kept;
    kept.Seed(2, -0.02, 1.66, -0.025, table);
    float back[DrawnBladeMap::kBins];
    double lagBack = 0.0;
    RR_CHECK(kept.Table(2, back, lagBack));
    RR_CHECK_EQ(kept.KnownBins(2), DrawnBladeMap::kBins);
    for (int k = 0; k < DrawnBladeMap::kBins; ++k) RR_CHECK_NEAR(back[k], table[k], 1e-6);
    RR_CHECK_NEAR(lagBack, -0.025, 1e-9);
    RR_CHECK_NEAR(kept.Lo(2), -0.02, 1e-12);
}

// A windshield in two halves: the Peterbilt 389's panes as the game placed them (the plugin's log of 2026-11-10: centres, sizes,
// normals and the eye), against panes that are no half of a windshield.
RR_TEST(GameBlades_WindshieldInTwoHalves) {
    const Vec3 eye{-0.405, -0.700, 0.567};
    const Vec2 half{0.425, 0.275};
    RR_CHECK(WindshieldHalfSide(half, {-0.387, -0.803, -0.443}, {0.232, -0.296, 0.926}, eye) == 0);
    RR_CHECK(WindshieldHalfSide(half, {0.384, -0.803, -0.444}, {-0.234, -0.298, 0.926}, eye) == 1);
    // Its passenger door's window (0.74 x 0.48 m, facing across the cab), a windshield in one piece (2.0 m wide) and the 389's
    // small door pane (0.25 x 0.5 m).
    RR_CHECK(WindshieldHalfSide({0.37, 0.24}, {0.841, -0.844, 0.159}, {-0.990, 0.0, 0.142}, eye) == -1);
    RR_CHECK(WindshieldHalfSide({1.0, 0.38}, {0.0, -0.8, -0.5}, {0.0, -0.3, 0.95}, eye) == -1);
    RR_CHECK(WindshieldHalfSide({0.125, 0.25}, {-0.9, -0.9, 0.1}, {0.99, 0.0, 0.1}, eye) == -1);
    // A pane of a half's size behind the driver (a sleeper's back window), and one in the cab's middle.
    RR_CHECK(WindshieldHalfSide(half, {0.4, -0.8, 1.6}, {0.0, 0.0, -1.0}, eye) == -1);
    RR_CHECK(WindshieldHalfSide(half, {0.02, -0.8, -0.45}, {0.0, -0.3, 0.95}, eye) == -1);
}

// Each half's one blade becomes an arm of its own on our glass: the right half's blade goes into the fit as a lane of the left
// half's pane (BladeInPane) and comes out where its own pane's map puts it.
RR_TEST(GameBlades_TwoHalvesGiveTwoArms) {
    GlassPlane glass;
    glass.origin = {0.0, -1.05, -0.45};
    glass.basis = MakeWindshieldBasis(17.9);
    // The 389's halves in cabin space (the same log), turned 13.5 deg each way from our one plane.
    const Vec3 lo{-0.387, -0.803, -0.443}, lx = Normalize(Vec3{0.969, -0.009, -0.246}, Vec3{1.0, 0.0, 0.0}),
               ly = Normalize(Vec3{0.081, 0.955, 0.285}, Vec3{0.0, 1.0, 0.0});
    const Vec3 ro{0.384, -0.803, -0.444}, rx = Normalize(Vec3{0.969, 0.008, 0.247}, Vec3{1.0, 0.0, 0.0}),
               ry = Normalize(Vec3{-0.081, 0.955, 0.287}, Vec3{0.0, 1.0, 0.0});
    const PaneToGlass mapL = MapPaneToGlass(lo, lx, ly, glass), mapR = MapPaneToGlass(ro, rx, ry, glass);
    // A 0.4 m blade whose middle runs 0.30 m from its pivot, lying 12 deg behind the arm through its middle.
    auto blade = [](Vec2 pivot, double armDeg) {
        const double phi = armDeg * kDeg, lag = 12.0 * kDeg;
        const Vec2 mid = pivot + Vec2{std::cos(phi), std::sin(phi)} * 0.30;
        const Vec2 dir = Vec2{std::cos(phi - lag), std::sin(phi - lag)} * 0.40;
        return GameBlade{mid - dir * 0.5, dir};
    };
    const Vec2 pivotL{0.33, -0.22}, pivotR{-0.33, -0.22}; // pane metres: by the middle post, at the bottom of each half
    GameBladeFit fit;
    for (double a = 95.0; a <= 175.0 + 1e-9; a += 1.0) fit.Add(0, blade(pivotL, a));
    for (double a = 5.0; a <= 85.0 + 1e-9; a += 1.0) {
        const GameBlade b = blade(pivotR, a);
        const GameBlade inLeft = BladeInPane(b, mapR, mapL);
        RR_CHECK(Length(mapL.Apply(inLeft.start) - mapR.Apply(b.start)) < 1e-9);
        RR_CHECK(Length(mapL.Apply(inLeft.start + inLeft.dir) - mapR.Apply(b.start + b.dir)) < 1e-9);
        fit.Add(1, inLeft);
    }
    RR_CHECK(fit.Lanes() == 2);
    std::vector<WiperArm> arms;
    std::string report;
    RR_CHECK(fit.Fit(mapL, arms, &report));
    RR_CHECK(arms.size() == 2);
    if (arms.size() != 2) {
        std::printf("    %s\n", report.c_str());
        return;
    }
    RR_CHECK(Length(arms[0].pivot - mapL.Apply(pivotL)) < 0.01);
    RR_CHECK(Length(arms[1].pivot - mapR.Apply(pivotR)) < 0.01);
    RR_CHECK(arms[0].pivot.x < 0.0 && arms[1].pivot.x > 0.0); // each on its own side of the glass
    for (double a : {10.0, 45.0, 80.0}) {
        const GameBlade g = blade(pivotR, a);
        const Vec2 mid = mapR.Apply(g.start + g.dir * 0.5);
        const double angle = ArmAngleThrough(mid, arms[1].pivot, arms[1].offset);
        RR_CHECK(OffBladeLine(arms[1], angle, mid) < 1e-6);
        RR_CHECK(OffBladeLine(arms[1], angle, mapR.Apply(g.start)) < 0.015);
        RR_CHECK(OffBladeLine(arms[1], angle, mapR.Apply(g.start + g.dir)) < 0.015);
    }
    std::printf("    two halves: left arm pivot (%+.3f, %+.3f) m, right (%+.3f, %+.3f) m on the glass; %s\n", arms[0].pivot.x, arms[0].pivot.y, arms[1].pivot.x,
                arms[1].pivot.y, report.c_str());
}

// A car's windshield (American Truck Simulator, the Ford Bronco: the plugin's log of 2026-11-10) is narrower than a truck's and
// still the windshield; its rear window and its door windows are not, nor is a half of the Peterbilt 389's.
RR_TEST(GameBlades_CarWindshield) {
    const Vec3 eye{-0.402, -1.430, 2.112};
    // front: 1.436 x 0.560 m, leaning 37 deg
    RR_CHECK(NarrowWindshield({0.718, 0.280}, {0.0, -1.499, 1.292}, {0.0, -0.602, 0.798}, eye));
    RR_CHECK(WindshieldHalfSide({0.718, 0.280}, {0.0, -1.499, 1.292}, {0.0, -0.602, 0.798}, eye) == -1);
    // the Mustang's, leaning far back (its normal mostly up)
    RR_CHECK(NarrowWindshield({0.696, 0.271}, {0.0, -1.45, 1.30}, {0.0, -0.87, 0.49}, eye));
    // rear_m, the rear window (1.502 x 0.476 m) behind the driver; a door window; the roof
    RR_CHECK(!NarrowWindshield({0.751, 0.238}, {0.0, -1.45, 3.60}, {0.0, -0.30, -0.95}, eye));
    RR_CHECK(!NarrowWindshield({0.425, 0.237}, {-0.750, -1.488, 1.688}, {0.985, -0.174, 0.016}, eye));
    RR_CHECK(!NarrowWindshield({0.6, 0.5}, {0.0, -1.0, 2.0}, {0.0, -0.99, 0.10}, eye));
    // a truck's windshield in one piece is told by its width alone, and a half of the 389's is no car windshield
    RR_CHECK(!NarrowWindshield({1.0, 0.38}, {0.0, -0.8, -0.5}, {0.0, -0.3, 0.95}, {-0.4, -0.7, 0.57}));
    RR_CHECK(!NarrowWindshield({0.425, 0.275}, {-0.387, -0.803, -0.443}, {0.232, -0.296, 0.926}, {-0.405, -0.700, 0.567}));
}

// A stroke of more than half a turn (the Ford Bronco's rear blade: 187 deg between two ends that lie level, the blade 0.074 to
// 0.303 m from its pivot) fitted from blades in any order: as they come in time, and sorted by their angle, as the vehicle's
// store keeps them - the first then lies at an end of the stroke, and the stroke came out as 359.5 deg (session 146q).
RR_TEST(GameBlades_AStrokePastHalfATurnInAnyOrder) {
    const Vec2 pivot{0.088, 0.092};
    auto blade = [&pivot](double deg) {
        const Vec2 u{std::cos(deg * kDeg), std::sin(deg * kDeg)};
        return GameBlade{pivot + u * 0.074, u * 0.229};
    };
    std::vector<double> inTime, sorted;
    for (double a = 60.0; a <= 183.4; a += 2.0) inTime.push_back(a); // from the middle of the stroke up to its park end,
    for (double a = 183.4; a >= -3.6; a -= 2.0) inTime.push_back(a); // back through the whole of it,
    for (double a = -3.6; a <= 60.0; a += 2.0) inTime.push_back(a);  // and up again
    for (double a = -3.6; a <= 183.4 + 1e-9; a += 187.0 / 47.0) sorted.push_back(a);
    for (const auto* order : {&inTime, &sorted}) {
        GameBladeFit fit;
        for (double a : *order) fit.Add(0, blade(a));
        PaneToGlass identity;
        std::vector<WiperArm> arms;
        std::string report;
        RR_CHECK(fit.Fit(identity, arms, &report));
        RR_CHECK(arms.size() == 1);
        if (arms.size() != 1) continue;
        std::printf("    %s: stroke %.1f deg, park %.1f deg, blade %.3f..%.3f m, pivot (%.3f, %.3f)\n", order == &inTime ? "in time" : "by angle",
                    std::fabs(arms[0].sweepAngle) / kDeg, arms[0].parkAngle / kDeg, arms[0].inner, arms[0].length, arms[0].pivot.x, arms[0].pivot.y);
        RR_CHECK_NEAR(std::fabs(arms[0].sweepAngle) / kDeg, 187.0, 2.5);
        RR_CHECK_NEAR(arms[0].pivot.x, pivot.x, 1e-3);
        RR_CHECK_NEAR(arms[0].pivot.y, pivot.y, 1e-3);
        RR_CHECK_NEAR(arms[0].inner, 0.074, 2e-3);
        RR_CHECK_NEAR(arms[0].length, 0.303, 2e-3);
        // Its two ends: pointing left and pointing right, a few degrees below level.
        const double a0 = arms[0].parkAngle / kDeg, a1 = (arms[0].parkAngle + arms[0].sweepAngle) / kDeg;
        auto near = [](double x, double y) { return std::fabs(std::remainder(x - y, 360.0)) < 3.0; };
        RR_CHECK((near(a0, 183.4) && near(a1, -3.6)) || (near(a0, -3.6) && near(a1, 183.4)));
    }
}

// The rear window among a car's panes (the Bronco's has a wiper of its own): behind the driver, in the vehicle's middle, facing along it.
RR_TEST(GameBlades_RearWindowPane) {
    const Vec3 eye{-0.402, -1.430, 2.112};
    // the Bronco's rear_m (1.502 x 0.476 m), nearly upright; the Crown Victoria's, as session 146d placed it (leaning far forward)
    RR_CHECK(RearWindowPane({0.751, 0.238}, {0.0, -1.45, 3.60}, {0.0, -0.30, -0.95}, eye));
    RR_CHECK(RearWindowPane({0.763, 0.2945}, {0.000, -1.790, 3.402}, {0.000, -0.744, -0.669}, {-0.197, -1.766, 1.960}));
    // not: the windshield, a door window, the Bronco's quarter windows (rear_r, right), a roof pane over the back seats
    RR_CHECK(!RearWindowPane({0.718, 0.280}, {0.0, -1.499, 1.292}, {0.0, -0.602, 0.798}, eye));
    RR_CHECK(!RearWindowPane({0.425, 0.237}, {-0.750, -1.488, 1.688}, {0.985, -0.174, 0.016}, eye));
    RR_CHECK(!RearWindowPane({0.366, 0.222}, {0.696, -1.405, 3.492}, {-0.982, -0.190, -0.003}, eye));
    RR_CHECK(!RearWindowPane({0.4045, 0.254}, {0.736, -1.453, 2.596}, {-0.982, -0.190, -0.003}, eye));
    RR_CHECK(!RearWindowPane({0.6, 0.5}, {0.0, -1.0, 3.0}, {0.0, -0.99, 0.10}, eye));
}

RR_TEST(GamePane_TurnedByTheCameraIsTold) {
    // A player's log (2026-11-12, Scania S right-hand drive): the windshield pane as stored, and as placed from views whose
    // camera's heading was 20 deg off the game's - turned about the vertical through the driver's eye.
    const Vec3 kx{1.0, -0.000086, 0.0}, ky{0.000086, 0.996043, 0.088872};
    const double a = 20.0 * kDeg;
    auto yaw = [a](const Vec3& v) { return Vec3{v.x * std::cos(a) + v.z * std::sin(a), v.y, -v.x * std::sin(a) + v.z * std::cos(a)}; };
    RR_CHECK_NEAR(PaneTurnDeg(yaw(kx), yaw(ky), kx, ky), 20.0, 0.05);
    RR_CHECK_NEAR(AcrossYawDeg(yaw(kx)), 20.0, 0.05);
    RR_CHECK(PaneTurnDeg(kx, ky, kx, ky) < 1e-3);
    // A view of the right camera: a few tenths of a degree (measured at rest: 0.03 mean, 1.3 at most).
    const double b = 0.3 * kDeg;
    const Vec3 kx2{kx.x * std::cos(b) - kx.y * std::sin(b), kx.x * std::sin(b) + kx.y * std::cos(b), 0.0};
    RR_CHECK(PaneTurnDeg(kx2, ky, kx, ky) < kPaneTurnMax);
    // Stored windshields in one piece face straight back (DAF XF, Volvo FH16, DAF 2021 and ATS trucks: within 0.6 deg); the
    // Peterbilt 389's left half is turned 14 deg, and is no windshield in one piece (half width 0.425 m).
    RR_CHECK(AcrossYawDeg(Vec3{0.999978, 0.003433, -0.005668}) < kWholeWindshieldYawMax);
    RR_CHECK(AcrossYawDeg(Vec3{0.999957, 0.001835, -0.009120}) < kWholeWindshieldYawMax);
    RR_CHECK(AcrossYawDeg(Vec3{-1.0, 0.0, 0.004}) < kWholeWindshieldYawMax); // a pane whose axis points left
    RR_CHECK(AcrossYawDeg(Vec3{0.969268, -0.008580, -0.245856}) > 14.0);
    RR_CHECK(0.425 < kWholeWindshieldHalf && 1.35 >= kWholeWindshieldHalf);
}

namespace {

// A plain arm's blade at arm angle `deg`: the line `offset` left of the arm's direction, from radius `inner` to `tip` of the pivot.
BladePose ArmBlade(Vec2 pivot, double offset, double inner, double tip, double deg) {
    const double a = deg * kDeg;
    const Vec2 u{std::cos(a), std::sin(a)}, n{-u.y, u.x};
    auto at = [&](double r) { return pivot + n * offset + u * std::sqrt(r * r - offset * offset); };
    return {at(inner), at(tip)};
}

BladePose AsFloats(const BladePose& p) { // (the engine's numbers: single precision)
    auto f = [](double v) { return static_cast<double>(static_cast<float>(v)); };
    return {{f(p.a.x), f(p.a.y)}, {f(p.b.x), f(p.b.y)}};
}

} // namespace

RR_TEST(GameBlades_ArmFromTwoPosesOfItsBlade) {
    // The Volvo FH16's left arm as fitted from a whole stroke (the user's log, 2026-11-14): pivot (-0.979, +0.027), blade 0.158 m
    // beside the arm, 0.235 to 0.870 m from the pivot, parked 1 deg up.
    const Vec2 pivot{-0.979, 0.027};
    const BladePose parked = AsFloats(ArmBlade(pivot, 0.158, 0.235, 0.870, 1.0));
    // Two degrees into its first stroke the arm is known to a tenth of a millimetre - from single precision numbers.
    const BladePose moved = AsFloats(ArmBlade(pivot, 0.158, 0.235, 0.870, 3.0));
    WiperArm arm;
    RR_CHECK(ArmFromPoses(parked, moved, 1.5 * kDeg, arm));
    RR_CHECK(Length(arm.pivot - pivot) < 1e-4);
    RR_CHECK_NEAR(arm.offset, 0.158, 1e-4);
    RR_CHECK_NEAR(arm.inner, 0.235, 1e-4);
    RR_CHECK_NEAR(arm.length, 0.870, 1e-4);
    RR_CHECK_NEAR(arm.parkAngle / kDeg, 1.0, 0.01);
    RR_CHECK_NEAR(arm.sweepAngle / kDeg, 2.0, 0.01);
    RR_CHECK(!arm.Pantograph());
    // The ends given the other way round, and a stroke that turns the other way: the same arm, the sweep negative.
    WiperArm back;
    RR_CHECK(ArmFromPoses({moved.b, moved.a}, {parked.b, parked.a}, 1.5 * kDeg, back));
    RR_CHECK(Length(back.pivot - pivot) < 1e-4);
    RR_CHECK_NEAR(back.sweepAngle / kDeg, -2.0, 0.01);
    RR_CHECK_NEAR(back.offset, 0.158, 1e-4);
    // And the blade lies on that arm's line at every angle of the stroke, end to end.
    for (double deg = 1.0; deg <= 93.0; deg += 4.0) {
        const BladePose p = ArmBlade(pivot, 0.158, 0.235, 0.870, deg);
        RR_CHECK(BladeOffArm(p, arm) < 2e-4);
    }
    // Too little of a turn tells no pole; nor does a blade that only slides (a pantograph's keeps its direction).
    RR_CHECK(!ArmFromPoses(parked, AsFloats(ArmBlade(pivot, 0.158, 0.235, 0.870, 1.5)), 1.5 * kDeg, arm));
    const BladePose slid{parked.a + Vec2{0.0, 0.2}, parked.b + Vec2{0.0, 0.2}};
    RR_CHECK(!ArmFromPoses(parked, slid, 1.5 * kDeg, arm));
    // Two blades of different lengths are not two poses of one.
    RR_CHECK(!ArmFromPoses(parked, ArmBlade(pivot, 0.158, 0.235, 0.800, 5.0), 1.5 * kDeg, arm));
}

RR_TEST(GameBlades_StoredArmsOfAnotherCabAreTold) {
    // The Mercedes Actros (the user's drive, 2026-11-14): its arms as fitted in one cab - pivot (-0.887, -0.073), blade 0.130 m
    // beside the arm, 0.166 to 0.887 m - and stored by the driver's eye; loaded in the cab whose eye is 0.294 m higher they came
    // out some 19 cm lower on the glass, and the blade of that cab does not lie on them.
    WiperArm fitted;
    fitted.pivot = {-0.887, -0.073};
    fitted.offset = 0.130;
    fitted.inner = 0.166;
    fitted.length = 0.887;
    const BladePose blade = ArmBlade(fitted.pivot, 0.130, 0.166, 0.887, 0.0);
    double offset = 0.0, inner = 0.0, tip = 0.0;
    bool laid = false;
    RR_CHECK(BladeOffArm(blade, fitted, &laid, &offset, &inner, &tip) < 1e-9);
    RR_CHECK(laid);
    RR_CHECK_NEAR(offset, 0.130, 1e-9);
    RR_CHECK_NEAR(inner, 0.166, 1e-9);
    RR_CHECK_NEAR(tip, 0.887, 1e-9);
    WiperArm stale = fitted;
    stale.pivot = {-0.887, -0.073 - 0.19};
    RR_CHECK(BladeOffArm(blade, stale) > kArmBladeOff);
    // A blade that turns a little on its arm over the stroke (a coach's: 1.5 cm) stays this arm's.
    RR_CHECK(BladeOffArm(ArmBlade(fitted.pivot, 0.145, 0.166, 0.887, 40.0), fitted) < kArmBladeOff);
    // Arms a centimetre off (stored on a windshield pane since placed anew) pass: each frame's own offset and radii lay their
    // line on the blade (the values returned).
    WiperArm near = fitted;
    near.pivot = {-0.887 + 0.008, -0.073 + 0.006};
    RR_CHECK(BladeOffArm(blade, near, &laid, &offset, &inner, &tip) < kArmBladeOff);
    RR_CHECK(laid);
    WiperArm onBlade = near;
    onBlade.offset = offset;
    onBlade.inner = inner;
    onBlade.length = tip;
    RR_CHECK(BladeOffArm(blade, onBlade) < 1e-9);
    // An arm whose pivot's foot lies within the blade (the point a linkage's line turns about may): nothing is laid on it, and
    // it is judged by its line's distance and its far end - its own blade passes, another cab's does not.
    WiperArm across = fitted;
    across.pivot = {-0.887 + 0.40, -0.073 - 0.130};
    across.offset = 0.0;
    across.inner = 0.0;
    across.length = 0.50;
    const BladePose through{{across.pivot.x - 0.20, across.pivot.y}, {across.pivot.x + 0.45, across.pivot.y}};
    RR_CHECK(BladeOffArm(through, across, &laid) < 1e-9);
    RR_CHECK(!laid);
    const BladePose lifted{{through.a.x, through.a.y + 0.19}, {through.b.x, through.b.y + 0.19}};
    RR_CHECK(BladeOffArm(lifted, across, &laid) > kArmBladeOff);
    // A pantograph's arm is not judged here.
    WiperArm panto = stale;
    panto.pantoRadius = 0.5;
    RR_CHECK(BladeOffArm(blade, panto) == 0.0);
}
