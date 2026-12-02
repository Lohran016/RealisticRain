#include "test_framework.h"

#include "simulation/water_fault.h"

using namespace rr::sim;

namespace {

constexpr double kDt = 1.0 / 100.0;

// A frame of the cabin with the water owed: the game drew its own raindrops in it unless said otherwise.
WaterFrame Frame(int faultKind, bool drawn, bool gameDrewRaindrops = true, bool elsewhere = false, bool owed = true) {
    WaterFrame f;
    f.dt = kDt;
    f.owed = owed;
    f.faultKind = faultKind;
    f.drawn = drawn;
    f.gameDrewRaindrops = gameDrewRaindrops;
    f.elsewhere = elsewhere;
    return f;
}

struct Seen {
    int started = 0, ended = 0, notices = 0;
    double firstStart = -1.0, firstNotice = -1.0;
};

// `seconds` of the same frame; what the monitor said meanwhile (times from the start of this run).
Seen Run(WaterFaultMonitor& m, const WaterFrame& f, double seconds) {
    Seen s;
    const int frames = static_cast<int>(seconds / f.dt + 0.5);
    for (int i = 0; i < frames; ++i) {
        const WaterFaultMonitor::Change c = m.Step(f);
        const double t = (i + 1) * f.dt;
        if (c.started) {
            if (!s.started) s.firstStart = t;
            ++s.started;
        }
        if (c.ended) ++s.ended;
        if (c.noticeShown) {
            if (!s.notices) s.firstNotice = t;
            ++s.notices;
        }
    }
    return s;
}

} // namespace

RR_TEST(WaterFault_TakenAfterThreeSecondsToldAfterEightOverAfterOneOfWater) {
    // Session e392 (ETS2, the fault forced): said 3.0 s after it began, the notice on the screen at 8.5 s, over 1.0 s after.
    WaterFaultMonitor m;
    Seen s = Run(m, Frame(0, true), 5.0);
    RR_CHECK(m.Reason() == WaterFaultReason::None);
    RR_CHECK_EQ(s.started + s.ended + s.notices, 0);
    s = Run(m, Frame(1, false), 10.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK_NEAR(s.firstStart, WaterFaultMonitor::kLatch, 0.02);
    RR_CHECK(m.Reason() == WaterFaultReason::NoDepth);
    RR_CHECK_EQ(s.notices, 1);
    RR_CHECK_NEAR(s.firstNotice, WaterFaultMonitor::kNoticeAfter, 0.02);
    RR_CHECK(m.NoticeReason() == WaterFaultReason::NoDepth);
    RR_CHECK(m.NoticeAlpha() > 0.99f); // (2 s into its 14: fully shown)
    // The water again: over after a second of it, and the notice leaves at once (its fade).
    s = Run(m, Frame(0, true), 0.9);
    RR_CHECK(m.Reason() == WaterFaultReason::NoDepth);
    s = Run(m, Frame(0, true), 0.2);
    RR_CHECK_EQ(s.ended, 1);
    RR_CHECK(m.Reason() == WaterFaultReason::None);
    Run(m, Frame(0, true), WaterFaultMonitor::kNoticeFade + 0.05);
    RR_CHECK(!m.NoticeShowing());
    RR_CHECK(m.NoticeAlpha() == 0.0f);
}

RR_TEST(WaterFault_NothingToDrawIsNoFault) {
    // Session a394 (ATS): after the load, in dry weather, 14 s of "nothing to draw" - no fault, no notice, and the notice is
    // still there for a real fault later.
    WaterFaultMonitor m;
    Seen s = Run(m, Frame(4, false), 14.0);
    RR_CHECK_EQ(s.started + s.notices, 0);
    RR_CHECK(m.Reason() == WaterFaultReason::None);
    RR_CHECK_NEAR(m.FaultSeconds(), 0.0, 1e-9);
    s = Run(m, Frame(1, false), 9.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK_EQ(s.notices, 1);
}

RR_TEST(WaterFault_CountsOnlyWhereTheGameDrawsItsRaindrops) {
    // Once the game's raindrop shader was seen bound, a frame without it is no cabin scene (a full-screen map in multiplayer, no
    // glass in view): the missing depth of such frames tells nothing - not counted, and what was counted before is kept.
    WaterFaultMonitor m;
    Run(m, Frame(0, true), 2.0); // (driving: the game draws its raindrops, the plugin its water)
    Seen s = Run(m, Frame(1, false, false), 30.0);
    RR_CHECK_EQ(s.started + s.notices, 0);
    RR_CHECK(m.Reason() == WaterFaultReason::None);
    // Back in the cab with the depth still missing: 2 s counted, 4 s of map in between (0.4 s of the count fades), 1.5 s more -
    // the fault is taken at 3 s of cabin frames in all, less what faded.
    s = Run(m, Frame(1, false, true), 2.0);
    RR_CHECK_EQ(s.started, 0);
    s = Run(m, Frame(1, false, false), 4.0);
    RR_CHECK_EQ(s.started, 0);
    RR_CHECK_NEAR(m.FaultSeconds(), 1.6, 0.03);
    s = Run(m, Frame(1, false, true), 1.3);
    RR_CHECK_EQ(s.started, 0);
    s = Run(m, Frame(1, false, true), 0.2);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK(m.Reason() == WaterFaultReason::NoDepth);
    // While it lasts, frames that tell nothing keep it as it stood.
    s = Run(m, Frame(1, false, false), 5.0);
    RR_CHECK_EQ(s.ended, 0);
    RR_CHECK(m.Reason() == WaterFaultReason::NoDepth);

    // Where that shader was never seen bound (its digest unknown, the game's own raindrops switched off), every frame counts.
    WaterFaultMonitor unknown;
    s = Run(unknown, Frame(2, false, false), 4.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK(unknown.Reason() == WaterFaultReason::NoProjection);

    // Another vehicle: what the one before showed says nothing of this one (a model the game draws no raindrops in) - its fault
    // frames count until the game's raindrops are seen in it.
    WaterFaultMonitor swapped;
    Run(swapped, Frame(0, true), 2.0);
    s = Run(swapped, Frame(1, false, false), 5.0);
    RR_CHECK_EQ(s.started, 0);
    swapped.OnVehicleChanged();
    s = Run(swapped, Frame(1, false, false), 4.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK(swapped.Reason() == WaterFaultReason::NoDepth);
}

RR_TEST(WaterFault_AnotherDeviceIsTheReasonWhereTheGameDrawsElsewhere) {
    // The players' logs of 2026-11-10 to 12: no draw of the game's on the followed context, so no raindrops seen there; the
    // game's context is known by its shader bound on it (or by the hooks' counts).
    WaterFaultMonitor m;
    Run(m, Frame(0, true), 2.0); // (the raindrops were seen before the hooks went to another context: the harness's wrongdevice)
    Seen s = Run(m, Frame(1, false, false, true), 9.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK(m.Reason() == WaterFaultReason::OtherDevice);
    RR_CHECK_EQ(s.notices, 1);
    RR_CHECK(m.NoticeReason() == WaterFaultReason::OtherDevice);
    // A missing projection there is the same story; a picture that cannot be drawn on is not.
    WaterFaultMonitor p;
    Run(p, Frame(2, false, false, true), 4.0);
    RR_CHECK(p.Reason() == WaterFaultReason::OtherDevice);
    WaterFaultMonitor q;
    Run(q, Frame(3, false, false, true), 4.0);
    RR_CHECK(q.Reason() == WaterFaultReason::NoPicture);
    WaterFaultMonitor b;
    Run(b, Frame(5, false), 4.0);
    RR_CHECK(b.Reason() == WaterFaultReason::NoGlass);
}

RR_TEST(WaterFault_FramesThatOweNothingClearAndFramesThatTellNothingDoNot) {
    WaterFaultMonitor m;
    Run(m, Frame(1, false), 2.5);
    // The camera outside the cab, the glass settling after a cut, a dry glass at rest: owed, no fault kind, nothing drawn. What
    // was counted fades slowly (a tenth of a second a second) - 2 s of it takes 0.2 s off -, and a minute of it takes all.
    Run(m, Frame(0, false), 2.0);
    RR_CHECK_NEAR(m.FaultSeconds(), 2.3, 0.03);
    Seen s = Run(m, Frame(1, false), 0.8);
    RR_CHECK_EQ(s.started, 1);
    // Once taken, the fault stands through any number of such frames: only water drawn, or nothing owed, ends it.
    s = Run(m, Frame(0, false), 120.0);
    RR_CHECK_EQ(s.ended, 0);
    RR_CHECK(m.Reason() == WaterFaultReason::NoDepth);
    WaterFaultMonitor faded;
    Run(faded, Frame(1, false), 2.5);
    Run(faded, Frame(0, false), 60.0);
    RR_CHECK_NEAR(faded.FaultSeconds(), 0.0, 1e-9);
    // A pause or a menu: nothing is owed, and the count starts over.
    s = Run(m, Frame(1, false, true, false, false), 0.05);
    RR_CHECK_EQ(s.ended, 1);
    RR_CHECK_NEAR(m.FaultSeconds(), 0.0, 1e-9);
    s = Run(m, Frame(1, false), 2.9);
    RR_CHECK_EQ(s.started, 0);
    // Water drawn for less than a second between two stretches of fault does not start the count over.
    WaterFaultMonitor n;
    Run(n, Frame(1, false), 2.0);
    Run(n, Frame(0, true), 0.5);
    s = Run(n, Frame(1, false), 1.1);
    RR_CHECK_EQ(s.started, 1);
}

RR_TEST(WaterFault_FaultFramesFarApartNeverAddUp) {
    // An hour of dry weather - nothing drawn, so nothing to clear the count - with three frames without their depth every five
    // seconds (a camera cut, a view that changes): 21 s of such frames in all, and never a fault. The same frames a real fault
    // makes, with the driver looking away half of the time, are taken within ten seconds.
    WaterFaultMonitor sparse;
    int started = 0;
    for (int i = 0; i < 720; ++i) {
        started += Run(sparse, Frame(1, false), 0.03).started;
        started += Run(sparse, Frame(0, false), 4.97).started;
    }
    RR_CHECK_EQ(started, 0);
    RR_CHECK(sparse.FaultSeconds() < 0.1);
    RR_CHECK_EQ(sparse.Notices(), 0);
    WaterFaultMonitor half;
    double at = -1.0;
    for (int i = 0; i < 20 && at < 0.0; ++i) {
        if (Run(half, Frame(1, false), 0.5).started) at = i * 1.0 + 0.5;
        Run(half, Frame(1, false, false), 0.5); // (looking back into the cab: the game draws no raindrops)
    }
    RR_CHECK_RANGE(at, 3.0, 10.0);
}

RR_TEST(WaterFault_TheNoticeShowsThreeTimesASessionTenMinutesApart) {
    WaterFaultMonitor m;
    // A fault that lasts an hour: told at 8 s, then every 600 s, three times in all.
    WaterFrame f = Frame(1, false);
    f.dt = 0.05;
    Seen s = Run(m, f, 3600.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK_EQ(s.notices, WaterFaultMonitor::kNoticesMax);
    RR_CHECK_EQ(m.Notices(), WaterFaultMonitor::kNoticesMax);
    RR_CHECK_NEAR(s.firstNotice, WaterFaultMonitor::kNoticeAfter, 0.1);
    RR_CHECK(!m.NoticeShowing());
    // Its alpha: fades in over half a second, out over the last half.
    WaterFaultMonitor a;
    WaterFrame g = Frame(1, false);
    Run(a, g, WaterFaultMonitor::kNoticeAfter + 0.05);
    RR_CHECK(a.NoticeShowing());
    RR_CHECK(a.NoticeAlpha() < 0.2f);
    Run(a, g, 0.6);
    RR_CHECK(a.NoticeAlpha() > 0.99f);
    Run(a, g, WaterFaultMonitor::kNoticeSeconds - 0.9);
    RR_CHECK(a.NoticeShowing());
    RR_CHECK(a.NoticeAlpha() < 0.7f);
    Run(a, g, 0.5);
    RR_CHECK(!a.NoticeShowing());
    // A fault that ended and one that begins a minute later: the second is said in the log and on the panel at once, the
    // notice waits its ten minutes.
    WaterFaultMonitor two;
    Run(two, Frame(1, false), 9.0);
    Run(two, Frame(0, true), 60.0);
    s = Run(two, Frame(2, false), 20.0);
    RR_CHECK_EQ(s.started, 1);
    RR_CHECK_EQ(s.notices, 0);
    RR_CHECK(two.Reason() == WaterFaultReason::NoProjection);
}
