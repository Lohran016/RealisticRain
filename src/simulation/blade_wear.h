#pragma once
// What the cabin's wear does to the windshield's blades and glass (the design notes). The game keeps one wear
// for the cabin (truck.wear.cabin: 0 new or repaired .. 1), and the wipers, their arms and the glass are the cabin's: the
// more it is worn, the more water the blades leave behind, until the truck is repaired.
//
// What a worn blade does, and how it is drawn (the numbers marked [meta] are this project's estimates, the others measured
// or published - the research note has the sources):
//  - Its rubber is nicked and rounded: more fixed lines of water (StreakDefectAt's wear: the share of the rubber's sites
//    worn; each site keeps its rank, so more wear adds lines and never moves one).
//  - Its edge no longer scrapes the film down to the ~2 um a sharp one leaves (Seiwert, Quere & Clanet 2013: an elastic
//    scraper leaves more the softer and rounder it is): a residual film of several micrometres [meta], thicker where the
//    edge pushed water (heavy rain, the bow wave).
//  - Its arm's spring and the blade's joints give: at speed the lift (~10 N at 150 km/h, growing with v^2) takes the tip off
//    the glass and leaves an unwiped band there [meta: from d ~0.5, a few centimetres].
//  - On near-dry glass (drizzle) its rubber, no longer lubricated, sticks and slips (stick-slip at ~29 Hz, chatter below
//    100 Hz): it hops, and leaves bands of unwiped glass parallel to the blade, a fan at a fixed angle step [meta]. In heavy
//    rain the water lubricates it and the chatter goes.
//  - The glass is pitted (sandblasted by road grit): a pit's receding contact angle is near 0, so it keeps a droplet after
//    every pass [meta: share of sites].
// Shared by the rain system and the unit tests (tests/test_blade_wear.cpp).

#include <algorithm>
#include <cmath>

namespace rr::sim {

struct BladeCondition {
    double damage = 0.0;      // 0..1: the cabin's wear as the blades and glass feel it
    double streakWear = 0.0;  // 0..1: share of the rubber's defect sites worn (StreakDefectAt's wear)
    double filmUm = 0.0;      // residual film a pass leaves on glass it finds near dry (um)
    double filmWetUm = 0.0;   // more of it where the edge pushed water: times WaterAhead (0..1) under the blade (um)
    double tipMissM = 0.0;    // m of the blade's tip that no longer touches the glass
    double chatter = 0.0;     // 0..1: the stick-slip's strength (the share of the sweep it skips, on dry glass)
    double pits = 0.0;        // 0..1: share of the glass's pit sites that hold a droplet after a pass
    // What the reference water's worn blades use besides (round 10, shaders/common/fxw_wear.hlsli; the classic look ignores them):
    double setStrength = 0.0; // 0..1: the rubber set to one side by its age - it does not flip at the reversal, one stroke wipes worse
    double tear = 0.0;        // 0..1: a torn piece of the lip (high wear only): a band the blade never wipes
    double clawGap = 0.0;     // 0..0.5: the low pressure between two claws - more film there (the reference water's thicker bands;
                              // the pass itself is whole: whole drops left in six rings read as lines of drops)
    double tipRestM = 0.0;    // tipMissM in two parts: the tired spring's at rest (m) ...
    double tipLiftM = 0.0;    // ... and the air's lift at speed (m), over a window of the sweep (counted once: tipRest + tipLift = tipMiss)
    // The reference water's smear (R1, fxw_wear.hlsli; the classic look keeps filmUm/filmWetUm): the residue in use and the cabin's wear
    // as the film a pass lays over a sound blade's - the user, 2026-11-17: "tá muito fraca mesmo no 1.00 ... quero que realmente fique
    // umas marcas de borrado conforme vai desgastando". The old film (1.2 um at Residue 1) never reached the 2.5 um a smear shows from.
    double smear = 0.0;       // 0..1: the residue in use (ResidueInUse) - also the contrast of the smear's bands with the cabin's damage
    double smearUm = 0.0;     // um over a sound blade's, at any water at the edge (FxSmearDeposit's filmExcessUm)
    double smearWetUm = 0.0;  // um more where the edge pushed water (FxSmearDeposit's filmWetUm)
    // The reference water's failures are the wear's alone (the user, 2026-11-17: "Pq a opção Residue deixa falhas pra trás ao invés de
    // deixar só aquele rastro branco ...? As falhas são no Wear não? Mesmo com Wear em manual no 0 ainda tem falhas no Residue"): the
    // residue is the white smear only - no rivulets at the rubber's defects, no set rubber, no droplets when its film clears.
    double defectWear = 0.0;  // 0..1: the reference water's rubber defects (rivulets): the cabin's wear alone (the classic keeps streakWear)
    double smearBeads = 1.0;  // 0..1: the share of the smear's film that breaks into droplets as it clears - the wear's share of it
};

namespace blade_wear {
inline double Smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
constexpr double kSpeedRef = 25.0;         // m/s (90 km/h): the speed at which the lift takes the full tip band
constexpr double kChatterStepRad = 0.075;  // rad between the bands a hop leaves: at ~2.5 rad/s and the ~30 Hz stick-slip
} // namespace blade_wear

// The wear the blades feel (0..1): a test's override when there is one (`overrideWear` >= 0), else the player's own value
// (Wipers.BladeWearSource = Manual: the worn look without a damaged truck), else the cabin's wear in the game.
inline double WearInUse(bool manual, double manualWear, double gameWear, double overrideWear = -1.0) {
    const double wear = overrideWear >= 0.0 ? overrideWear : (manual ? manualWear : gameWear);
    return std::clamp(std::isfinite(wear) ? wear : 0.0, 0.0, 1.0);
}

// The blades' residue (0..1): a test's override when there is one (`overrideResidue` >= 0), else the player's own value
// (Wipers.ResidueSource = Manual: Wipers.Residue), else the cabin's wear in the game as the blades feel it (BladeFromWear's curve:
// the first tenths count most) - the user, 2026-11-17: "coloca ela pra seguir o dano da cabine também". A repaired truck's blades are
// new: no residue.
inline double ResidueInUse(bool manual, double manualResidue, double gameWear, double overrideResidue = -1.0) {
    double r;
    if (overrideResidue >= 0.0) {
        r = overrideResidue;
    } else if (manual) {
        r = manualResidue;
    } else {
        const double c = std::clamp(std::isfinite(gameWear) ? gameWear : 0.0, 0.0, 1.0);
        r = 1.0 - (1.0 - c) * (1.0 - c);
    }
    return std::clamp(std::isfinite(r) ? r : 0.0, 0.0, 1.0);
}

// The reference water's smear from the residue alone: the mean film a pass lays over a sound blade's, over its two strokes, on wet glass
// (um). It lies in smooth bands of different strength, none missing (fxw_wear.hlsli FxSmearEven, FxSmearShade), and shows from 2.5 um
// and fully from 8.5 um
// (kFxSmearSeenUm, kFxSmearSeenSpan): 2.5 x smoothstep(0, 0.05, r) + 6 r + 7.5 r^8 puts the share seen right after a pass near the
// number itself up to 0.75 and lays 16 um at 1 (the record's most: full and the longest-lasting). Measured on the pass's rules in
// tests/test_fxw_wear.cpp FxwWear_TheResidueShowsByItsNumber: seen 0.095 / 0.24 / 0.50 / 0.86 / 1.00 at 0.1 / 0.25 / 0.5 / 0.75 /
// 1, shown for 0.4 / 0.85 / 1.4 / 2.1 / 3.75 s (parked in drizzle). Earlier tries of the same day: 10 x r^0.7 with the
// set rubber's stroke multiplying it (0.83 seen at 0.5 already), 3 x r^0.25 + 11.5 x r^1.6 (0.67 at 1: "pode aumentar ainda mais a
// intensidade do residue no 1.0"), 4 x r^0.3 + 16 x r^1.5 in the rubber's bands at full contrast (0.89 at 1, but stretches of the band
// missing: "uns pedaços faltando pelo dano da borracha que deveria ser algo do Wear"). The set rubber is the wear's; its stroke
// (FxSmearDir: 1 + 2 x setStrength) is still divided out of the mean.
namespace blade_wear {
constexpr double kSmearStartUm = 2.5, kSmearStartAt = 0.05; // the even band shows from the first twentieth of the slider ...
constexpr double kSmearLinearUm = 6.0;                      // ... grows with the number over the span it shows in ...
constexpr double kSmearTopUm = 7.5, kSmearTopExp = 8.0;     // ... and the top of the slider thickens it to last longer
constexpr double kSmearAnyWater = 0.75;                     // its share laid at any water at the edge (FxSmearDeposit's filmExcessUm)
constexpr double kSmearPushed = 0.3;                        // ... and per unit of the edge's water (filmWetUm; the mean edge ~0.8)
constexpr double kWearFilmMeanUm = 5.0 + 0.8 * 10.0;        // the cabin's film at d^1.5 = 1, at the mean edge (for smearBeads)
inline double SmearMeanUm(double residue) {
    const double r = std::clamp(residue, 0.0, 1.0);
    return kSmearStartUm * Smoothstep(0.0, kSmearStartAt, r) + kSmearLinearUm * r + kSmearTopUm * std::pow(r, kSmearTopExp);
}
} // namespace blade_wear

// `residue`: the blades' residue in use (ResidueInUse: 0 new .. 1 worn); `cabinWear`: the wear in use (WearInUse); `speedMs`: the
// truck's speed.
inline BladeCondition BladeFromWear(double residue, double cabinWear, double speedMs) {
    using blade_wear::Smoothstep;
    BladeCondition b;
    const double base = std::clamp(residue, 0.0, 1.0);
    const double c = std::clamp(std::isfinite(cabinWear) ? cabinWear : 0.0, 0.0, 1.0);
    // A few percent of wear is common, half is a wreck: the first tenths count most [meta].
    const double d = 1.0 - (1.0 - c) * (1.0 - c);
    b.damage = d;
    b.streakWear = base + (1.0 - base) * d;
    const double d15 = d * std::sqrt(d);
    b.filmUm = 0.3 + 1.2 * base + 5.0 * d15;
    b.filmWetUm = 10.0 * d15;
    // The tip band: some at rest (the arm's spring gave), the rest with the lift, v^2 up to 1.5 times the reference.
    const double v = std::max(0.0, std::isfinite(speedMs) ? std::abs(speedMs) : 0.0) / blade_wear::kSpeedRef;
    const double tip = Smoothstep(0.45, 1.0, d);
    b.tipRestM = tip * 0.015;
    b.tipLiftM = tip * 0.035 * std::min(v * v, 1.5);
    b.tipMissM = b.tipRestM + b.tipLiftM;
    b.chatter = Smoothstep(0.25, 0.75, d);
    b.pits = 0.2 * Smoothstep(0.3, 1.0, d);
    // (the blades' age weighs in through streakWear; a torn piece and the claws' low pressure come with the cabin's wear [meta])
    // (the reference water's rubber defects and set rubber: the wear's alone since 2026-11-17 - the residue is the white smear)
    b.defectWear = d;
    b.setStrength = Smoothstep(0.15, 0.8, d);
    b.tear = Smoothstep(0.7, 1.0, d);
    b.clawGap = 0.5 * Smoothstep(0.4, 1.0, d);
    // The reference water's smear: the residue's own film and the cabin's (the classic look's 5 and 10 um at full wear).
    b.smear = base;
    const double perStroke = blade_wear::SmearMeanUm(base) / (1.0 + b.setStrength); // (FxSmearDir's mean over the two strokes)
    b.smearUm = blade_wear::kSmearAnyWater * perStroke + 5.0 * d15;
    b.smearWetUm = blade_wear::kSmearPushed * perStroke + 10.0 * d15;
    // (the droplets the film breaks into: the wear's share of it - the residue's own film clears without beading)
    const double residueFilm = (blade_wear::kSmearAnyWater + 0.8 * blade_wear::kSmearPushed) * blade_wear::SmearMeanUm(base);
    const double wearFilm = blade_wear::kWearFilmMeanUm * d15;
    b.smearBeads = residueFilm + wearFilm > 0.0 ? wearFilm / (residueFilm + wearFilm) : 1.0;
    return b;
}

} // namespace rr::sim
