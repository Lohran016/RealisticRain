#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include "simulation/rain_schedule.h"

using namespace rr::sim;

namespace {

RainSlot Slot(const char* spec) {
    std::string err;
    const auto s = ParseSlotSpec(spec, &err);
    if (!s) std::printf("    bad spec '%s': %s\n", spec, err.c_str());
    return s.value_or(RainSlot{});
}

RainSchedule One(const char* spec, std::uint32_t seed = 7) {
    RainSchedule s;
    s.enabled = true;
    s.seed = seed;
    s.slots.push_back(Slot(spec));
    return s;
}

double At(std::int64_t day, int hour, int minute) { return static_cast<double>(day) * kDayMinutes + hour * 60 + minute; }

} // namespace

RR_TEST(Schedule_FileRoundTrip) {
    RainSchedule s;
    s.enabled = true;
    s.clock = ScheduleClock::Pc;
    s.outside = OutsideSlots::Game;
    s.seed = 1849203377u;
    s.slots.push_back(Slot("id=a7f3 days=weekdays start=17:30 end=19:00 type=shower int=0.7 jit=30 djit=20 ijit=0.15 chance=60"));
    s.slots.push_back(Slot("id=00ff days=sat,sun start=22:00 end=02:00 type=storm int=0.9 jit=0"));
    s.slots.push_back(Slot("id=b1 days=all start=05:00 end=08:00 type=drizzle int=0.1 on=false"));
    s.slots[0].name = "Fim de tarde";
    const std::string text = SerializeSchedule(s);
    const ScheduleParse p = ParseSchedule(text);
    for (const auto& w : p.warnings) std::printf("    warning: %s\n", w.c_str());
    RR_CHECK(p.warnings.empty());
    RR_CHECK(!p.seedAuto);
    RR_CHECK(p.schedule.enabled);
    RR_CHECK(p.schedule.clock == ScheduleClock::Pc);
    RR_CHECK(p.schedule.outside == OutsideSlots::Game);
    RR_CHECK_EQ(p.schedule.seed, 1849203377u);
    RR_CHECK_EQ(p.schedule.slots.size(), size_t{3});
    for (size_t i = 0; i < 3 && i < p.schedule.slots.size(); ++i) {
        const RainSlot &a = s.slots[i], &b = p.schedule.slots[i];
        RR_CHECK_EQ(a.id, b.id);
        RR_CHECK_EQ(a.name, b.name);
        RR_CHECK_EQ(a.enabled, b.enabled);
        RR_CHECK_EQ(a.days, b.days);
        RR_CHECK_EQ(a.start, b.start);
        RR_CHECK_EQ(a.end, b.end);
        RR_CHECK(a.kind == b.kind);
        RR_CHECK_NEAR(a.intensity, b.intensity, 1e-9);
        RR_CHECK_EQ(a.startJitter, b.startJitter);
        RR_CHECK_EQ(a.durationJitter, b.durationJitter);
        RR_CHECK_NEAR(a.intensityJitter, b.intensityJitter, 1e-9);
        RR_CHECK_EQ(a.chance, b.chance);
    }
    // The same text again: nothing moves.
    RR_CHECK_EQ(SerializeSchedule(p.schedule), text);
}

RR_TEST(Schedule_FileBadValuesSwitchOnlyThatSlotOff) {
    const char* text =
        "[Schedule]\nEnabled=true\nSeed=5\nColour=blue\n\n"
        "[Slot.1]\nId=aa\nStart=25:00\nEnd=19:00\n\n"
        "[Slot.2]\nId=bb\nStart=06:00\nEnd=07:00\nIntensity=1.5\nChance=0\nStartJitter=900\n\n"
        "[Slot.3]\nStart=06:00\nWhatever=1\n\n"
        "[Other]\nX=1\n";
    const ScheduleParse p = ParseSchedule(text);
    RR_CHECK(p.schedule.enabled);
    RR_CHECK_EQ(p.schedule.slots.size(), size_t{3});
    if (p.schedule.slots.size() == 3) {
        RR_CHECK(!p.schedule.slots[0].enabled);           // an unreadable time: that slot off, kept
        RR_CHECK(p.schedule.slots[1].enabled);            // values out of range: clamped, the slot stays on
        RR_CHECK_NEAR(p.schedule.slots[1].intensity, 1.0, 1e-12);
        RR_CHECK_EQ(p.schedule.slots[1].chance, 1);
        RR_CHECK_EQ(p.schedule.slots[1].startJitter, kMaxJitterMinutes);
        RR_CHECK(!p.schedule.slots[2].id.empty());       // no Id: one made from the section's name, the same every time
        const ScheduleParse again = ParseSchedule(text);
        RR_CHECK_EQ(p.schedule.slots[2].id, again.schedule.slots[2].id);
    }
    auto warned = [&](const char* part) {
        for (const auto& w : p.warnings)
            if (w.find(part) != std::string::npos) return true;
        return false;
    };
    RR_CHECK(warned("Colour"));
    RR_CHECK(warned("25:00"));
    RR_CHECK(warned("(line 8)")); // the line of Start=25:00
    RR_CHECK(warned("Whatever"));
    RR_CHECK(warned("[Other]"));
    RR_CHECK(warned("Intensity"));
}

RR_TEST(Schedule_SeedAutoMissingOrGiven) {
    RR_CHECK(ParseSchedule("[Schedule]\nEnabled=true\n").seedAuto);
    RR_CHECK(ParseSchedule("[Schedule]\nSeed=Auto\n").seedAuto);
    RR_CHECK(ParseSchedule("[Schedule]\nSeed=-4\n").seedAuto);
    const ScheduleParse p = ParseSchedule("[Schedule]\nSeed=123\n");
    RR_CHECK(!p.seedAuto);
    RR_CHECK_EQ(p.schedule.seed, 123u);
    RR_CHECK(!ParseSchedule("").schedule.enabled); // no file text: off
}

RR_TEST(Schedule_DaysAndClockTimes) {
    RR_CHECK_EQ(ParseDays("Mon,Wed,Sun").value_or(0), std::uint8_t{0x45});
    RR_CHECK_EQ(ParseDays("weekdays").value_or(0), kWeekdays);
    RR_CHECK_EQ(ParseDays("Weekend").value_or(0), kWeekend);
    RR_CHECK_EQ(ParseDays("All").value_or(0), kAllDays);
    RR_CHECK_EQ(ParseDays("seg, qua; s\xc3\xa1" "b").value_or(0), std::uint8_t{0x25});
    RR_CHECK(!ParseDays("Mon,Xyz").has_value());
    for (int d = 0; d < 128; ++d) RR_CHECK_EQ(ParseDays(DaysText(static_cast<std::uint8_t>(d))).value_or(255), static_cast<std::uint8_t>(d));
    RR_CHECK_EQ(ParseClockTime("17:30").value_or(-1), 1050);
    RR_CHECK_EQ(ParseClockTime("7:05").value_or(-1), 425);
    RR_CHECK_EQ(ParseClockTime("24:00").value_or(-1), 0);
    RR_CHECK(!ParseClockTime("25:00"));
    RR_CHECK(!ParseClockTime("17:3"));
    RR_CHECK(!ParseClockTime("17:60"));
    RR_CHECK(!ParseClockTime("1730"));
    RR_CHECK_EQ(ClockTimeText(1050), std::string("17:30"));
    RR_CHECK_EQ(MakeSlotId(42).size(), size_t{8});
    RR_CHECK(MakeSlotId(42) != MakeSlotId(43));
}

RR_TEST(Schedule_SlotSpecWords) {
    const auto s = ParseSlotSpec("days=weekdays start=17:30 end=19:00 type=shower int=0.7 jit=30 djit=20 ijit=0.15 chance=80 id=ab12");
    RR_CHECK(s.has_value());
    if (s) {
        RR_CHECK_EQ(s->days, kWeekdays);
        RR_CHECK_EQ(s->start, 1050);
        RR_CHECK_EQ(s->end, 1140);
        RR_CHECK(s->kind == RainKind::Shower);
        RR_CHECK_NEAR(s->intensity, 0.7, 1e-12);
        RR_CHECK_EQ(s->startJitter, 30);
        RR_CHECK_EQ(s->durationJitter, 20);
        RR_CHECK_NEAR(s->intensityJitter, 0.15, 1e-12);
        RR_CHECK_EQ(s->chance, 80);
        RR_CHECK_EQ(s->id, std::string("ab12"));
        RR_CHECK_EQ(s->DurationMinutes(), 90);
    }
    std::string err;
    RR_CHECK(!ParseSlotSpec("start=17:30 colour=red", &err));
    RR_CHECK(!err.empty());
    RR_CHECK(!ParseSlotSpec("start=99:99", &err));
    RR_CHECK(!ParseSlotSpec("start", &err));
    RR_CHECK_EQ(Slot("start=22:00 end=02:00").DurationMinutes(), 240);
    RR_CHECK_EQ(Slot("start=10:00 end=10:00").DurationMinutes(), kDayMinutes);
}

RR_TEST(Schedule_DaysOfTheWeekAndThePcClock) {
    RR_CHECK_EQ(WeekdayOf(0), 0); // the game's day 0 is a Monday
    RR_CHECK_EQ(WeekdayOf(6), 6);
    RR_CHECK_EQ(WeekdayOf(7), 0);
    RR_CHECK_EQ(DayOf(-1.0), std::int64_t{-1});
    RR_CHECK_EQ(WeekdayOf(-1), 6);
    RR_CHECK_NEAR(PcClockMinutes(2001, 1, 1, 0, 0, 0, 0), 0.0, 1e-9); // a Monday
    RR_CHECK_EQ(WeekdayOf(DayOf(PcClockMinutes(2026, 11, 16, 12, 0, 0, 0))), 0); // 2026-11-16: a Monday
    RR_CHECK_EQ(WeekdayOf(DayOf(PcClockMinutes(2026, 11, 22, 23, 59, 0, 0))), 6); // the Sunday after
    RR_CHECK_NEAR(PcClockMinutes(2024, 3, 1, 0, 0, 0, 0) - PcClockMinutes(2024, 2, 28, 0, 0, 0, 0), 2.0 * kDayMinutes, 1e-9); // leap day
    RR_CHECK_NEAR(PcClockMinutes(2026, 1, 1, 13, 45, 30, 0) - PcClockMinutes(2026, 1, 1, 0, 0, 0, 0), 13 * 60 + 45.5, 1e-9);
    RR_CHECK_EQ(MomentText(At(7, 17, 30)), std::string("Mon 17:30"));
    RR_CHECK_EQ(MomentText(At(5, 0, 5)), std::string("Sat 00:05"));
}

RR_TEST(Schedule_DrawIsStableAndFollowsTheSlotId) {
    RainSlot a = Slot("id=a1 jit=60 djit=60 ijit=0.3 chance=50");
    const RainEvent e1 = DrawEvent(a, 0, 99, 1234), e2 = DrawEvent(a, 0, 99, 1234);
    RR_CHECK_EQ(e1.start, e2.start);
    RR_CHECK_EQ(e1.end, e2.end);
    RR_CHECK_EQ(e1.peak, e2.peak);
    RR_CHECK_EQ(e1.happens, e2.happens);
    // The slot's place in the list does not change its draw; nor does another slot (in a schedule, the evaluation of one slot's
    // rain is the same with or without the others - checked below with Evaluate).
    RR_CHECK_EQ(DrawEvent(a, 5, 99, 1234).start, e1.start);
    {
        RainSchedule alone, crowd;
        alone.enabled = crowd.enabled = true;
        alone.seed = crowd.seed = 99;
        alone.slots.push_back(Slot("id=a1 start=10:00 end=12:00 jit=60 int=0.5"));
        crowd.slots.push_back(Slot("id=zz start=03:00 end=04:00 jit=10 int=0.9"));
        crowd.slots.push_back(alone.slots[0]);
        for (double t = 9 * 60.0; t < 14 * 60.0; t += 1.0) RR_CHECK_NEAR(Evaluate(crowd, t).intensity, Evaluate(alone, t).intensity, 1e-12);
    }
    // Another seed, another day: other draws.
    RR_CHECK(DrawEvent(a, 0, 100, 1234).start != e1.start);
    RR_CHECK(DrawEvent(a, 0, 99, 1235).start - kDayMinutes != e1.start);
    // Its own times moved: the same spread, moved with them.
    RainSlot moved = a;
    moved.start += 30;
    moved.end += 30;
    RR_CHECK_NEAR(DrawEvent(moved, 0, 99, 1234).start - e1.start, 30.0, 1e-9);
}

RR_TEST(Schedule_SpreadBoundsAndShape) {
    const RainSlot s = Slot("id=c3 start=12:00 end=14:00 jit=30 djit=40 ijit=0.2 int=0.6");
    const int n = 10000;
    double sum = 0.0;
    int nearCentre = 0;
    for (int d = 0; d < n; ++d) {
        const RainEvent e = DrawEvent(s, 0, 4242, d);
        const double off = e.start - e.nominal;
        RR_CHECK_RANGE(off, -30.0, 30.0);
        sum += off;
        if (std::fabs(off) < 15.0) ++nearCentre;
        const double length = e.end - e.start;
        RR_CHECK_RANGE(length, std::max(10.0, 0.3 * 120.0), 160.0);
        RR_CHECK_RANGE(e.peak, 0.6 * 0.8 - 1e-9, 0.6 * 1.2 + 1e-9);
        RR_CHECK(e.up > 0.0 && e.down > 0.0 && e.up + e.down <= 0.8 * length + 1e-9);
    }
    RR_CHECK_RANGE(sum / n, -1.0, 1.0);                         // centred on the due time
    RR_CHECK_RANGE(static_cast<double>(nearCentre) / n, 0.73, 0.77); // triangular: 75 % within half the spread
}

RR_TEST(Schedule_ChanceComesOutAsOften) {
    const RainSlot s = Slot("id=d4 chance=60");
    int happens = 0;
    for (int d = 0; d < 10000; ++d) happens += DrawEvent(s, 0, 77, d).happens ? 1 : 0;
    RR_CHECK_RANGE(happens / 10000.0, 0.58, 0.62);
    RR_CHECK(DrawEvent(Slot("id=d4 chance=100"), 0, 77, 3).happens);
}

RR_TEST(Schedule_EventPhasesOnTheDay) {
    // A shower due Monday 17:00-18:00, no spread.
    const RainSchedule s = One("id=e5 days=mon start=17:00 end=18:00 type=shower int=0.7 jit=0", 3);
    const KindShape& sh = ShapeOf(RainKind::Shower);
    RR_CHECK(Evaluate(s, At(0, 16, 0)).phase == SchedulePhase::Dry);
    const ScheduleState clouds = Evaluate(s, At(0, 17, 0) - sh.cloudsBefore + 1.0);
    RR_CHECK(clouds.phase == SchedulePhase::Clouds);
    RR_CHECK(clouds.badWeather);
    RR_CHECK_NEAR(clouds.intensity, 0.0, 1e-12);
    RR_CHECK(Evaluate(s, At(0, 17, 1)).phase == SchedulePhase::Rising);
    RR_CHECK(Evaluate(s, At(0, 17, 30)).phase == SchedulePhase::Raining);
    RR_CHECK(Evaluate(s, At(0, 17, 59)).phase == SchedulePhase::Falling);
    const ScheduleState clearing = Evaluate(s, At(0, 18, 5));
    RR_CHECK(clearing.phase == SchedulePhase::Clearing);
    RR_CHECK(clearing.badWeather);
    RR_CHECK(Evaluate(s, At(0, 18, 0) + sh.clearAfter + 1.0).phase == SchedulePhase::Dry);
    RR_CHECK(Evaluate(s, At(1, 17, 30)).phase == SchedulePhase::Dry); // Tuesday: not set
    RR_CHECK(Evaluate(s, At(7, 17, 30)).phase == SchedulePhase::Raining); // next Monday
    RR_CHECK_NEAR(Evaluate(s, At(0, 17, 0)).intensity, 0.0, 1e-9);  // starts from nothing
    RR_CHECK_NEAR(Evaluate(s, At(0, 18, 0) - 1e-6).intensity, 0.0, 1e-3); // ends in nothing
    RainSchedule off = s;
    off.enabled = false;
    RR_CHECK(Evaluate(off, At(0, 17, 30)).phase == SchedulePhase::Dry);
    RR_CHECK(Evaluate(RainSchedule{}, At(0, 17, 30)).phase == SchedulePhase::Dry);
}

RR_TEST(Schedule_ShapesAreSmoothAndFollowTheKind) {
    // The rain never jumps between two moments a sixth of a minute apart (a game minute is ~3 s on the road).
    for (const char* kind : {"drizzle", "steady", "shower", "storm"}) {
        const std::string spec = std::string("id=f6 start=10:00 end=12:00 int=0.9 jit=0 type=") + kind;
        const RainSchedule s = One(spec.c_str(), 11);
        double prev = Evaluate(s, At(0, 9, 0)).intensity, maxStep = 0.0, peak = 0.0;
        for (double t = At(0, 9, 0); t <= At(0, 13, 30); t += 1.0 / 6.0) {
            const double v = Evaluate(s, t).intensity;
            RR_CHECK(std::isfinite(v) && v >= 0.0 && v <= 1.0);
            maxStep = std::max(maxStep, std::fabs(v - prev));
            peak = std::max(peak, v);
            prev = v;
        }
        if (maxStep > 0.17) std::printf("    %s: step %.3f\n", kind, maxStep);
        RR_CHECK(maxStep <= 0.17);
        RR_CHECK(peak > 0.5);
    }
    // Showers and storms pour most of their rain early (Huff's first-quartile storms are the most common); steady rain spreads it.
    auto firstHalfShare = [](const char* kind) {
        double first = 0.0, all = 0.0;
        for (int d = 0; d < 40; ++d) {
            const std::string spec = std::string("id=g7 start=10:00 end=12:00 int=0.8 jit=0 type=") + kind;
            const RainSchedule s = One(spec.c_str(), static_cast<std::uint32_t>(100 + d));
            for (double t = At(0, 10, 0); t < At(0, 12, 0); t += 0.5) {
                const double v = Evaluate(s, t).intensity;
                all += v;
                if (t < At(0, 11, 0)) first += v;
            }
        }
        return first / all;
    };
    RR_CHECK(firstHalfShare("shower") > 0.6);
    RR_CHECK(firstHalfShare("storm") > 0.6);
    RR_CHECK_RANGE(firstHalfShare("steady"), 0.45, 0.6);
    // A shower rises in minutes, steady rain in tens of minutes.
    const RainEvent shower = DrawEvent(Slot("id=h8 start=10:00 end=11:00 type=shower jit=0"), 0, 1, 0);
    const RainEvent steady = DrawEvent(Slot("id=h8 start=10:00 end=13:00 type=steady jit=0"), 0, 1, 0);
    RR_CHECK(shower.up <= 8.0);
    RR_CHECK(steady.up >= 10.0);
}

RR_TEST(Schedule_PastMidnightBelongsToTheStartDay) {
    const RainSchedule s = One("id=i9 days=fri start=22:00 end=02:00 type=steady int=0.5 jit=0", 5);
    RR_CHECK(Evaluate(s, At(4, 23, 30)).phase == SchedulePhase::Raining); // Friday night
    RR_CHECK(Evaluate(s, At(5, 1, 0)).phase == SchedulePhase::Raining);   // Saturday small hours: Friday's rain
    RR_CHECK(Evaluate(s, At(5, 23, 0)).phase == SchedulePhase::Dry);      // Saturday night: none
}

RR_TEST(Schedule_OverlapTakesTheStrongerAndSkyStaysClosed) {
    RainSchedule both;
    both.enabled = true;
    both.seed = 9;
    both.slots.push_back(Slot("id=j1 start=10:00 end=12:00 type=steady int=0.3 jit=0"));
    both.slots.push_back(Slot("id=j2 start=11:00 end=11:40 type=shower int=0.9 jit=0"));
    RainSchedule a = both, b = both;
    a.slots.pop_back();
    b.slots.erase(b.slots.begin());
    for (double t = At(0, 9, 0); t < At(0, 13, 0); t += 0.25) {
        const double va = Evaluate(a, t).intensity, vb = Evaluate(b, t).intensity, v = Evaluate(both, t).intensity;
        RR_CHECK_NEAR(v, std::max(va, vb), 1e-12);
    }
    // One rain clearing while the next one's clouds come: the sky stays closed in between.
    RainSchedule chain;
    chain.enabled = true;
    chain.slots.push_back(Slot("id=k1 start=10:00 end=11:00 type=steady int=0.4 jit=0"));  // clears until 11:30
    chain.slots.push_back(Slot("id=k2 start=11:45 end=12:30 type=shower int=0.7 jit=0"));  // clouds from 11:20
    for (double t = At(0, 11, 0); t < At(0, 11, 45); t += 0.5) RR_CHECK(Evaluate(chain, t).badWeather);
}

RR_TEST(Schedule_NextRainAndItsWindow) {
    RainSchedule s = One("id=l1 days=weekdays start=17:30 end=19:00 type=shower int=0.7 jit=30", 21);
    const auto next = NextRain(s, At(0, 12, 0), true);
    RR_CHECK(next.has_value());
    if (next) {
        RR_CHECK_EQ(next->day, std::int64_t{0});
        RR_CHECK_NEAR(next->earliest, At(0, 17, 0), 1e-9);
        RR_CHECK_NEAR(next->latest, At(0, 18, 0), 1e-9);
        RR_CHECK_RANGE(next->start, next->earliest, next->latest);
        RR_CHECK(next->happens);
    }
    const auto afterFriday = NextRain(s, At(4, 21, 0), true); // Friday night: the weekend has none
    RR_CHECK(afterFriday.has_value());
    if (afterFriday) RR_CHECK_EQ(afterFriday->day, std::int64_t{7});
    // With a chance below 100 % the panel's next rain may be one that will not come; the log's only those that will.
    s.slots[0].chance = 50;
    bool sawNotHappening = false;
    for (int d = 0; d < 60; ++d) {
        const auto any = NextRain(s, At(d, 12, 0), false);
        const auto sure = NextRain(s, At(d, 12, 0), true);
        if (any && !any->happens) sawNotHappening = true;
        if (sure) RR_CHECK(sure->happens);
        if (any && sure) RR_CHECK(any->start <= sure->start);
    }
    RR_CHECK(sawNotHappening);
    RR_CHECK(!NextRain(RainSchedule{}, 0.0, false).has_value());
}

RR_TEST(Schedule_NextChangeIsTheNextEdge) {
    const RainSchedule s = One("id=m1 days=all start=17:00 end=18:00 type=shower int=0.7 jit=0", 2);
    const KindShape& sh = ShapeOf(RainKind::Shower);
    RR_CHECK_NEAR(NextChange(s, At(0, 12, 0)).value_or(-1), At(0, 17, 0) - sh.cloudsBefore, 1e-9);
    RR_CHECK_NEAR(NextChange(s, At(0, 16, 50)).value_or(-1), At(0, 17, 0), 1e-9);
    RR_CHECK_NEAR(NextChange(s, At(0, 17, 30)).value_or(-1), At(0, 18, 0), 1e-9);
    RR_CHECK_NEAR(NextChange(s, At(0, 18, 1)).value_or(-1), At(0, 18, 0) + sh.clearAfter, 1e-9);
}

RR_TEST(Schedule_NeverBreaksOnAnyInput) {
    // Random slots: the rain always a number in 0..1. Random text: parsed without a crash.
    std::uint64_t state = 12345;
    auto next = [&] {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>(state >> 33);
    };
    for (int round = 0; round < 300; ++round) {
        RainSchedule s;
        s.enabled = true;
        s.seed = next();
        const int slots = 1 + static_cast<int>(next() % 6);
        for (int i = 0; i < slots; ++i) {
            RainSlot sl;
            sl.id = MakeSlotId(next());
            sl.days = static_cast<std::uint8_t>(next() & 0x7F);
            sl.start = static_cast<int>(next() % kDayMinutes);
            sl.end = static_cast<int>(next() % kDayMinutes);
            sl.kind = static_cast<RainKind>(next() % 4);
            sl.intensity = (next() % 1001) / 1000.0;
            sl.startJitter = static_cast<int>(next() % 181);
            sl.durationJitter = static_cast<int>(next() % 181);
            sl.intensityJitter = (next() % 51) / 100.0;
            sl.chance = 1 + static_cast<int>(next() % 100);
            s.slots.push_back(sl);
        }
        for (int k = 0; k < 50; ++k) {
            const double t = (next() % (30 * kDayMinutes)) + (next() % 1000) / 1000.0;
            const ScheduleState st = Evaluate(s, t);
            RR_CHECK(std::isfinite(st.intensity) && st.intensity >= 0.0 && st.intensity <= 1.0);
            RR_CHECK(st.phase == SchedulePhase::Dry || st.badWeather);
            if (st.intensity > 0.0) RR_CHECK(st.phase == SchedulePhase::Rising || st.phase == SchedulePhase::Raining || st.phase == SchedulePhase::Falling);
        }
        RR_CHECK(ParseSchedule(SerializeSchedule(s)).warnings.empty());
        std::string junk;
        for (int c = 0; c < 200; ++c) junk.push_back(static_cast<char>(next() % 96 + 32 - (next() % 9 == 0 ? 22 : 0)));
        (void)ParseSchedule("[Slot.1]\n" + junk);
    }
}

RR_TEST(Schedule_CostOfAnEvaluation) {
    // A week of minutes with 32 slots on every day: what one evaluation costs (printed; the plugin evaluates once a frame).
    RainSchedule s;
    s.enabled = true;
    for (int i = 0; i < kMaxSlots; ++i) {
        RainSlot sl = Slot("days=all type=shower int=0.6 jit=60 djit=30 ijit=0.2 chance=70");
        sl.id = MakeSlotId(static_cast<std::uint64_t>(i));
        sl.start = (i * 45) % kDayMinutes;
        sl.end = (sl.start + 50) % kDayMinutes;
        s.slots.push_back(sl);
    }
    double sink = 0.0;
    const auto t0 = std::chrono::steady_clock::now();
    const int n = 7 * kDayMinutes;
    for (int m = 0; m < n; ++m) sink += Evaluate(s, m + 0.5).intensity;
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / n;
    std::printf("    one evaluation with %d slots: %.2f us (sum %.1f)\n", kMaxSlots, us, sink);
    RR_CHECK(us < 100.0);
    RainSchedule three = s;
    three.slots.resize(3);
    const auto t1 = std::chrono::steady_clock::now();
    for (int m = 0; m < n; ++m) sink += Evaluate(three, m + 0.5).intensity;
    const double us3 = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t1).count() / n;
    std::printf("    one evaluation with 3 slots: %.2f us\n", us3);
    RR_CHECK(us3 < 15.0);
}
