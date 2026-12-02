#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

#include "simulation/wiper_tracking.h"
#include "utils/random.h"

using namespace rr;
using namespace rr::sim;

namespace {

constexpr double kGlassW = 2.26, kGlassH = 0.77;

// What the contact map shows of a tandem pair of blades at blade angle `angle`: bands about 2 cm wide along each blade,
// which turns rigidly with its arm about the pivot and lies `offset` beside the arm's line, only where it is on the glass.
std::vector<Vec2> BladePoints(const std::vector<WiperArm>& arms, double angle, Pcg32& rng) {
    std::vector<Vec2> pts;
    for (const auto& a : arms) {
        const Vec2 d{std::cos(angle), std::sin(angle)}, n{-d.y, d.x};
        const double from = std::sqrt(a.inner * a.inner - a.offset * a.offset), to = std::sqrt(a.length * a.length - a.offset * a.offset);
        for (double t = from; t <= to; t += 0.008) {
            const Vec2 p = a.pivot + d * t + n * (a.offset + rng.Uniform(-0.01, 0.01));
            if (std::fabs(p.x) <= 0.5 * kGlassW && p.y >= 0.0 && p.y <= kGlassH) pts.push_back(p);
        }
    }
    return pts;
}

std::vector<WiperArm> TrueArms() {
    std::vector<WiperArm> arms(2);
    arms[0].pivot = {-0.55, -0.06};
    arms[0].offset = 0.08;
    arms[1].pivot = {0.21, -0.05};
    arms[1].offset = -0.05;
    for (auto& a : arms) {
        a.length = 0.72;
        a.inner = 0.16;
        a.parkAngle = 0.20;
        a.sweepAngle = 1.65;
    }
    return arms;
}

// Three arms in tandem, as on DAF XF (measured there: offsets about 0.15 m, blades 0.16..0.68 m).
std::vector<WiperArm> XfArms() {
    std::vector<WiperArm> arms(3);
    const double pivots[3] = {-0.90, -0.29, 0.31};
    for (int k = 0; k < 3; ++k) {
        arms[k].pivot = {pivots[k], -0.07};
        arms[k].offset = 0.15;
        arms[k].inner = 0.18;
        arms[k].length = 0.68;
        arms[k].parkAngle = 0.15;
        arms[k].sweepAngle = 1.35;
    }
    return arms;
}

// What the contact map shows in game, beyond BladePoints: the glass's curvature bends a blade's band (sideways, growing
// with the square of the distance along it), parallax pushes everything away from the eye's foot on the glass, the
// picture cuts what lies beyond its edge, the arm's own contact can continue the band inward, and points come on the
// contact map's texels (256 x 128 over the glass).
struct Scene {
    double glassW = kGlassW, glassH = kGlassH;
    double pictureLeft = -10.0, pictureRight = 10.0, pictureBottom = -10.0, pictureTop = 10.0;
    double bend = 0.0;     // m at 1 m along the blade
    double parallax = 0.0; // relative
    Vec2 eye{-0.55, 0.45};
    double armBand = 0.0;  // m of the arm's contact inward of the blade, on its line
    bool texels = false;
};

std::vector<Vec2> Contact(const std::vector<WiperArm>& arms, const std::vector<double>& angles, const Scene& s, Pcg32& rng) {
    std::vector<Vec2> pts;
    for (size_t k = 0; k < arms.size(); ++k) {
        const WiperArm& a = arms[k];
        const double angle = angles[std::min(k, angles.size() - 1)];
        const Vec2 d{std::cos(angle), std::sin(angle)}, n{-d.y, d.x};
        const double from = std::sqrt(a.inner * a.inner - a.offset * a.offset) - s.armBand, to = std::sqrt(a.length * a.length - a.offset * a.offset);
        for (double t = std::max(from, 0.02); t <= to; t += 0.008) {
            Vec2 p = a.pivot + d * t + n * (a.offset + s.bend * t * t + rng.Uniform(-0.01, 0.01));
            p = s.eye + (p - s.eye) * (1.0 + s.parallax);
            if (std::fabs(p.x) <= 0.5 * s.glassW && p.y >= 0.0 && p.y <= s.glassH && p.x >= s.pictureLeft && p.x <= s.pictureRight &&
                p.y >= s.pictureBottom && p.y <= s.pictureTop)
                pts.push_back(p);
        }
    }
    if (s.texels) {
        std::set<std::pair<int, int>> seen;
        std::vector<Vec2> snapped;
        for (const Vec2& p : pts) {
            const int x = std::clamp(static_cast<int>((p.x / s.glassW + 0.5) * 256.0), 0, 255), y = std::clamp(static_cast<int>(p.y / s.glassH * 128.0), 0, 127);
            if (seen.insert({x, y}).second) snapped.push_back({((x + 0.5) / 256.0 - 0.5) * s.glassW, (y + 0.5) / 128.0 * s.glassH});
        }
        pts = snapped;
    }
    return pts;
}

// The blade angle of a stroke (up and back over one period) at a phase in [0, 1).
double Stroke(const WiperArm& a, double phase) { return a.parkAngle + a.sweepAngle * 0.5 * (1.0 - std::cos(kTwoPi * phase)); }

// How far a fit's pivot lies from the true one along the blade's mean normal: the direction the lines leave weak.
double AlongNormal(const WiperArm& fit, const WiperArm& truth) {
    const double mid = truth.parkAngle + 0.5 * truth.sweepAngle;
    return Dot(fit.pivot - truth.pivot, Vec2{-std::sin(mid), std::cos(mid)});
}

double WrapAngle(double a) { return std::remainder(a, kTwoPi); }

// Per arm id: the reach never shrinks (inner end, tip, both ends of the stroke) - counted over a run.
struct ReachWatch {
    std::vector<WiperCalibrator::Result> last;
    int violations = 0;
    void Check(const std::vector<WiperCalibrator::Result>& now) {
        for (const auto& r : now)
            for (const auto& l : last) {
                if (l.id != r.id) continue;
                const double lo = std::min(r.arm.parkAngle, r.arm.parkAngle + r.arm.sweepAngle), hi = std::max(r.arm.parkAngle, r.arm.parkAngle + r.arm.sweepAngle);
                const double wasLo = std::min(l.arm.parkAngle, l.arm.parkAngle + l.arm.sweepAngle), wasHi = std::max(l.arm.parkAngle, l.arm.parkAngle + l.arm.sweepAngle);
                violations += r.arm.inner > l.arm.inner + 1e-9 || r.arm.length < l.arm.length - 1e-9 || lo > wasLo + 1e-9 || hi < wasHi - 1e-9 ? 1 : 0;
            }
        last = now;
    }
};

} // namespace

RR_TEST(Wiper_FindsBothBladesInOneFrame) {
    Pcg32 rng(7);
    const auto arms = TrueArms();
    const auto lines = FindBladeLines(BladePoints(arms, 1.1, rng));
    RR_CHECK(lines.size() == 2);
    for (const auto& l : lines) {
        // Each band lies along its blade: parallel to the blade angle, its line beside its arm's pivot by the offset.
        double best = 1e9;
        for (const auto& a : arms) {
            const Vec2 n{-l.dir.y, l.dir.x};
            best = std::min(best, std::fabs(std::fabs(Dot(a.pivot - l.point, n)) - std::fabs(a.offset)));
        }
        RR_CHECK(best < 0.02);
        RR_CHECK(std::fabs(std::fabs(l.dir.x * std::cos(1.1) + l.dir.y * std::sin(1.1)) - 1.0) < 1e-3);
        RR_CHECK(l.tMax - l.tMin > 0.4);
    }
}

RR_TEST(Wiper_CalibratesRigidArmsOverASweep) {
    Pcg32 rng(11);
    const auto truth = TrueArms();
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH)); // the typical layout: only orders the arms and orients the bands
    RR_CHECK(!cal.Ready());
    // One stroke up and back, sampled every 4th frame at 60 fps (about 15 samples per second).
    for (int k = 0; k <= 60; ++k) {
        const double phase = k / 60.0;
        const double angle = truth[0].parkAngle + truth[0].sweepAngle * 0.5 * (1.0 - std::cos(kTwoPi * phase));
        cal.AddFrame(BladePoints(truth, angle, rng));
    }
    RR_CHECK(cal.Ready());
    const auto arms = cal.Arms();
    RR_CHECK(arms.size() == 2);
    for (size_t i = 0; i < arms.size() && i < truth.size(); ++i) {
        RR_CHECK_NEAR(arms[i].pivot.x, truth[i].pivot.x, 0.03);
        RR_CHECK_NEAR(arms[i].pivot.y, truth[i].pivot.y, 0.03);
        RR_CHECK_NEAR(arms[i].offset, truth[i].offset, 0.015);
        RR_CHECK_NEAR(arms[i].length, truth[i].length, 0.05);
        // The blade angle is the blade's direction: the stroke ends where the real one does (near park the blade may lie
        // below the glass's lower edge, so the measured stroke can start a little later).
        RR_CHECK(arms[i].parkAngle >= truth[i].parkAngle - 2.0 * kPi / 180.0);
        RR_CHECK(arms[i].parkAngle <= truth[i].parkAngle + 10.0 * kPi / 180.0);
        RR_CHECK_NEAR(arms[i].parkAngle + arms[i].sweepAngle, truth[i].parkAngle + truth[i].sweepAngle, 4.0 * kPi / 180.0);
    }
}

RR_TEST(Wiper_FindsAThirdArmCutByThePicture) {
    // Three arms in tandem; the third one's blade runs off the right edge of the picture for most of its stroke, so only
    // part of it is ever seen (its lines still give its pivot and offset). An arm raised off the glass shows as a second
    // band beside its blade.
    Pcg32 rng(5);
    std::vector<WiperArm> truth(3);
    const double pivots[3] = {-0.90, -0.29, 0.31};
    for (int k = 0; k < 3; ++k) {
        truth[k].pivot = {pivots[k], -0.07};
        truth[k].offset = 0.15;
        truth[k].inner = 0.18;
        truth[k].length = 0.68;
        truth[k].parkAngle = 0.15;
        truth[k].sweepAngle = 1.35;
    }
    const double pictureEdge = 0.55; // glass x beyond which nothing is seen
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    for (int k = 0; k <= 90; ++k) {
        const double angle = truth[0].parkAngle + truth[0].sweepAngle * 0.5 * (1.0 - std::cos(kTwoPi * k / 45.0));
        std::vector<Vec2> pts;
        for (const Vec2& p : BladePoints(truth, angle, rng))
            if (p.x < pictureEdge) pts.push_back(p);
        // The second arm's own band, 9 cm beside its blade and a third of its length.
        const Vec2 d{std::cos(angle), std::sin(angle)}, n{-d.y, d.x};
        for (double t = 0.2; t < 0.42; t += 0.008) pts.push_back(truth[1].pivot + d * t + n * 0.06);
        cal.AddFrame(pts);
    }
    RR_CHECK(cal.Ready());
    const auto arms = cal.Arms();
    RR_CHECK(arms.size() == 3);
    for (size_t i = 0; i < arms.size() && i < truth.size(); ++i) {
        RR_CHECK_NEAR(arms[i].pivot.x, truth[i].pivot.x, 0.04);
        RR_CHECK_NEAR(arms[i].pivot.y, truth[i].pivot.y, 0.04);
        RR_CHECK_NEAR(arms[i].offset, truth[i].offset, 0.02);
        RR_CHECK_NEAR(arms[i].length, truth[i].length, 0.05); // the cut one takes the reach of the others
    }
}

RR_TEST(Wiper_IgnoresStillAndShortContact) {
    // Blobs (a mirror's bracket, a sticker's edge) and a handful of points are no blades.
    Pcg32 rng(3);
    std::vector<Vec2> pts;
    for (int i = 0; i < 80; ++i) pts.push_back({0.3 + rng.Uniform(-0.03, 0.03), 0.5 + rng.Uniform(-0.03, 0.03)});
    RR_CHECK(FindBladeLines(pts).empty());
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    for (int k = 0; k < 30; ++k) cal.AddFrame(pts);
    RR_CHECK(!cal.Ready());
}

RR_TEST(Wiper_BiasedBandsKeepThePivotAlongTheNormal) {
    // In game the bands are bent by the glass's curvature, pushed out by parallax, cut by the glass's lower edge, merged
    // with the arm's own contact now and then, and come on texels: millimetres that the lines alone turn into centimetres
    // along the blade's mean normal. The tips keep the pivot there within 2 cm.
    Pcg32 rng(21);
    const auto truth = XfArms();
    Scene s;
    s.bend = 0.008;
    s.parallax = 0.005;
    s.texels = true;
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    cal.SetGlass(kGlassW, kGlassH);
    size_t most = 0;
    int drops = 0;
    for (int k = 0; k < 240; ++k) {
        s.armBand = k % 4 == 0 ? 0.10 : 0.0;
        cal.AddFrame(Contact(truth, {Stroke(truth[0], k / 40.0)}, s, rng));
        drops += cal.Arms().size() < most ? 1 : 0;
        most = std::max(most, cal.Arms().size());
    }
    RR_CHECK(drops == 0);
    const auto arms = cal.Arms();
    RR_CHECK(arms.size() == 3);
    for (size_t i = 0; i < arms.size() && i < truth.size(); ++i) {
        RR_CHECK_RANGE(AlongNormal(arms[i], truth[i]), -0.02, 0.02);
        RR_CHECK_NEAR(arms[i].offset, truth[i].offset, 0.03);
        RR_CHECK_NEAR(arms[i].length, truth[i].length, 0.04);
    }
}

RR_TEST(Wiper_PartialViewsNeverDropTheCount) {
    // Looking towards a side window: two of the three blades in 80% of the frames. Those frames say so (fullView false),
    // and even when the caller cannot tell (all full view) a locked arm stays: the count never drops and every id keeps
    // its blade.
    const auto truth = XfArms();
    for (bool told : {true, false}) {
        Pcg32 rng(31);
        WiperCalibrator cal;
        cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
        cal.SetGlass(kGlassW, kGlassH);
        size_t most = 0;
        int drops = 0, moved = 0;
        std::vector<std::pair<int, Vec2>> first; // id, pivot when first returned
        for (int k = 0; k < 300; ++k) {
            const bool full = k % 5 == 0;
            const std::vector<WiperArm> seen = full ? truth : std::vector<WiperArm>(truth.begin(), truth.begin() + 2);
            cal.AddFrame(Contact(seen, {Stroke(truth[0], k / 37.0)}, Scene{}, rng), full || !told);
            const auto r = cal.Results();
            drops += r.size() < most ? 1 : 0;
            most = std::max(most, r.size());
            for (size_t i = 0; i < r.size(); ++i) {
                const auto it = std::find_if(first.begin(), first.end(), [&](const auto& f) { return f.first == r[i].id; });
                if (it == first.end()) first.push_back({r[i].id, r[i].arm.pivot});
                else moved += Length(r[i].arm.pivot - it->second) > 0.05 ? 1 : 0;
                if (i > 0) moved += r[i].arm.pivot.x <= r[i - 1].arm.pivot.x ? 1 : 0; // the order is the blades' order
            }
        }
        RR_CHECK(drops == 0);
        RR_CHECK(moved == 0);
        const auto arms = cal.Arms();
        RR_CHECK(arms.size() == 3);
        for (size_t i = 0; i < arms.size() && i < truth.size(); ++i) RR_CHECK_NEAR(arms[i].pivot.x, truth[i].pivot.x, 0.04);
    }
}

RR_TEST(Wiper_StoredArmsKeptByAConsistentPartialFit) {
    // Stored arms are wiped with at once and confirmed by the first full-view frames. What follows shows only the lower
    // half of the stroke, the picture cutting the right blade: a partial fit that agrees with them never replaces them.
    Pcg32 rng(41);
    const auto truth = TrueArms();
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    cal.SetGlass(kGlassW, kGlassH);
    cal.SetStored(truth);
    RR_CHECK(cal.Ready());
    RR_CHECK(cal.Arms().size() == 2);
    RR_CHECK(cal.Store() == WiperCalibrator::StoreState::Confirming);
    RR_CHECK(!cal.ChangedSinceApply()); // what the caller applies with them
    Scene s;
    s.pictureRight = 0.45;
    int drops = 0;
    for (int k = 0; k < 240; ++k) {
        const double angle = truth[0].parkAngle + 0.5 * truth[0].sweepAngle * 0.5 * (1.0 - std::cos(kTwoPi * k / 20.0));
        cal.AddFrame(Contact(truth, {angle}, s, rng));
        drops += cal.Arms().size() < 2 ? 1 : 0;
        if (k == 30) RR_CHECK(cal.Store() == WiperCalibrator::StoreState::Confirmed);
    }
    RR_CHECK(drops == 0);
    const auto r = cal.Results();
    RR_CHECK(r.size() == 2);
    for (size_t i = 0; i < r.size() && i < truth.size(); ++i) {
        RR_CHECK(r[i].stored);
        RR_CHECK(r[i].changes == 0);
        RR_CHECK_NEAR(r[i].arm.pivot.x, truth[i].pivot.x, 0.01);
        RR_CHECK_NEAR(r[i].arm.pivot.y, truth[i].pivot.y, 0.01);
        RR_CHECK_NEAR(r[i].arm.offset, truth[i].offset, 0.01);
        RR_CHECK(r[i].arm.length >= truth[i].length - 1e-9); // the reach only grows from the stored one
        RR_CHECK(r[i].arm.inner <= truth[i].inner + 1e-9);
    }
}

RR_TEST(Wiper_StoredArmsThatDoNotMatchAreMeasuredAgain) {
    // Arms stored for another cabin of the same truck id: the blades seen do not lie on their lines. Dropped after the
    // first 20 full-view frames, and the arms measured from scratch.
    Pcg32 rng(43);
    const auto truth = TrueArms();
    auto wrong = truth;
    for (auto& a : wrong) {
        a.pivot.x += 0.25;
        a.offset = 0.0;
    }
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    cal.SetGlass(kGlassW, kGlassH);
    cal.SetStored(wrong);
    for (int k = 0; k < 140; ++k) cal.AddFrame(Contact(truth, {Stroke(truth[0], k / 40.0)}, Scene{}, rng));
    RR_CHECK(cal.Store() == WiperCalibrator::StoreState::Rejected);
    const auto arms = cal.Arms();
    RR_CHECK(arms.size() == 2);
    for (size_t i = 0; i < arms.size() && i < truth.size(); ++i) {
        RR_CHECK_NEAR(arms[i].pivot.x, truth[i].pivot.x, 0.03);
        RR_CHECK_NEAR(arms[i].offset, truth[i].offset, 0.02);
    }
}

RR_TEST(Wiper_ReachOnlyGrows) {
    // What was measured is wiped at least: the inner end only moves in, the tip out, the stroke only widens - whatever
    // the view does (the picture cutting one blade's tip, then the other's, part of the stroke, then all of it).
    Pcg32 rng(51);
    const auto truth = TrueArms();
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    cal.SetGlass(kGlassW, kGlassH);
    ReachWatch watch;
    for (int k = 0; k < 300; ++k) {
        Scene s;
        if (k < 100) s.pictureRight = 0.55;
        else if (k < 180) s.pictureLeft = -0.45;
        const double phase = k / 40.0;
        const double angle = k < 140 ? truth[0].parkAngle + 0.6 * truth[0].sweepAngle * 0.5 * (1.0 - std::cos(kTwoPi * phase)) : Stroke(truth[0], phase);
        cal.AddFrame(Contact(truth, {angle}, s, rng), k >= 180);
        watch.Check(cal.Results());
    }
    RR_CHECK(watch.violations == 0);
    const auto arms = cal.Arms();
    RR_CHECK(arms.size() == 2);
    for (size_t i = 0; i < arms.size() && i < truth.size(); ++i) {
        // A band ends a centimetre or so short of the blade's ends (its points' 2% and 98% quantiles, 8 mm apart).
        RR_CHECK(arms[i].inner <= truth[i].inner + 0.02);
        RR_CHECK(arms[i].length >= truth[i].length - 0.03);
        RR_CHECK(std::min(arms[i].parkAngle, arms[i].parkAngle + arms[i].sweepAngle) <= truth[i].parkAngle + 3.0 * kPi / 180.0);
        RR_CHECK(std::max(arms[i].parkAngle, arms[i].parkAngle + arms[i].sweepAngle) >= truth[i].parkAngle + truth[i].sweepAngle - 3.0 * kPi / 180.0);
    }
}

RR_TEST(Wiper_TransformKeepsTheBands) {
    // The windshield's calibration moves its coordinates: the arms, their bands and what was applied move along. Nothing
    // starts over, and the blades seen in the new coordinates fit at once.
    Pcg32 rng(61);
    const auto truth = TrueArms();
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    cal.SetGlass(kGlassW, kGlassH);
    for (int k = 0; k < 80; ++k) cal.AddFrame(Contact(truth, {Stroke(truth[0], k / 40.0)}, Scene{}, rng));
    cal.MarkApplied();
    const auto before = cal.Results();
    RR_CHECK(before.size() == 2);
    std::vector<int> lines;
    for (size_t i = 0; i < before.size(); ++i) lines.push_back(cal.Lines(i));
    const double turn = 0.8 * kPi / 180.0;
    const double a[4] = {std::cos(turn), -std::sin(turn), std::sin(turn), std::cos(turn)};
    const Vec2 b{0.02, -0.012};
    auto move = [&](Vec2 p) { return Vec2{a[0] * p.x + a[1] * p.y + b.x, a[2] * p.x + a[3] * p.y + b.y}; };
    cal.Transform(a, b);
    const auto after = cal.Results();
    RR_CHECK(after.size() == before.size());
    RR_CHECK(!cal.ChangedSinceApply());
    for (size_t i = 0; i < after.size() && i < before.size(); ++i) {
        RR_CHECK(after[i].id == before[i].id);
        RR_CHECK(cal.Lines(i) == lines[i]);
        RR_CHECK_NEAR(Length(after[i].arm.pivot - move(before[i].arm.pivot)), 0.0, 1e-9);
        RR_CHECK_NEAR(WrapAngle(after[i].arm.parkAngle - before[i].arm.parkAngle - turn), 0.0, 1e-9);
        RR_CHECK_NEAR(after[i].arm.offset, before[i].arm.offset, 1e-12);
    }
    auto moved = truth;
    for (auto& m : moved) {
        m.pivot = move(m.pivot);
        m.parkAngle += turn;
    }
    for (int k = 80; k < 160; ++k) cal.AddFrame(Contact(moved, {Stroke(moved[0], k / 40.0)}, Scene{}, rng));
    const auto r = cal.Results();
    RR_CHECK(r.size() == 2);
    for (size_t i = 0; i < r.size() && i < moved.size() && i < before.size(); ++i) {
        RR_CHECK(r[i].changes == before[i].changes);
        RR_CHECK_NEAR(Length(r[i].arm.pivot - moved[i].pivot), 0.0, 0.02);
    }
}

RR_TEST(Wiper_AlternatingCandidatesGiveAtMostOneChange) {
    // Two geometries of one line family (the pivot slid 12 cm along the blade's mean normal, the offset back by as much),
    // the bands of one, then of the other, every half stroke: the measurement may move once, never back and forth.
    Pcg32 rng(71);
    const WiperArm a = TrueArms()[0];
    WiperArm b = a;
    const double mid = a.parkAngle + 0.5 * a.sweepAngle;
    b.pivot = a.pivot + Vec2{-std::sin(mid), std::cos(mid)} * 0.12;
    b.offset = a.offset - 0.12;
    WiperCalibrator cal;
    cal.SetPrior({a});
    cal.SetGlass(kGlassW, kGlassH);
    double lo = 1e9, hi = -1e9;
    int locked = -1;
    for (int k = 0; k < 320; ++k) {
        const WiperArm& now = (k / 20) % 2 == 0 ? a : b;
        cal.AddFrame(Contact({now}, {Stroke(now, k / 40.0)}, Scene{}, rng));
        const auto r = cal.Results();
        if (r.empty()) continue;
        if (locked < 0) locked = k;
        if (r[0].changes > 0) continue; // after the one change allowed, no range to hold
        lo = std::min(lo, AlongNormal(r[0].arm, a));
        hi = std::max(hi, AlongNormal(r[0].arm, a));
    }
    RR_CHECK(locked >= 0);
    const auto r = cal.Results();
    RR_CHECK(r.size() == 1);
    if (!r.empty()) RR_CHECK(r[0].changes <= 1);
    RR_CHECK(hi - lo < 0.03); // nor across the family by small steps
}

RR_TEST(Wiper_StrokeAcross180Degrees) {
    // A blade parked pointing left (a mirrored layout): its stroke crosses +-180 deg. The angles are unwrapped about the
    // blade's mean direction - no spread of nearly 360 deg, no stroke the wrong way round.
    Pcg32 rng(81);
    WiperArm truth;
    truth.pivot = {0.60, 0.0};
    truth.offset = -0.12;
    truth.inner = 0.16;
    truth.length = 0.66;
    truth.parkAngle = WrapAngle(190.0 * kPi / 180.0);
    truth.sweepAngle = -100.0 * kPi / 180.0;
    WiperArm prior = truth;
    prior.pivot = {0.50, -0.03};
    prior.offset = 0.0;
    WiperCalibrator cal;
    cal.SetPrior({prior});
    cal.SetGlass(kGlassW, kGlassH);
    for (int k = 0; k < 160; ++k) cal.AddFrame(Contact({truth}, {Stroke(truth, k / 40.0)}, Scene{}, rng));
    const auto arms = cal.Arms();
    RR_CHECK(arms.size() == 1);
    if (arms.empty()) return;
    RR_CHECK_NEAR(arms[0].sweepAngle, truth.sweepAngle, 6.0 * kPi / 180.0);
    RR_CHECK_NEAR(WrapAngle(arms[0].parkAngle - truth.parkAngle), 0.0, 6.0 * kPi / 180.0);
    RR_CHECK_NEAR(WrapAngle(arms[0].parkAngle + arms[0].sweepAngle - truth.parkAngle - truth.sweepAngle), 0.0, 4.0 * kPi / 180.0);
    RR_CHECK_NEAR(arms[0].pivot.x, truth.pivot.x, 0.03);
    RR_CHECK_NEAR(arms[0].pivot.y, truth.pivot.y, 0.03);
    RR_CHECK_NEAR(arms[0].offset, truth.offset, 0.02);
}

RR_TEST(Wiper_Daf2021SlideSettlesOnceAndHolds) {
    // DAF 2021: long blades (0.30..1.04 m) on pivots 21 cm below the glass, 24 cm beside their arms; the two blades line
    // up near park. In game the right one's pivot and offset flipped between two points of one line family 22 cm apart,
    // A (+0.04, -0.21; +0.236) and B (-0.19, -0.14; +0.014). Here the driver first looks left with the sun visor down: of
    // the right blade only the top of its stroke shows, without its tip - lines over 26 deg, which leave the slide open
    // (on this scene, seeds 91..95, the calibrator before this one applied the right arm anywhere from 9 cm one way to
    // 20 cm towards B, up to three jumps of over 5 cm). It takes the slide from its tandem partner, and the full view
    // that follows agrees: on A from lock to end, no jump.
    Pcg32 rng(91);
    const double glassW = 2.29, glassH = 0.83;
    std::vector<WiperArm> truth(2);
    truth[0].pivot = {-0.70, -0.22};
    truth[0].offset = 0.25;
    truth[1].pivot = {0.04, -0.21};
    truth[1].offset = 0.236;
    for (auto& a : truth) {
        a.inner = 0.30;
        a.length = 1.04;
        a.parkAngle = -0.12;
        a.sweepAngle = 1.88;
    }
    WiperArm b = truth[1];
    b.pivot = {-0.19, -0.14};
    b.offset = 0.014;
    Scene s;
    s.glassW = glassW;
    s.glassH = glassH;
    s.bend = 0.006;
    s.parallax = 0.004;
    s.texels = true;
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(glassW, glassH));
    cal.SetGlass(glassW, glassH);
    int locked = -1, jumps = 0, nearB = 0;
    double prev = 0.0;
    for (int k = 0; k < 500; ++k) {
        const bool lookingLeft = k < 300;
        s.pictureRight = lookingLeft ? -0.05 : 10.0;
        s.pictureTop = lookingLeft ? 0.70 : 10.0;
        s.armBand = k % 5 == 0 ? 0.12 : 0.0;
        cal.AddFrame(Contact(truth, {Stroke(truth[0], k / 40.0)}, s, rng), !lookingLeft);
        const auto arms = cal.Arms();
        if (arms.size() < 2) continue;
        const double along = AlongNormal(arms[1], truth[1]);
        if (locked >= 0 && std::fabs(along - prev) > 0.02) ++jumps;
        if (locked < 0) locked = k;
        nearB += std::fabs(AlongNormal(arms[1], b)) < 0.08 ? 1 : 0;
        prev = along;
    }
    RR_CHECK(locked >= 0);
    const auto r = cal.Results();
    RR_CHECK(r.size() == 2);
    if (r.size() < 2) return;
    RR_CHECK(jumps <= 1);
    RR_CHECK(r[1].changes <= 1);
    RR_CHECK(nearB == 0);
    RR_CHECK_RANGE(AlongNormal(r[1].arm, truth[1]), -0.03, 0.03);
    RR_CHECK_NEAR(r[1].arm.offset, truth[1].offset, 0.03);
    RR_CHECK_NEAR(r[0].arm.offset, truth[0].offset, 0.03);
}

RR_TEST(Wiper_ConvergedArmsProposeNoChange) {
    // The caller applies whenever the measurement changed. Once every arm converged nothing more is proposed: no apply
    // after convergence, however long the wipers run.
    Pcg32 rng(101);
    const auto truth = TrueArms();
    WiperCalibrator cal;
    cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
    cal.SetGlass(kGlassW, kGlassH);
    int applies = 0, appliesAfterConverged = 0, convergedAt = -1;
    for (int k = 0; k < 320; ++k) {
        cal.AddFrame(Contact(truth, {Stroke(truth[0], k / 40.0)}, Scene{}, rng));
        if (convergedAt < 0 && cal.AllConverged()) convergedAt = k;
        if (cal.ChangedSinceApply()) {
            ++applies;
            appliesAfterConverged += convergedAt >= 0 ? 1 : 0;
            RR_CHECK(!cal.ChangeReason().empty());
            cal.MarkApplied();
        }
    }
    RR_CHECK(convergedAt >= 0);
    RR_CHECK(cal.Converged(0) && cal.Converged(1));
    RR_CHECK(applies >= 1);
    RR_CHECK(appliesAfterConverged == 0);
    RR_CHECK(cal.Provisional().size() == 2);
}

RR_TEST(Wiper_UpdatePriorKeepsTheBands) {
    // The glass resized before the arms are measured: a new starting guess, the bands kept - the arms lock when they
    // would have without it. Before anything is seen the model wipes with the guess (Provisional).
    const auto truth = TrueArms();
    int lockedAt[2] = {-1, -1};
    for (int run = 0; run < 2; ++run) {
        Pcg32 rng(111);
        WiperCalibrator cal;
        cal.SetPrior(DefaultTandemLayout(kGlassW, kGlassH));
        cal.SetGlass(kGlassW, kGlassH);
        RR_CHECK(cal.Provisional().size() == 2);
        for (int k = 0; k < 80 && lockedAt[run] < 0; ++k) {
            if (run == 1 && k == 6) cal.UpdatePrior(DefaultTandemLayout(kGlassW * 1.04, kGlassH * 1.04));
            cal.AddFrame(Contact(truth, {Stroke(truth[0], k / 40.0)}, Scene{}, rng));
            if (cal.Ready()) lockedAt[run] = k;
        }
    }
    RR_CHECK(lockedAt[0] >= 0);
    RR_CHECK(lockedAt[1] >= 0);
    RR_CHECK(std::abs(lockedAt[1] - lockedAt[0]) <= 2);
}
