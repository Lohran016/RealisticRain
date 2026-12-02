#pragma once
// Condensation on the inside of the cabin's glass, and the air conditioning that clears it.
//
// In rain the cabin's air turns damp (wet clothes, breath, the outside air at saturation) while the glass is cooled from outside:
// with the air conditioning off the glass fogs up on the inside. The air conditioning dries the air and blows it on the glass from
// the vents by it: the condensation goes first in the jets - a fan above each outlet, from the bottom up - and everywhere else as
// the cabin's air dries. It is on the INSIDE of the glass: the rain's drops and the wiper blades, outside, do nothing to it.
//
// No fluid is solved. The cabin's air is one number (how damp it is, 0..1) and each pane has a small grid of how much condensation
// lies on it (0..1); the jets are closed forms of the distance from their outlets. A step of all panes is a few thousand cells.

#include <array>
#include <vector>

namespace rr::sim {

inline constexpr int kFogW = 48; // cells across a pane, from its left edge
inline constexpr int kFogH = 24; // cells up a pane, from its bottom
inline constexpr int kFogPanes = 11; // every pane slot (sim::kPaneSlots), the salon windows of 2026-11-12 included

struct CabinFogParams {
    double dampRiseS = 90.0;   // s: the cabin's air turns damp in rain with the air conditioning off (63 % of the way)
    double dampBase = 0.45;    // how damp it gets in the lightest rain...
    double dampPerRain = 0.5;  // ...and how much more per unit of the rain's intensity (a drizzle of 0.2: 0.55, a storm: 0.95)
    double dampFallAcS = 16.0; // s: the air conditioning dries it
    double dampFallDryS = 40.0; // s: without rain it dries by itself
    // An open door window airs the cabin: the outside air through it carries the dampness off and dries the glass it passes. How fast
    // is the caller's `airing` (1/s): the window's open share times AiringRate of the truck's speed.
    double airingStill = 1.0 / 22.0; // 1/s: a window wide open with the truck standing (the wind and the cabin's own draught)
    double airingPerMs = 1.0 / 150.0; // 1/s more per m/s of the truck's speed: at 50 km/h the air of the cabin is changed every 7 s,
                                      // at 90 km/h every 5 s
    double airingOnGlass = 0.8;       // of that rate, how fast the moving air dries the glass itself, damp cabin or not
    double onset = 0.30;       // dampness from which the glass starts to fog
    double formS = 10.0;       // s: condensation grows toward what the air's dampness gives
    double stillClearS = 11.0; // s: it evaporates into dry, still air at mid height (the dry air comes from the dashboard and rises
                               // along the glass: 1.4 times as fast at the pane's bottom, 0.6 times at its top)
    double jetClearS = 1.2;    // s: it evaporates at a jet's outlet
    double blowerS = 1.5;      // s: the blower spins up and down
    double jetReach = 1.1;     // m: a jet's strength falls to 1/e this far up the glass
    double jetSpread = 0.38;   // a jet's half width grows by this much per metre from its outlet...
    double jetWidth = 0.12;    // ...from this half width at the outlet (m)
    // The blower's speed the player sets (SetFanLevel, Climate AcIntensity: a share of its full speed, 1 by default - the times above
    // are those of the fan at full speed, as the model always ran before the setting of 2026-11-17). The outlets blow that share of the
    // full flow; their air is dry at any speed (an outlet's foot still clears), but a slower jet carries less far up the glass, and
    // moving air takes up water more slowly the slower it moves.
    double reachPerFlow = 1.0; // a jet's reach goes as the flow to this power (a jet carries as far as its speed: a slow fan clears
                               // patches by the outlets)
    double dryPerFlow = 0.8;   // a jet's evaporation and the cabin's drying go as the flow to this power (turbulent transfer)
};

// An outlet by a pane: where it is on the pane and which way it blows along it, in fractions of the pane (x from the left edge to
// the right, y from the bottom to the top).
struct FogVent {
    double x = 0.5, y = 0.0;
    double dirX = 0.0, dirY = 1.0;
};

class CabinFog {
  public:
    explicit CabinFog(CabinFogParams p = {});
    void Reset();
    // A pane's size (m) and its outlets; a pane of no size holds no condensation.
    void SetPane(int pane, double width, double height, const FogVent* vents, int count);
    // A door window's glass lowered by this share of the pane's height (0: closed). The cells are the glass's own - row 0 its
    // bottom edge -, so the condensation goes down with the glass; what goes under the pane's bottom, past the seal and into the
    // door, is wiped off: raised again, that part of the glass comes back clear.
    // `from`, `to`: the stretch of the pane's width (fractions of it) whose glass goes down - the rest of the pane is glass that
    // stands (a vent window beside the glass that opens: its condensation stays where it is, and nothing of it is wiped).
    void SetGlassDrop(int pane, double share, double from = 0.0, double to = 1.0);
    double GlassDrop(int pane) const { return pane >= 0 && pane < kFogPanes ? panes_[pane].drop : 0.0; }
    // The pane's rectangle moved or grew (the glass measured further, the panes rebuilt): its condensation stays on the glass. a maps a
    // cell's place on the new rectangle (u across 0..1 from its left edge, v up 0..1 from its bottom) onto the old one: u' = a[0] u +
    // a[1] v + a[2], v' = a[3] u + a[4] v + a[5]; the cells are sampled there (bilinear; past the old rectangle its edge carried on).
    // Without it the cells stretched with the rectangle: the condensation's clouds slid and thinned on the glass each time a look to
    // a side measured more of it ("a condensação muda de intensidade conforme mexe a câmera", the user, 2026-11-13).
    void Remap(int pane, const double a[6]);
    // One step: dt (s), the rain's intensity (0..1; under 0.02 it does not rain), the air conditioning's switch (its blower runs at
    // the level set: SetFanLevel), how fast the air and the condensation move (1: the parameters' times; 2: the glass fogs up and
    // clears twice as fast - the blower spins up as ever), and how fast the open windows change the cabin's air (1/s; 0: closed -
    // see AiringRate).
    void Step(double dt, double rain, bool acOn, double speed = 1.0, double airing = 0.0);
    // The airing of the door windows: their open share (0 closed .. 1 one of them wide open; two may add up to 2) and the truck's
    // speed (m/s) - slow with the truck standing, the faster the more air goes by.
    double AiringRate(double openShare, double truckSpeed) const;
    // The blower's speed the player sets, a share of its full speed (Climate AcIntensity, 0.25..1; 1 by default; held to 0.05..1).
    // The fan changes speed to it as it spins up (blowerS); the jets' reach, their evaporation and the cabin's drying follow its flow
    // (reachPerFlow, dryPerFlow). The jets are rebuilt when it changes. Returns whether it changed.
    bool SetFanLevel(double level);
    double FanLevel() const { return levelSet_; }
    // Every pane's condensation as the air's dampness and the jets give it after a long while (for tests: no waiting).
    void Settle();
    // The air dry and the glass clear; the blower keeps its speed.
    void Clear();
    // Any condensation on any pane.
    bool Any() const { return any_; }

    double Dampness() const { return damp_; }  // the cabin's air, 0 dry .. 1
    // The fan's speed, 0..1 of its full speed: how far it has spun up times the level it runs at (the sound's level: its pitch and
    // its loudness). It settles at the level set (SetFanLevel) with the air conditioning on, at 0 with it off.
    double Blower() const { return blower_ * level_; }
    // The condensation of a pane's glass: kFogW x kFogH cells, row 0 at the glass's bottom edge (the pane's bottom while closed).
    const std::array<float, kFogW * kFogH>& Cells(int pane) const { return fog_[pane]; }
    double Mean(int pane) const { return pane >= 0 && pane < kFogPanes ? mean_[pane] : 0.0; }
    float At(int pane, double fx, double fy) const; // what lies at that place of the pane (fractions of it): the nearest cell of the
                                                    // glass there, none above a lowered glass's top
    // A jet's strength at a point of the pane, 0..1 (1 at an outlet), with the blower spun up to the level set (its reach is that
    // level's flow's).
    double Jet(int pane, double fx, double fy) const;
    // For tests: the air's dampness set outright.
    void SetDampness(double d) { damp_ = d < 0.0 ? 0.0 : (d > 1.0 ? 1.0 : d); }

  private:
    struct Pane {
        double width = 0.0, height = 0.0;
        double drop = 0.0; // the glass lowered by this share of the pane's height
        int dropFrom = 0, dropTo = kFogW; // the columns of the glass that goes down (SetGlassDrop)
        std::vector<FogVent> vents;
        std::array<float, kFogW * kFogH> jet{}; // the jets' strength per cell (blower spun up, at the level set)
    };
    void BuildJet(Pane& p) const;
    double FromAir() const;
    void Count();

    CabinFogParams p_;
    double damp_ = 0.0, blower_ = 0.0; // blower_: how far the fan has spun up, 0 standing .. 1 at the level it runs at
    double level_ = 1.0, levelSet_ = 1.0; // the level the fan runs at now (it follows the one set) and the one set
    std::array<Pane, kFogPanes> panes_;
    std::array<std::array<float, kFogW * kFogH>, kFogPanes> fog_{};
    std::array<double, kFogPanes> mean_{}; // of each pane's cells, as the last step left them
    bool any_ = false;
};

} // namespace rr::sim
