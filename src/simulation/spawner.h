#pragma once
// Turns the rain impact statistics into concrete deposits on the glass for one frame:
//  - particle drops (Poisson count, flux-weighted sizes, splash fragmentation at speed)
//  - water that exceeds the particle budget, and splash remnants, become film / micro-droplet deposition rates
// Positions follow a slowly drifting density field (rain bands, gusts) and the shielding of the cab roof/sun visor
// for steep rain, so the pattern is never uniform and never repeats.

#include <cstdint>
#include <vector>

#include "common/sim_shared.hlsli"
#include "simulation/rain_model.h"
#include "utils/random.h"

namespace rr::sim {

struct SpawnParams {
    double glassWidth = 2.4;
    double glassHeight = 1.0;
    double densityScale = 1.0;      // user "Drop Density"
    double sizeScale = 1.0;         // user "Drop Size" (linear)
    double microScale = 1.0;        // user "Small Droplets"
    double accumulation = 1.0;      // user "Water Accumulation"
    double particleBudget = 2500.0; // max particle drops per second (quality)
    double minParticleVolume = 0.05;// uL: smaller deposits go to the micro layer
    double contactAngle = 0.864;    // rad, the glass's equilibrium contact angle
    double impactMarks = 1.0;       // 0: every drop lands as the same round cap .. 1: with the shape or sheet its impact left
    double coverFactor = 0.0;       // 0 open sky .. 1 fully covered
    double rainSteepness = 1.0;     // |vertical component| of the relative rain direction (1 = falling straight down)
    double time = 0.0;
    // A second source on the same frame (a passing vehicle's spray, src/simulation/spray_model.h): its records go after the
    // ones already there and its rates add to the frame's statistics. nearSide: the side it comes from (-1 left, +1 right,
    // 0 none), where more of it lands (up to 3 times the far edge's).
    bool append = false;
    double nearSide = 0.0;
    // "One water" (the design notes, stage I): the sheet a hard impact leaves holds its own water - the record's
    // volume is that water, and nothing of it goes to the pane's film. False: the sheet is a picture, its record's volume the whole
    // remnant (what a blade that wipes it carries on), and its water is spread over the pane's film, as until 2026-11-15.
    bool sheetsHoldWater = false;
    // The frame's rates only - no record (2026-11-17, performance): a pane whose water is the reference look's draws none of these
    // records (src/graphics/fx_water.*; only the classic simulation takes them). The rates set before the records' loop come out the
    // same; the film's share of the sheets the loop would lay (sheetsHoldWater false) is left out - a value only the classic look reads.
    // The records' count is still drawn and handed back (SpawnFrameStats::skipped): the dry glass's rest wakes on it as on the records.
    bool statsOnly = false;
};

struct SpawnFrameStats {
    std::uint32_t particles = 0;     // records emitted this frame
    double expectedImpacts = 0.0;    // expected particle impacts this frame before the budget
    double filmDepositUmPerSec = 0.0;
    // Of it, what drops striking the glass bring (um per second): the rain over the particle budget and the water of the impacts'
    // sheets - the rest is mist. Where the water sheet takes this film it churns its surface as the joined drops do.
    double filmImpactUmPerSec = 0.0;
    double microDepositPerSec = 0.0; // micro-droplet coverage fraction per second
    double splashFraction = 0.0;
    double arrivalUmPerSec = 0.0;    // the water the rain brings to the glass (um of film per second)
    std::uint32_t skipped = 0;       // records drawn but not made (SpawnParams::statsOnly)
};

// Probability density (relative, 0..1) of impacts at glass position (u, v) - exposed for tests.
double ImpactDensity(double u, double v, const SpawnParams& p);

void GenerateImpacts(const ImpactStats& stats, double dt, const SpawnParams& params, Pcg32& rng, std::vector<hlsl::SpawnRecord>& out,
                     SpawnFrameStats& frameStats);

} // namespace rr::sim
