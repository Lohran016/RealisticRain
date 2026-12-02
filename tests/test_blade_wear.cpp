#include "test_framework.h"

#include "common/streaks.hlsli"
#include "simulation/blade_wear.h"

using namespace rr;
using sim::BladeCondition;
using sim::BladeFromWear;

namespace {

constexpr int kBladeSites = 135; // a 0.54 m blade in 4 mm sites (DAF XF, measured on the game's blades)

int NicksOnPass(std::uint32_t arm, std::uint32_t dir, float wear, std::uint32_t truck) {
    int n = 0;
    for (int c = 0; c < kBladeSites; ++c) n += hlsl::StreakDefectAt(arm, c, 9u, dir, wear, truck).kind == 1.0f ? 1 : 0;
    return n;
}

} // namespace

RR_TEST(BladeWear_RepairedTruckKeepsOnlyTheBladesAge) {
    // Wear 0 (a new or repaired cabin): what Wipers.Residue alone gave before the cabin's wear counted.
    for (double residue : {0.0, 0.25, 0.5, 1.0}) {
        const BladeCondition b = BladeFromWear(residue, 0.0, 25.0);
        RR_CHECK_NEAR(b.damage, 0.0, 1e-12);
        RR_CHECK_NEAR(b.streakWear, residue, 1e-12);
        RR_CHECK_NEAR(b.filmUm, 0.3 + 1.2 * residue, 1e-12);
        RR_CHECK_NEAR(b.filmWetUm, 0.0, 1e-12);
        RR_CHECK_NEAR(b.tipMissM, 0.0, 1e-12);
        RR_CHECK_NEAR(b.chatter, 0.0, 1e-12);
        RR_CHECK_NEAR(b.pits, 0.0, 1e-12);
    }
}

RR_TEST(BladeWear_EverythingGrowsWithTheCabinsWear) {
    BladeCondition last = BladeFromWear(0.5, 0.0, 20.0);
    for (int i = 1; i <= 100; ++i) {
        const BladeCondition b = BladeFromWear(0.5, i / 100.0, 20.0);
        RR_CHECK(b.damage >= last.damage);
        RR_CHECK(b.streakWear >= last.streakWear);
        RR_CHECK(b.filmUm >= last.filmUm);
        RR_CHECK(b.filmWetUm >= last.filmWetUm);
        RR_CHECK(b.tipMissM >= last.tipMissM);
        RR_CHECK(b.chatter >= last.chatter);
        RR_CHECK(b.pits >= last.pits);
        last = b;
    }
    RR_CHECK_NEAR(last.damage, 1.0, 1e-12);
    RR_CHECK_NEAR(last.streakWear, 1.0, 1e-12);
    // The first tenths count most: 10 % of wear is about a fifth of the damage.
    RR_CHECK_NEAR(BladeFromWear(0.5, 0.1, 0.0).damage, 0.19, 1e-9);
}

RR_TEST(BladeWear_InputsOutOfRangeAreClamped) {
    const BladeCondition hi = BladeFromWear(2.0, 5.0, 1e9);
    RR_CHECK_NEAR(hi.damage, 1.0, 1e-12);
    RR_CHECK(hi.tipMissM <= 0.015 + 0.035 * 1.5 + 1e-12);
    const BladeCondition nan = BladeFromWear(0.5, std::nan(""), std::nan(""));
    RR_CHECK_NEAR(nan.damage, 0.0, 1e-12);
    RR_CHECK_NEAR(nan.tipMissM, 0.0, 1e-12);
    const BladeCondition reverse = BladeFromWear(0.5, 1.0, -25.0); // reversing: the air still lifts the blade
    RR_CHECK_NEAR(reverse.tipMissM, BladeFromWear(0.5, 1.0, 25.0).tipMissM, 1e-12);
}

RR_TEST(BladeWear_TheTipLiftsOnlyOnABadlyWornArmAndMoreAtSpeed) {
    RR_CHECK_NEAR(BladeFromWear(0.5, 0.2, 33.0).tipMissM, 0.0, 1e-12); // 20 % of wear: the arm still holds
    const double rest = BladeFromWear(0.5, 1.0, 0.0).tipMissM, cruise = BladeFromWear(0.5, 1.0, 25.0).tipMissM;
    RR_CHECK_NEAR(rest, 0.015, 1e-9);
    RR_CHECK_NEAR(cruise, 0.05, 1e-9);
    RR_CHECK(BladeFromWear(0.5, 1.0, 33.0).tipMissM > cruise);
}

RR_TEST(BladeWear_TheFilmStaysBelowWhereItBeadsUp) {
    // fields.hlsl beads a film up past 12 um (field1.x in drizzle): a worn blade's film on near-dry glass must stay below it,
    // or every pass would sow drops.
    const BladeCondition b = BladeFromWear(1.0, 1.0, 0.0);
    RR_CHECK(b.filmUm < 12.0);
    RR_CHECK(b.filmUm + b.filmWetUm > 12.0); // in a bow wave it may (heavy rain feeds the film past 12 um anyway)
}

RR_TEST(BladeWear_MoreWearAddsLinesAndMovesNone) {
    // The lines the blade leaves as the wear grows: each nick found at a lower wear is still there, at the same place.
    for (std::uint32_t truck = 1; truck < 30; ++truck) {
        int last = 0;
        for (double wear : {0.0, 0.1, 0.25, 0.5, 1.0}) {
            const float w = static_cast<float>(BladeFromWear(0.5, wear, 0.0).streakWear);
            const int n = NicksOnPass(0u, 1u, w, truck) + NicksOnPass(0u, 0u, w, truck);
            RR_CHECK(n >= last);
            last = n;
        }
        for (int c = 0; c < kBladeSites; ++c) {
            const hlsl::BladeDefect lo = hlsl::StreakDefectAt(1u, c, 4u, 1u, 0.5f, truck);
            const hlsl::BladeDefect hi = hlsl::StreakDefectAt(1u, c, 4u, 1u, 1.0f, truck);
            if (lo.kind == 1.0f) {
                RR_CHECK(hi.kind == 1.0f);
                RR_CHECK_NEAR(hi.s, lo.s, 1e-9);
            }
        }
    }
    // Over many trucks, a worn-out cabin's blades leave several times the lines of a repaired one (Residue 0.5).
    int repaired = 0, worn = 0;
    for (std::uint32_t truck = 1; truck < 200; ++truck) {
        repaired += NicksOnPass(0u, 1u, static_cast<float>(BladeFromWear(0.5, 0.0, 0.0).streakWear), truck);
        worn += NicksOnPass(0u, 1u, static_cast<float>(BladeFromWear(0.5, 0.5, 0.0).streakWear), truck);
    }
    RR_CHECK(worn > 2 * repaired);
}

RR_TEST(BladeWear_ChatterOnlyOnDryGlass) {
    // Over a stroke's sweep: the share of the glass the hops leave unwiped, on dry glass and in a bow wave.
    auto skipped = [](float chatter, float water, std::uint32_t dir) {
        double sum = 0.0;
        int n = 0;
        for (float ang = -1.5f; ang <= 1.5f; ang += 0.0005f)
            for (float rad = 0.2f; rad <= 0.7f; rad += 0.05f, ++n) sum += hlsl::ChatterSkip(ang, rad, 0u, 3u, dir, chatter, water, 77u);
        return sum / n;
    };
    RR_CHECK_NEAR(skipped(0.0f, 0.0f, 0u) + skipped(0.0f, 0.0f, 1u), 0.0, 1e-12);
    const double dry = skipped(1.0f, 0.0f, 0u) + skipped(1.0f, 0.0f, 1u);
    RR_CHECK(dry > 0.05);
    RR_CHECK(dry < 0.6);
    RR_CHECK_NEAR(skipped(1.0f, 0.8f, 0u) + skipped(1.0f, 0.8f, 1u), 0.0, 1e-12); // wet: lubricated, no hops
    // Below 0.7 only one stroke direction hops (rubber set to one side).
    const double a = skipped(0.5f, 0.0f, 0u), b = skipped(0.5f, 0.0f, 1u);
    RR_CHECK((a == 0.0) != (b == 0.0));
}

RR_TEST(BladeWear_PitsStayPutAndGrowInNumber) {
    int few = 0, many = 0;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x) {
            const hlsl::GlassPit lo = hlsl::PitAt(x, y, 0.05f, 5u);
            const hlsl::GlassPit hi = hlsl::PitAt(x, y, 0.2f, 5u);
            if (lo.radius > 0.0f) {
                ++few;
                RR_CHECK(hi.radius == lo.radius);
                RR_CHECK_NEAR(hi.pos.x, lo.pos.x, 1e-9);
                RR_CHECK_NEAR(hi.pos.y, lo.pos.y, 1e-9);
                // inside its own cell
                RR_CHECK(lo.pos.x >= x * hlsl::kPitCell && lo.pos.x < (x + 1) * hlsl::kPitCell);
                RR_CHECK(lo.radius >= 0.15e-3f && lo.radius <= 0.6e-3f + 1e-9f);
            }
            if (hi.radius > 0.0f) ++many;
        }
    RR_CHECK_NEAR(few / 40000.0, 0.05, 0.01);
    RR_CHECK_NEAR(many / 40000.0, 0.2, 0.01);
}

RR_TEST(BladeWear_ThePlayersOwnWearStandsInForTheCabins) {
    // Wipers.BladeWearSource: with Game the cabin's wear counts, with Manual the player's own value whatever the truck's
    // condition; a test's override goes before both.
    RR_CHECK_NEAR(sim::WearInUse(false, 0.8, 0.12), 0.12, 1e-12);
    RR_CHECK_NEAR(sim::WearInUse(true, 0.8, 0.12), 0.8, 1e-12);
    RR_CHECK_NEAR(sim::WearInUse(true, 0.0, 0.5), 0.0, 1e-12); // a damaged truck with blades set to new
    RR_CHECK_NEAR(sim::WearInUse(true, 0.8, 0.12, 0.3), 0.3, 1e-12);
    RR_CHECK_NEAR(sim::WearInUse(false, 0.8, 0.12, 0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(sim::WearInUse(true, 1.7, 0.0), 1.0, 1e-12);
    RR_CHECK_NEAR(sim::WearInUse(true, -0.2, 0.4), 0.0, 1e-12);
    RR_CHECK_NEAR(sim::WearInUse(false, 0.5, std::nan("")), 0.0, 1e-12);
    // The manual value gives the blades what the same wear of the cabin gives.
    const BladeCondition own = BladeFromWear(0.5, sim::WearInUse(true, 0.6, 0.0), 20.0), cabin = BladeFromWear(0.5, sim::WearInUse(false, 0.0, 0.6), 20.0);
    RR_CHECK_NEAR(own.damage, cabin.damage, 1e-12);
    RR_CHECK_NEAR(own.filmUm, cabin.filmUm, 1e-12);
    RR_CHECK_NEAR(own.chatter, cabin.chatter, 1e-12);
}

RR_TEST(BladeWear_TheResidueFollowsTheCabinOrThePlayer) {
    // Wipers.ResidueSource (the user, 2026-11-17: "coloca ela pra seguir o dano da cabine também"): with Game the cabin's wear as the
    // blades feel it (the first tenths count most), none on a repaired truck; with Manual Wipers.Residue whatever the truck's state; a
    // test's override before both.
    RR_CHECK_NEAR(sim::ResidueInUse(false, 0.8, 0.0), 0.0, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(false, 0.8, 0.1), 0.19, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(false, 0.8, 0.5), 0.75, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(false, 0.0, 1.0), 1.0, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(true, 0.8, 0.5), 0.8, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(true, 0.0, 1.0), 0.0, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(false, 0.8, 0.5, 0.3), 0.3, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(true, 1.7, 0.0), 1.0, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(false, 0.5, std::nan("")), 0.0, 1e-12);
    RR_CHECK_NEAR(sim::ResidueInUse(true, std::nan(""), 0.4), 0.0, 1e-12);
    // The game's residue grows with the cabin's wear, never back.
    double last = -1.0;
    for (int i = 0; i <= 100; ++i) {
        const double r = sim::ResidueInUse(false, 0.0, i / 100.0);
        RR_CHECK(r >= last);
        last = r;
    }
}

RR_TEST(BladeWear_TheResidueIsTheSmear) {
    // The reference water's smear: none at Residue 0 (and a repaired cabin); the mean film over the two strokes on wet glass (the edge's
    // water ~0.8) is SmearMeanUm - above the 2.5 um a smear shows from by 0.05, 16 um at 1 (the record's most) - and grows with every
    // step of the number: the old film (1.2 um at Residue 1) never showed ("tá muito fraca mesmo no 1.00").
    RR_CHECK_NEAR(BladeFromWear(0.0, 0.0, 0.0).smearUm + BladeFromWear(0.0, 0.0, 0.0).smearWetUm, 0.0, 1e-12);
    const auto meanFilm = [](const BladeCondition& b) { return (b.smearUm + 0.8 * b.smearWetUm) * (1.0 + b.setStrength); };
    RR_CHECK_NEAR(meanFilm(BladeFromWear(1.0, 0.0, 0.0)), 0.99 * 16.0, 1e-9);
    RR_CHECK(meanFilm(BladeFromWear(0.25, 0.0, 0.0)) > 3.0);
    BladeCondition last = BladeFromWear(0.0, 0.0, 0.0);
    for (int i = 1; i <= 100; ++i) {
        const BladeCondition b = BladeFromWear(i / 100.0, 0.0, 0.0);
        RR_CHECK(meanFilm(b) > meanFilm(last));
        RR_CHECK_NEAR(b.smear, i / 100.0, 1e-12);
        last = b;
    }
    // The cabin's wear adds its own film on top, as before (the classic look's numbers untouched).
    RR_CHECK(meanFilm(BladeFromWear(0.5, 1.0, 0.0)) > meanFilm(BladeFromWear(0.5, 0.0, 0.0)) + 4.0);
    RR_CHECK_NEAR(BladeFromWear(0.0, 1.0, 0.0).smearUm, 5.0, 1e-9);
    RR_CHECK_NEAR(BladeFromWear(1.0, 0.0, 0.0).filmUm, 1.5, 1e-12);
}

RR_TEST(BladeWear_TheResidueLeavesNoFailures) {
    // The user, 2026-11-17: "Pq a opção Residue deixa falhas pra trás ao invés de deixar só aquele rastro branco ...? As falhas são no
    // Wear não? Mesmo com Wear em manual no 0 ainda tem falhas no Residue". On the reference water the residue is the white smear alone:
    // with no wear, no rubber defects (rivulets), no set rubber, no chatter, tip, tear or pits, and its film clears without beading.
    for (int i = 0; i <= 20; ++i) {
        const BladeCondition b = BladeFromWear(i / 20.0, 0.0, 25.0);
        RR_CHECK_NEAR(b.defectWear + b.setStrength + b.chatter + b.tipMissM + b.tear + b.pits + b.clawGap, 0.0, 1e-12);
        if (i > 0) RR_CHECK_NEAR(b.smearBeads, 0.0, 1e-12);
    }
    // The wear's failures follow the wear alone, whatever the residue.
    for (double residue : {0.0, 0.5, 1.0}) {
        const BladeCondition b = BladeFromWear(residue, 0.4, 0.0);
        RR_CHECK_NEAR(b.defectWear, BladeFromWear(0.0, 0.4, 0.0).defectWear, 1e-12);
        RR_CHECK_NEAR(b.setStrength, BladeFromWear(0.0, 0.4, 0.0).setStrength, 1e-12);
    }
    // The film beads by the wear's share of it: all of it with no residue, less the more residue there is.
    RR_CHECK_NEAR(BladeFromWear(0.0, 0.5, 0.0).smearBeads, 1.0, 1e-12);
    RR_CHECK(BladeFromWear(0.5, 0.5, 0.0).smearBeads > 0.0 && BladeFromWear(0.5, 0.5, 0.0).smearBeads < 1.0);
    RR_CHECK(BladeFromWear(1.0, 0.5, 0.0).smearBeads < BladeFromWear(0.5, 0.5, 0.0).smearBeads);
    // (the classic look keeps its own lines from the residue: streakWear unchanged)
    RR_CHECK_NEAR(BladeFromWear(0.5, 0.0, 0.0).streakWear, 0.5, 1e-12);
}
