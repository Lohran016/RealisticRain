#include "test_framework.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "simulation/cabin_fog.h"

using namespace rr::sim;

namespace {

// A windshield 2.3 x 0.75 m with its two outlets at the base, and a door window with one at its front lower corner.
void Cab(CabinFog& fog) {
    const FogVent ws[2] = {{0.27, 0.0, 0.0, 1.0}, {0.73, 0.0, 0.0, 1.0}};
    fog.SetPane(0, 2.3, 0.75, ws, 2);
    const FogVent door[1] = {{0.95, 0.04, -0.45, 1.0}};
    fog.SetPane(1, 0.9, 0.7, door, 1);
}

void Run(CabinFog& fog, double seconds, double rain, bool ac, double speed = 1.0) {
    for (double t = 0.0; t < seconds; t += 1.0 / 60.0) fog.Step(1.0 / 60.0, rain, ac, speed);
}

} // namespace

// In rain with the air conditioning off the cabin's air turns damp and the glass fogs up; without rain it does not.
RR_TEST(CabinFog_FormsInRainOnly) {
    CabinFog dry;
    Cab(dry);
    Run(dry, 300.0, 0.0, false);
    RR_CHECK(dry.Dampness() < 1e-6 && dry.Mean(0) < 1e-6);

    CabinFog fog;
    Cab(fog);
    Run(fog, 20.0, 0.8, false);
    const double early = fog.Mean(0);
    RR_CHECK(early < 0.02); // nothing in the first seconds: the air is not damp enough yet
    Run(fog, 100.0, 0.8, false);
    const double two = fog.Mean(0);
    Run(fog, 180.0, 0.8, false);
    const double five = fog.Mean(0);
    std::printf("    rain 0.8, air conditioning off: dampness %.2f, windshield fog %.2f after 20 s, %.2f after 2 min, %.2f after 5 min; door %.2f\n",
                fog.Dampness(), early, two, five, fog.Mean(1));
    RR_CHECK(two > 0.25 && five > two && five > 0.6 && five <= 1.0);
    RR_CHECK(fog.Mean(1) > 0.6);
    // A pane of no size holds none.
    RR_CHECK(fog.Mean(3) == 0.0);
    // Faster with the setting: at four times the speed the same fog in about a quarter of the time.
    CabinFog quick;
    Cab(quick);
    Run(quick, 30.0, 0.8, false, 4.0);
    RR_CHECK(quick.Mean(0) > 0.2);
    // The rain stops: it goes by itself.
    Run(fog, 240.0, 0.0, false);
    RR_CHECK(fog.Mean(0) < 0.02);
}

// The air conditioning clears it from the outlets: first the fans above them, from the bottom up, the top and the far corners last.
RR_TEST(CabinFog_ClearsFromTheVents) {
    CabinFog fog;
    Cab(fog);
    Run(fog, 400.0, 0.8, false);
    const float before = fog.At(0, 0.27, 0.1);
    RR_CHECK(before > 0.6);
    Run(fog, 3.0, 0.8, true);
    const float atVent = fog.At(0, 0.27, 0.1), above = fog.At(0, 0.27, 0.9), between = fog.At(0, 0.5, 0.1), corner = fog.At(0, 0.02, 0.95);
    std::printf("    3 s of air conditioning: fog %.2f just above an outlet (%.2f before), %.2f at the top above it, %.2f between the outlets, %.2f "
                "in the top corner; blower %.2f, dampness %.2f\n",
                atVent, before, above, between, corner, fog.Blower(), fog.Dampness());
    RR_CHECK(fog.Blower() > 0.9);
    RR_CHECK(atVent < 0.5 * before);          // the jet's foot is clearing
    RR_CHECK(above > atVent + 0.15);          // from the bottom up
    RR_CHECK(corner > 0.6 && between > atVent); // the still corners have not started
    Run(fog, 9.0, 0.8, true);
    const float atVent2 = fog.At(0, 0.27, 0.1), above2 = fog.At(0, 0.27, 0.9), corner2 = fog.At(0, 0.02, 0.95);
    std::printf("    12 s: %.2f above an outlet, %.2f at the top above it, %.2f in the top corner, mean %.2f\n", atVent2, above2, corner2, fog.Mean(0));
    RR_CHECK(atVent2 < 0.05 && above2 < above && corner2 > above2);
    Run(fog, 60.0, 0.8, true);
    std::printf("    72 s: windshield mean %.3f (top corner %.3f), door mean %.3f, dampness %.2f\n", fog.Mean(0), fog.At(0, 0.02, 0.95), fog.Mean(1),
                fog.Dampness());
    RR_CHECK(fog.Mean(0) < 0.03 && fog.Mean(1) < 0.03);
    // The last of it, at the top: gone within a minute and a half.
    Run(fog, 20.0, 0.8, true);
    RR_CHECK(fog.Mean(0) < 0.005 && fog.At(0, 0.02, 0.95) < 0.04);
    // An open door window clears it too, the faster the truck goes: a fogged cabin, the air conditioning off, in the rain. How long
    // until the windshield's mean is under 0.05.
    auto airedIn = [](double open, double kmh) {
        CabinFog f;
        Cab(f);
        f.SetDampness(1.0);
        f.Settle();
        const double airing = f.AiringRate(open, kmh / 3.6);
        double t = 0.0;
        for (; t < 600.0 && f.Mean(0) >= 0.05; t += 1.0 / 60.0) f.Step(1.0 / 60.0, 0.8, false, 1.0, airing);
        return t;
    };
    const double still = airedIn(1.0, 0.0), town = airedIn(1.0, 50.0), road = airedIn(1.0, 90.0), halfRoad = airedIn(0.5, 90.0), crack = airedIn(0.15, 0.0);
    std::printf("    a door window wide open, fogged cabin, rain: clear after %.0f s standing, %.0f s at 50 km/h, %.0f s at 90 km/h; half open at 90 km/h "
                "%.0f s; 15 %% open standing %.0f s (600: never)\n",
                still, town, road, halfRoad, crack);
    RR_CHECK(still > 30.0 && still < 150.0); // slowly with the truck standing
    RR_CHECK(town < 0.5 * still && road < town && road > 5.0 && road < 30.0);
    RR_CHECK(halfRoad > road && halfRoad < still);
    RR_CHECK(crack >= 599.0); // a crack with the truck standing does not keep the rain's dampness off the glass
    CabinFog shut;
    RR_CHECK(shut.AiringRate(0.0, 30.0) == 0.0);
    // The door window clears from its front lower corner.
    CabinFog door;
    Cab(door);
    Run(door, 400.0, 0.8, false);
    Run(door, 3.0, 0.8, true);
    RR_CHECK(door.At(1, 0.9, 0.15) < door.At(1, 0.1, 0.9) - 0.2);
    // Switched off again in rain: it comes back.
    Run(fog, 200.0, 0.8, false);
    RR_CHECK(fog.Mean(0) > 0.3);
}

// A fogged door window lowered and raised again: the condensation goes down with the glass, and the part that went into the door -
// past the seal - comes back clear; it fogs up again with time.
RR_TEST(CabinFog_LoweredGlassComesBackClear) {
    CabinFog fog;
    Cab(fog);
    fog.SetDampness(1.0);
    fog.Settle();
    const float top = fog.At(1, 0.5, 0.9), low = fog.At(1, 0.5, 0.2);
    RR_CHECK(top > 0.8 && low > 0.8);
    // Lowered by half the pane: what is seen at the pane's bottom now is the glass's middle, still fogged; above the glass's top,
    // the opening.
    fog.SetGlassDrop(1, 0.5);
    for (int i = 0; i < 6; ++i) fog.Step(1.0 / 60.0, 0.8, false);
    RR_CHECK(fog.At(1, 0.5, 0.05) > 0.8 && fog.At(1, 0.5, 0.45) > 0.8 && fog.At(1, 0.5, 0.6) == 0.0f);
    // Raised: the half that was in the door is clear, the half that stayed in the cabin is as it was.
    fog.SetGlassDrop(1, 0.0);
    for (int i = 0; i < 6; ++i) fog.Step(1.0 / 60.0, 0.8, false);
    const float cameBack = fog.At(1, 0.5, 0.2), stayed = fog.At(1, 0.5, 0.9);
    std::printf("    lowered by half and raised: %.2f where the glass was in the door (%.2f before), %.2f where it stayed in the cabin (%.2f before)\n", cameBack, low,
                stayed, top);
    RR_CHECK(cameBack < 0.05 && stayed > 0.8);
    // The windshield, which does not move, is untouched; and in damp air the clear part fogs up again.
    RR_CHECK(fog.At(0, 0.5, 0.2) > 0.8);
    Run(fog, 40.0, 0.8, false);
    RR_CHECK(fog.At(1, 0.5, 0.2) > 0.5);
}

// The pane's rectangle grows (a look to a side measured more of the glass): the condensation stays where it was on the glass, it is not
// stretched with the rectangle. A door window whose lower half was wiped clear by the seal has its rectangle grown 35 cm downward: the
// line between clear and fogged glass, at 35 cm up the old rectangle, is at 70 cm up the new one.
RR_TEST(CabinFog_RemapKeepsTheCondensationOnTheGlass) {
    CabinFog fog;
    Cab(fog);
    fog.SetDampness(1.0);
    fog.Settle();
    fog.SetGlassDrop(1, 0.5);
    for (int i = 0; i < 6; ++i) fog.Step(1.0 / 60.0, 0.8, false);
    fog.SetGlassDrop(1, 0.0);
    for (int i = 0; i < 6; ++i) fog.Step(1.0 / 60.0, 0.8, false);
    RR_CHECK(fog.At(1, 0.5, 0.3) < 0.05 && fog.At(1, 0.5, 0.7) > 0.8);
    const FogVent door[1] = {{0.95, 0.04, -0.45, 1.0}};
    fog.SetPane(1, 0.9, 1.05, door, 1);
    // u' = u, v' = (1.05 v - 0.35) / 0.7
    const double a[6] = {1.0, 0.0, 0.0, 0.0, 1.05 / 0.7, -0.35 / 0.7};
    fog.Remap(1, a);
    const float below = fog.At(1, 0.5, 0.6), above = fog.At(1, 0.5, 0.75), past = fog.At(1, 0.5, 0.1);
    std::printf("    rectangle grown 35 cm down: %.2f at 63 cm, %.2f at 79 cm (the line at 70 cm), %.2f at 10 cm\n", below, above, past);
    RR_CHECK(below < 0.05 && above > 0.8 && past < 0.05);
    // The windshield's cells are untouched.
    RR_CHECK(fog.At(0, 0.5, 0.2) > 0.8);
}

// The jets: 1 at an outlet, falling along the run and to the sides, next to nothing behind the outlet.
RR_TEST(CabinFog_JetShape) {
    CabinFog fog;
    const FogVent mid[1] = {{0.5, 0.3, 0.0, 1.0}};
    fog.SetPane(0, 2.0, 1.0, mid, 1);
    const double at = fog.Jet(0, 0.5, 0.31), up = fog.Jet(0, 0.5, 0.8), side = fog.Jet(0, 0.8, 0.31), behind = fog.Jet(0, 0.5, 0.05), upSide = fog.Jet(0, 0.6, 0.8);
    std::printf("    jet: %.2f at the outlet, %.2f half a metre up, %.2f there 20 cm to the side, %.3f 60 cm beside the outlet, %.3f behind it\n", at, up,
                upSide, side, behind);
    RR_CHECK(at > 0.9 && up > 0.5 && up < at && upSide > 0.3 && upSide < up && side < 0.01 && behind < 0.01);
    // The same pane again changes nothing; a pane taken away loses its fog.
    fog.SetDampness(1.0);
    for (int i = 0; i < 600; ++i) fog.Step(1.0 / 60.0, 1.0, false);
    const double m = fog.Mean(0);
    fog.SetPane(0, 2.0, 1.0, mid, 1);
    RR_CHECK(fog.Mean(0) == m && m > 0.3);
    fog.SetPane(0, 0.0, 0.0, nullptr, 0);
    RR_CHECK(fog.Mean(0) == 0.0);
}

// The fan level (Climate AcIntensity) at its default, full speed, is the model as it was before the setting (2026-11-17): the same
// numbers as the old code gave for this run (measured on it: the copy of cabin_fog.cpp before the change, side by side with the new one,
// matched bit for bit over 580 s of every input), the blower's spin-up of the old formula exactly, and a level changed and set back
// leaves no trace.
RR_TEST(CabinFog_DefaultFanLevelIsTheModelAsItWas) {
    CabinFog fog;
    RR_CHECK(fog.FanLevel() == 1.0 && !fog.SetFanLevel(1.0));
    Cab(fog);
    Run(fog, 300.0, 0.8, false);
    RR_CHECK_NEAR(fog.Mean(0), 0.73627545327569044, 1e-12);
    RR_CHECK_NEAR(fog.Mean(1), 0.7369169108569622, 1e-12);
    RR_CHECK_NEAR(fog.Dampness(), 0.8196771056548614, 1e-12);
    Run(fog, 8.0, 0.8, true);
    RR_CHECK_NEAR(fog.Mean(0), 0.42335409168542054, 1e-12);
    RR_CHECK_NEAR(fog.Mean(1), 0.34846672707701348, 1e-12);
    RR_CHECK_NEAR(fog.Dampness(), 0.51090226634523606, 1e-12);
    RR_CHECK_NEAR(fog.Blower(), 0.99999541271504588, 1e-12);
    RR_CHECK_NEAR(fog.At(0, 0.27, 0.3), 0.08115551620721817, 1e-7);
    // The blower (the sound's level) as the old formula had it, step for step.
    CabinFog b;
    double old = 0.0;
    bool same = true;
    for (int i = 0; i < 600; ++i) {
        const bool on = (i / 150) % 2 == 0;
        b.Step(1.0 / 60.0, 0.5, on);
        const double target = on ? 1.0 : 0.0;
        old = target + (old - target) * std::exp(-(1.0 / 60.0) / (1.5 / 2.3));
        same = same && b.Blower() == old;
    }
    RR_CHECK(same);
    // Set to 0.4 and back to 1 with the panes there (their jets rebuilt twice): the same cells as a model never touched.
    CabinFog untouched, back;
    Cab(untouched);
    Cab(back);
    RR_CHECK(back.SetFanLevel(0.4) && back.SetFanLevel(1.0));
    Run(untouched, 200.0, 0.8, false);
    Run(back, 200.0, 0.8, false);
    Run(untouched, 10.0, 0.8, true);
    Run(back, 10.0, 0.8, true);
    RR_CHECK(untouched.Cells(0) == back.Cells(0) && untouched.Cells(1) == back.Cells(1) && untouched.Blower() == back.Blower());
}

// A lower fan level: a slower fan (the blower settles at the level, and glides to a new one as it spins up), jets that reach less far up
// the glass and clear more slowly, a cabin that dries more slowly - so the whole windshield clears later. The outlets' feet still clear
// (their air is dry at any speed), and with the air conditioning off the level changes nothing.
RR_TEST(CabinFog_FanLevelSetsHowFastItClears) {
    // From a cabin fogged by long rain, the rain going on, the air conditioning switched on: until the windshield's mean is under 0.05.
    auto clearIn = [](double level, double* footAt15) {
        CabinFog f;
        Cab(f);
        f.SetFanLevel(level);
        Run(f, 400.0, 0.8, false);
        double t = 0.0;
        for (; t < 900.0 && f.Mean(0) >= 0.05; t += 1.0 / 60.0) {
            f.Step(1.0 / 60.0, 0.8, true);
            if (footAt15 && std::fabs(t - 15.0) < 0.5 / 60.0) *footAt15 = f.At(0, 0.27, 0.05);
        }
        return t;
    };
    double foot = 1.0;
    const double full = clearIn(1.0, nullptr), most = clearIn(0.75, nullptr), half = clearIn(0.5, nullptr), low = clearIn(0.25, &foot);
    std::printf("    fogged windshield, rain 0.8, air conditioning on: clear (mean < 0.05) after %.1f s at full speed, %.1f s at 0.75, %.1f s at "
                "0.5, %.1f s at 0.25 (an outlet's foot %.2f after 15 s there)\n",
                full, most, half, low, foot);
    RR_CHECK(full < most && most < half && half < low);
    RR_CHECK(most < 1.5 * full && low > 1.8 * full && low < 900.0);
    RR_CHECK(foot < 0.2);
    // The jets: the same at an outlet, shorter at a lower level.
    CabinFog lo, hi;
    Cab(lo);
    Cab(hi);
    lo.SetFanLevel(0.25);
    RR_CHECK(lo.Jet(0, 0.27, 0.02) > 0.9 && std::fabs(lo.Jet(0, 0.27, 0.02) - hi.Jet(0, 0.27, 0.02)) < 0.06);
    RR_CHECK(lo.Jet(0, 0.27, 0.5) < 0.5 * hi.Jet(0, 0.27, 0.5));
    // The blower settles at the level; set lower while it runs, it glides there as it spins up; the cabin's air dries more slowly.
    CabinFog f;
    Cab(f);
    f.SetDampness(0.9);
    f.SetFanLevel(0.5);
    Run(f, 5.0, 0.8, true);
    RR_CHECK_NEAR(f.Blower(), 0.5, 0.01);
    CabinFog g;
    Cab(g);
    g.SetDampness(0.9);
    Run(g, 5.0, 0.8, true);
    RR_CHECK(f.Dampness() > g.Dampness() + 0.03);
    RR_CHECK(g.SetFanLevel(0.25));
    Run(g, 0.5, 0.8, true);
    const double gliding = g.Blower();
    Run(g, 3.0, 0.8, true);
    std::printf("    set from 1 to 0.25 while running: blower %.2f after 0.5 s, %.3f after 3.5 s; dampness after 5 s at 0.5: %.3f (full speed %.3f)\n",
                gliding, g.Blower(), f.Dampness(), g.Dampness());
    RR_CHECK(gliding > 0.4 && gliding < 0.8 && g.Blower() < 0.27 && g.Blower() > 0.25);
    // Off, the level changes nothing: the same cells, bit for bit.
    CabinFog offLow, offFull;
    Cab(offLow);
    Cab(offFull);
    offLow.SetFanLevel(0.25);
    Run(offLow, 120.0, 0.8, false);
    Run(offFull, 120.0, 0.8, false);
    RR_CHECK(offLow.Cells(0) == offFull.Cells(0) && offLow.Dampness() == offFull.Dampness() && offLow.Blower() == 0.0);
    // Held to its range.
    CabinFog h;
    h.SetFanLevel(0.0);
    RR_CHECK(h.FanLevel() == 0.05);
    h.SetFanLevel(std::nan(""));
    RR_CHECK(h.FanLevel() == 1.0);
}

// A step of every pane costs next to nothing.
RR_TEST(CabinFog_StepCost) {
    CabinFog fog;
    const FogVent v[2] = {{0.27, 0.0, 0.0, 1.0}, {0.73, 0.0, 0.0, 1.0}};
    for (int p = 0; p < kFogPanes; ++p) fog.SetPane(p, 1.5, 0.8, v, 2);
    fog.SetDampness(0.9);
    const auto t0 = std::chrono::steady_clock::now();
    const int steps = 2000;
    for (int i = 0; i < steps; ++i) fog.Step(1.0 / 60.0, 0.8, (i / 500) % 2 == 1);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / steps;
    std::printf("    one step of %d panes (%d cells): %.1f us\n", kFogPanes, kFogPanes * kFogW * kFogH, us);
    RR_CHECK(us < 400.0); // a generous bound for a loaded machine; a quiet one reads a few tens of microseconds
}
