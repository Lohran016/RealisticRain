#include "test_framework.h"

#include <cmath>

#include "simulation/drop_camera.h"
#include "simulation/projection_filter.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace rr::sim;

namespace {
// Registers 13 to 16 of the game's raindrop draw as the probe logged them (sessions er01 and ar01, 2026-11-16), as stored.
const float kEts2Coach[16] = {1.071f, 0, 0, 0, 0, 1.904f, 0, 0, 0, 0, 0.006711f, 0.1007f, 0, 0, -1, 0};
const float kAtsT680[16] = {1.112f, 0, 0, 0, 0, 1.977f, 0, 0, 0, 0, 0.006711f, 0.1007f, 0, 0, -1, 0};
constexpr double kDeg = 57.29577951308232;
} // namespace

RR_TEST(DropCamera_TheGamesRaindropDrawCarriesTheCabinsProjection) {
    DropCamera c;
    RR_CHECK(!c.Fresh(0));
    RR_CHECK(c.Feed(100, kEts2Coach, 1920.0 / 1080.0));
    RR_CHECK(c.Fresh(100) && c.Fresh(104));
    const ProjectionInfo& p = c.Info();
    RR_CHECK(p.valid && p.reversedZ && p.columnMajor);
    RR_CHECK(std::fabs(2.0 * std::atan(p.tanHalfFovY) * kDeg - 55.41) < 0.05); // the scan's main FOV for that vehicle
    RR_CHECK(std::fabs(p.tanHalfFovX / p.tanHalfFovY - 1920.0 / 1080.0) < 0.002);
    RR_CHECK(std::fabs(p.nearPlane - 0.1) < 0.002);
    RR_CHECK(std::fabs(p.farPlane - 15.0) < 0.2);
    RR_CHECK(c.Feed(200, kAtsT680, 1920.0 / 1080.0));
    RR_CHECK(std::fabs(2.0 * std::atan(c.Info().tanHalfFovY) * kDeg - 53.67) < 0.05);
    // The world projection built from it: the field of view kept, the world's near given, an infinite far.
    const ProjectionInfo w = DropCamera::World(c.Info(), 0.2);
    RR_CHECK(w.valid && w.reversedZ && w.nearPlane == 0.2 && w.farPlane == 0.0 && w.tanHalfFovY == c.Info().tanHalfFovY);
}

RR_TEST(DropCamera_RejectsAnotherAspectGarbageAndOldSamples) {
    DropCamera c;
    // Another aspect than the picture's (a view of a multi-view picture, a letterboxed one): not kept.
    RR_CHECK(!c.Feed(10, kEts2Coach, 4.0 / 3.0));
    RR_CHECK(!c.Fresh(10));
    // Not a projection.
    const float zero[16] = {};
    RR_CHECK(!c.Feed(11, zero, 1920.0 / 1080.0));
    const float nan[16] = {NAN, 0, 0, 0, 0, 1.9f, 0, 0, 0, 0, 0.0067f, 0.1f, 0, 0, -1, 0};
    RR_CHECK(!c.Feed(12, nan, 1920.0 / 1080.0));
    RR_CHECK(!c.Feed(13, nullptr, 1920.0 / 1080.0));
    RR_CHECK(!c.Fresh(13));
    // Kept, then too old, then reset.
    RR_CHECK(c.Feed(20, kEts2Coach, 1920.0 / 1080.0));
    RR_CHECK(c.Fresh(28) && !c.Fresh(29));
    RR_CHECK(!c.Fresh(19)); // (a frame before the sample's: never)
    c.Reset(24);
    RR_CHECK(!c.Fresh(20) && !c.Fresh(24));
    // A copy of a frame up to the reset's, read back after it (the camera before the cut): refused; a later one kept.
    RR_CHECK(!c.Feed(22, kEts2Coach, 1920.0 / 1080.0) && !c.Feed(24, kEts2Coach, 1920.0 / 1080.0));
    RR_CHECK(!c.Fresh(27));
    RR_CHECK(c.Feed(25, kEts2Coach, 1920.0 / 1080.0) && c.Fresh(27));
    // The aspect not checked (0): kept whatever it is.
    RR_CHECK(c.Feed(30, kEts2Coach, 0.0));
}

namespace {
// Registers 13..16 of a raindrop draw with this vertical field of view (16:9, the coach's depth terms).
struct Regs {
    float m[16];
};
Regs RegsFor(double tanY) {
    Regs r{};
    for (int i = 0; i < 16; ++i) r.m[i] = kEts2Coach[i];
    r.m[0] = static_cast<float>(1.0 / (tanY * 1920.0 / 1080.0));
    r.m[5] = static_cast<float>(1.0 / tanY);
    return r;
}
double TanOfDeg(double deg) { return std::tan(deg / kDeg / 2.0); }
} // namespace

RR_TEST(FovJudge_RefusesTheScansStrayFramesWhileTheSpeedWidensTheView) {
    // g_cam_fov_speed: the game's field of view opens slowly with the speed; the game's samples come three frames late. The scan
    // reads it right but for one frame at another view's base 55.41 deg (er06: 55.57 against 57.43), and two frames in a row later.
    DropCamera c;
    FovJudge j;
    const auto truth = [](std::uint64_t f) { return TanOfDeg(57.0 + 0.004 * static_cast<double>(f)); };
    int refused = 0, wrongRefusals = 0;
    double worstDrawn = 0.0;
    for (std::uint64_t f = 0; f < 300; ++f) {
        if (f >= 3) {
            const Regs r = RegsFor(truth(f - 3));
            RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
        }
        const bool stray = f == 100 || f == 200 || f == 201;
        const double reading = stray ? TanOfDeg(55.41) : truth(f);
        const FovJudge::Verdict v = j.Step(c, f, reading);
        if (f < 3) {
            RR_CHECK(!v.judged && v.accepted && v.tanY == reading);
            continue;
        }
        RR_CHECK(v.judged);
        if (!v.accepted) ++refused;
        if (!v.accepted && !stray) ++wrongRefusals;
        if (stray) RR_CHECK(!v.accepted && !v.zoom);
        worstDrawn = std::max(worstDrawn, std::fabs(v.tanY - truth(f)) / truth(f));
        RR_CHECK(FovJudge::Within(c, f, truth(f)));
    }
    RR_CHECK(refused == 3 && wrongRefusals == 0);
    RR_CHECK(worstDrawn < 0.002); // what is drawn stays on the game's, within 0.2 %
}

namespace {
// A zoom from `fromDeg` to `toDeg` over `frames` frames (eased: smoothstep), the scan reading each frame's at once, the game's
// samples three frames late, run through the judge and the steadier as RainSystem::Impl::DrawnProjection runs them (the steadier
// reset on a frame the judge took as a zoom). Returns the most frames the drawn field of view stayed behind the game's (> 1 % off)
// in a row, and whether it ever went back towards the old one.
struct ZoomRun {
    int lagFrames = 0;
    bool snappedBack = false;
    int refusedAfterStart = 0;
};
ZoomRun RunZoom(double fromDeg, double toDeg, int frames, double fps, std::uint64_t strayAt = 0) {
    DropCamera c;
    FovJudge j;
    ProjectionSteadier s;
    const double t0 = TanOfDeg(fromDeg), t1 = TanOfDeg(toDeg);
    const std::uint64_t start = 100;
    const auto truth = [&](std::uint64_t f) {
        if (f <= start) return t0;
        const double x = std::min(1.0, static_cast<double>(f - start) / frames), e = x * x * (3.0 - 2.0 * x);
        return t0 + (t1 - t0) * e;
    };
    ZoomRun out;
    int lag = 0;
    double prevDrawn = t0;
    const int dir = t1 < t0 ? -1 : 1;
    for (std::uint64_t f = 0; f < start + frames + 60; ++f) {
        if (f >= 3) {
            const Regs r = RegsFor(truth(f - 3));
            RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
        }
        const double reading = strayAt && f == strayAt ? TanOfDeg(55.41) : truth(f);
        const FovJudge::Verdict v = j.Step(c, f, reading);
        if (f > start + 1 && !v.accepted && f != strayAt) ++out.refusedAfterStart;
        ProjectionInfo q;
        q.valid = true;
        q.reversedZ = true;
        q.nearPlane = 0.2;
        q.tanHalfFovY = v.tanY;
        q.tanHalfFovX = v.tanY * 1920.0 / 1080.0;
        if (v.judged) s.Reset(); // (a frame the game's field of view judged: drawn as judged, the steadier only for the others)
        const double drawn = s.Step(q, 1.0 / fps).drawn.tanHalfFovY;
        if (std::getenv("RR_ZOOM_DEBUG") && f >= start - 1 && f <= start + frames + 8)
            std::printf("zoom %.0f->%.0f %.0ffps f%llu truth %.4f reading %.4f judged %.4f acc %d zoom %d drawn %.4f pred %.4f\n", fromDeg, toDeg, fps,
                        static_cast<unsigned long long>(f), truth(f), reading, v.tanY, v.accepted ? 1 : 0, v.zoom ? 1 : 0, drawn, v.predicted);
        if (f > start) {
            lag = std::fabs(drawn - truth(f)) > 0.01 * truth(f) ? lag + 1 : 0;
            out.lagFrames = std::max(out.lagFrames, lag);
            if ((drawn - prevDrawn) * dir < -1e-9 && f != strayAt && f != strayAt + 1) out.snappedBack = true;
        }
        prevDrawn = drawn;
    }
    return out;
}
} // namespace

RR_TEST(FovJudge_FollowsAZoomFromItsSecondFrameWithoutSnappingBack) {
    // The game's zoom key (55.41 <-> 26.61 deg in about a fifth of a second): in and out, at 30, 60 and 144 fps. The drawn field of
    // view is behind the game's for one frame at most (the first, held back as the steadier held it before - at 144 fps the frame
    // before its step reaches kZoomStart) and never goes back.
    struct Case {
        double from, to, fps;
        int frames;
    } cases[] = {{55.41, 26.61, 30.0, 6}, {55.41, 26.61, 60.0, 12}, {55.41, 26.61, 144.0, 29}, {26.61, 55.41, 60.0, 12}, {26.61, 55.41, 144.0, 29}};
    for (const Case& k : cases) {
        const ZoomRun r = RunZoom(k.from, k.to, k.frames, k.fps);
        RR_CHECK(r.lagFrames <= 1);
        RR_CHECK(!r.snappedBack);
    }
    // A stray reading at the base field of view in the middle of a zoom: refused, the zoom followed on.
    const ZoomRun s = RunZoom(55.41, 26.61, 12, 60.0, 106);
    RR_CHECK(s.lagFrames <= 1);
}

RR_TEST(FovJudge_StrayFramesInterleavedWithAZoomAreNeverDrawn) {
    // The user's ETS2 Scania Touring (2026-11-16 17:31:44, "flicks no vidro ... uma tremida rápida"): through the zoom the scan read
    // every other frame another view still at the base field of view (55.41 or 56.31 deg) while the game's went from 56.31 to 26.61.
    // One of them lay within the zoom's room (25 %: 55.41 against the game's 45.99) and was drawn - a flick of 24 % -, and on the
    // refused ones the last reading taken was held - the water a frame behind (4 %) every other frame. Now: never a stray, and on its
    // frames the game's predicted value, within a few per cent of the game's.
    struct Case {
        double from, to, fps;
        int frames;
        double stray;
    } cases[] = {{56.31, 26.61, 60.0, 16, 55.41}, {56.31, 26.61, 60.0, 16, 56.31}, {55.41, 26.61, 30.0, 8, 55.41}, {55.41, 26.61, 144.0, 36, 55.41},
                 {26.61, 55.41, 60.0, 16, 55.41}, {26.61, 56.31, 144.0, 36, 55.41}};
    for (const Case& k : cases) {
        DropCamera c;
        FovJudge j;
        const double t0 = TanOfDeg(k.from), t1 = TanOfDeg(k.to);
        const std::uint64_t start = 100;
        const auto truth = [&](std::uint64_t f) {
            if (f <= start) return t0;
            const double x = std::min(1.0, static_cast<double>(f - start) / k.frames), e = x * x * (3.0 - 2.0 * x);
            return t0 + (t1 - t0) * e;
        };
        int straysTaken = 0, realRefused = 0;
        double worst = 0.0, worstStray = 0.0;
        for (std::uint64_t f = 0; f < start + k.frames + 40; ++f) {
            if (f >= 3) {
                const Regs r = RegsFor(truth(f - 3));
                RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
            }
            // (every other frame from the zoom's second to its end; none where the stray and the game's agree within 2 %)
            const bool stray = f > start + 1 && f <= start + static_cast<std::uint64_t>(k.frames) && (f - start) % 2 == 1 &&
                               std::fabs(TanOfDeg(k.stray) - truth(f)) > 0.02 * truth(f);
            const double reading = stray ? TanOfDeg(k.stray) : truth(f);
            const FovJudge::Verdict v = j.Step(c, f, reading);
            if (f <= start) continue;
            const double err = std::fabs(v.tanY - truth(f)) / truth(f);
            if (std::getenv("RR_ZOOM_DEBUG"))
                std::printf("stray %.0f->%.0f %.0ffps f%llu truth %.4f reading %.4f drawn %.4f pred %.4f acc %d stray %d err %.3f\n", k.from, k.to, k.fps,
                            static_cast<unsigned long long>(f), truth(f), reading, v.tanY, v.predicted, v.accepted ? 1 : 0, stray ? 1 : 0, err);
            // (a stray taken that lies within 6 % of the game's - the base field of view near the end of a zoom out to it - is no flick)
            if (stray && v.accepted && std::fabs(reading - truth(f)) > 0.06 * truth(f)) ++straysTaken;
            if (!stray && !v.accepted && f > start + 1) ++realRefused;
            worst = std::max(worst, err);
            if (stray) worstStray = std::max(worstStray, err);
        }
        RR_CHECK(straysTaken == 0);
        // (never the stray, which lies up to 120 % off; on its frames the middle of the zoom's readings carried on, the game's predicted
        // value and the last reading - a frame of the zoom behind at worst: 16 % at 30 fps and 7 % at 60, where a zoom moves that much
        // a frame; at 144 fps under 4.5 %)
        const double bound = k.fps < 45.0 ? 0.18 : (k.fps < 100.0 ? 0.08 : 0.045);
        RR_CHECK(worst < bound);
        RR_CHECK(worstStray < bound);
        RR_CHECK(realRefused <= 4); // (the zoom's own readings taken, but at its start before it is told - every other frame a stray -
                                    // and next to a stray taken near its end: the game's predicted value drawn then)
    }
    // The Touring's frames as logged (17:31:44): the game's 47.63 at frame 144, 45.99 at 145 where the scan read 55.41. Drawn now:
    // within 1 % of the game's (the zoom's readings carried on).
    {
        DropCamera c;
        FovJudge j;
        const double log[] = {56.31, 56.31, 56.31, 56.31, 54.51, 52.76, 51.04, 49.32, 47.63, 45.99, 44.38, 42.79, 41.21, 39.67, 38.15, 36.63};
        const int n = static_cast<int>(sizeof(log) / sizeof(log[0]));
        double worstAt145 = 0.0;
        for (int i = 0; i < n; ++i) {
            const std::uint64_t f = 136 + static_cast<std::uint64_t>(i);
            if (i >= 3) {
                const Regs r = RegsFor(TanOfDeg(log[i - 3]));
                RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
            }
            const bool stray = f == 145 || f == 147 || f == 149 || f == 151;
            const double reading = stray ? TanOfDeg(f == 145 || f == 147 ? 55.41 : 56.31) : TanOfDeg(log[i]);
            const FovJudge::Verdict v = j.Step(c, f, reading);
            if (stray) RR_CHECK(!v.accepted);
            if (f >= 145) worstAt145 = std::max(worstAt145, std::fabs(v.tanY - TanOfDeg(log[i])) / TanOfDeg(log[i]));
        }
        RR_CHECK(worstAt145 < 0.045); // (was 24 % on frame 145 and 4 % on the refused ones)
    }
}

RR_TEST(FovJudge_AStuckReadingIsNotFollowedWhileTheGameBrakes) {
    // er09: braking, the game's field of view going down 0.008 deg a frame while the scan's reading stood still at 59.30 deg for 16
    // frames. Drawn: the game's within the tolerance, and no leap of more than 0.5 % when the reading comes right again.
    DropCamera c;
    FovJudge j;
    const auto truth = [](std::uint64_t f) { return TanOfDeg(f < 100 ? 59.30 : 59.30 - 0.008 * static_cast<double>(f - 100)); };
    double prev = truth(0), worst = 0.0, worstStep = 0.0;
    for (std::uint64_t f = 0; f < 200; ++f) {
        if (f >= 3) {
            const Regs r = RegsFor(truth(f - 3));
            RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
        }
        const double reading = f >= 100 && f < 160 ? TanOfDeg(59.30) : truth(f);
        const FovJudge::Verdict v = j.Step(c, f, reading);
        if (f > 3) {
            worst = std::max(worst, std::fabs(v.tanY - truth(f)) / truth(f));
            worstStep = std::max(worstStep, std::fabs(v.tanY - prev) / prev);
        }
        prev = v.tanY;
    }
    RR_CHECK(worst <= FovJudge::kTolerance + 0.0005);
    RR_CHECK(worstStep < 0.005);
}

RR_TEST(FovJudge_AnotherViewsReadingsAreNoZoomStart) {
    // The user's Scania Touring, 2026-11-17 (08:48:16, "o vidro mudar de posição rapidamente e corrigir"): braking, the game's field of
    // view easing down ~0.015 deg a frame (g_cam_fov_speed). The scan read another view 0.3 deg wide of it for six frames, then one
    // 1.07 deg wide - taken for a zoom's start and drawn 1.8 % wide -, and a second later two readings 0.26 and 0.61 deg wide, taken
    // for one and drawn 1 % wide, the game's own two after them refused against the "zoom's" way. The frames as logged (raw, game).
    struct Row {
        double raw, game;
    };
    const Row a[] = {{58.61, 58.61}, {58.60, 58.60}, {58.58, 58.58}, {58.87, 58.56}, {58.86, 58.55}, {58.85, 58.53}, {58.84, 58.52},
                     {58.82, 58.51}, {58.81, 58.51}, {59.55, 58.49}, {58.65, 58.48}, {58.47, 58.47}, {58.46, 58.46}};
    const Row b[] = {{58.36, 58.36}, {58.34, 58.34}, {58.33, 58.33}, {58.31, 58.31}, {58.30, 58.30}, {58.29, 58.29}, {58.28, 58.28},
                     {58.26, 58.26}, {58.51, 58.25}, {58.85, 58.24}, {58.22, 58.22}, {58.21, 58.21}, {58.19, 58.19}, {58.18, 58.18}};
    for (int which = 0; which < 2; ++which) {
        const Row* rows = which == 0 ? a : b;
        const int n = which == 0 ? static_cast<int>(sizeof(a) / sizeof(a[0])) : static_cast<int>(sizeof(b) / sizeof(b[0]));
        // (before the logged frames: the game's easing down at the same rate, read right)
        const auto game = [&](int i) { return i >= 0 ? rows[std::min(i, n - 1)].game : rows[0].game - 0.015 * i; };
        DropCamera c;
        FovJudge j;
        int zooms = 0;
        double worst = 0.0;
        for (int i = -40; i < n; ++i) {
            const std::uint64_t f = static_cast<std::uint64_t>(100 + i);
            if (i - 3 >= -40) {
                const Regs r = RegsFor(TanOfDeg(game(i - 3)));
                RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
            }
            const double reading = TanOfDeg(i >= 0 ? rows[i].raw : game(i));
            const FovJudge::Verdict v = j.Step(c, f, reading);
            if (i < 0) continue;
            zooms += v.zoom ? 1 : 0;
            const double truth = TanOfDeg(rows[i].game);
            worst = std::max(worst, std::fabs(v.tanY - truth) / truth);
        }
        RR_CHECK_EQ(zooms, 0);
        RR_CHECK(worst < 0.004); // (was 1.8 % and 1.1 %; the 0.35 % of a reading taken within the room the frame after)
    }
}

RR_TEST(FovJudge_AScanStuckThroughTheGamesZoomGivesWayToTheGames) {
    // The user's ATS Crown Victoria (2026-11-16): the scan's reading stayed at 57.17 deg while the game zoomed to 27.39 deg, held the
    // zoom for seconds and came back. Drawn: the game's predicted value - behind it for a few frames of each change only, on it while
    // the zoom is held, and never the stuck value then.
    DropCamera c;
    FovJudge j;
    const double t0 = TanOfDeg(57.17), t1 = TanOfDeg(27.39);
    const auto ease = [](double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3.0 - 2.0 * x); };
    const auto truth = [&](std::uint64_t f) {
        if (f < 300) return t0 + (t1 - t0) * ease((static_cast<double>(f) - 100.0) / 8.0);
        return t1 + (t0 - t1) * ease((static_cast<double>(f) - 300.0) / 8.0);
    };
    int over2 = 0;
    double worstHeld = 0.0, worstPast = 0.0;
    for (std::uint64_t f = 0; f < 420; ++f) {
        if (f >= 3) {
            const Regs r = RegsFor(truth(f - 3));
            RR_CHECK(c.Feed(f - 3, r.m, 1920.0 / 1080.0));
        }
        const FovJudge::Verdict v = j.Step(c, f, t0); // (stuck)
        if (f < 4) continue;
        const double err = std::fabs(v.tanY - truth(f)) / truth(f);
        if (std::getenv("RR_ZOOM_DEBUG") && err > 0.02)
            std::printf("stuck f%llu truth %.4f drawn %.4f pred %.4f acc %d err %.3f\n", static_cast<unsigned long long>(f), truth(f), v.tanY, v.predicted,
                        v.accepted ? 1 : 0, err);
        if (err > 0.02) ++over2;
        if (f >= 113 && f < 300) worstHeld = std::max(worstHeld, err);
        // (never past the zoom: below the zoomed field of view or above the unzoomed one)
        worstPast = std::max({worstPast, (t1 - v.tanY) / t1, (v.tanY - t0) / t0});
    }
    RR_CHECK(worstHeld < 0.003); // (the zoom held: on the game's)
    RR_CHECK(worstPast < 0.005); // (no overshoot: the water never "giant" past the zoom)
    RR_CHECK(over2 <= 20);       // (the two changes: a few frames each while the game's samples, 3 frames late, catch up)
}

RR_TEST(FovJudge_JudgesNothingWithoutAFreshSampleAndForgetsAcrossAReset) {
    DropCamera c;
    FovJudge j;
    RR_CHECK(!j.Step(c, 10, TanOfDeg(55.41)).judged);
    const Regs a = RegsFor(TanOfDeg(55.41)), b = RegsFor(TanOfDeg(56.0));
    RR_CHECK(c.Feed(10, a.m, 1920.0 / 1080.0) && c.Feed(11, b.m, 1920.0 / 1080.0));
    RR_CHECK(c.RatePerFrame() > 0.0);
    // Too old: judges nothing, whatever the reading.
    const FovJudge::Verdict old = j.Step(c, 11 + FovJudge::kMaxAge + 1, TanOfDeg(30.0));
    RR_CHECK(!old.judged && old.accepted);
    // Another vehicle: the rate is forgotten with the sample; one sample after it predicts itself.
    c.Reset(20);
    RR_CHECK(c.RatePerFrame() == 0.0);
    RR_CHECK(c.Feed(21, a.m, 1920.0 / 1080.0));
    RR_CHECK(c.RatePerFrame() == 0.0 && std::fabs(c.PredictTanY(25) - TanOfDeg(55.41)) < 1e-6);
    // A sample far from the one before (a gap): no rate across it.
    RR_CHECK(c.Feed(40, b.m, 1920.0 / 1080.0));
    RR_CHECK(c.RatePerFrame() == 0.0);
    RR_CHECK(!FovJudge::Within(c, 41, TanOfDeg(50.0)) && FovJudge::Within(c, 41, TanOfDeg(56.1)));
}
