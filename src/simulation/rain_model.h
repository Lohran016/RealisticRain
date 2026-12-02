#pragma once
// Meteorological rain model used to generate impacts on the windshield.
//
//  intensity (UI 0..1) -> rain rate R [mm/h] -> drop size distribution N(D) (Marshall-Palmer)
//  -> per-diameter terminal velocity v_t(D) -> velocity of the drops relative to the moving glass
//  -> impact flux on the glass [drops / (m^2 s)] and water volume flux [m/s]
//
// Units: diameters D in millimetres, volumes in microlitres (1 uL = 1 mm^3), velocities in m/s.

#include <array>
#include <cstdint>

#include "utils/vec.h"

namespace rr::sim {

// 0 -> 0 mm/h, 0.10 drizzle 0.5, 0.30 light 2.5, 0.50 moderate 7.5, 0.75 heavy 20, 1.0 storm 60 (log-linear between anchors).
double RainRateFromIntensity(double intensity01);
double IntensityFromRainRate(double rainRateMmH);

struct DropSizeDistribution {
    double n0 = 8000.0; // m^-3 mm^-1
    double lambda = 0.0; // mm^-1
};

// Marshall & Palmer (1948): N(D) = 8000 exp(-4.1 R^-0.21 D).
DropSizeDistribution MarshallPalmer(double rainRateMmH);

// Size distribution used by the simulation: Marshall-Palmer for rain, blending into the Joss et al. (1969) drizzle
// distribution (N0 = 30000, lambda = 5.7 R^-0.21) below 2.5 mm/h. Drizzle has many more tiny drops than M-P predicts,
// which is what mists a windshield over within half a minute.
DropSizeDistribution RainDropSizeDistribution(double rainRateMmH);

// Atlas, Srivastava & Sekhon (1973) fit: v_t = 9.65 - 10.3 exp(-0.6 D), clamped at 0 for tiny drops.
double TerminalVelocity(double diameterMm);

double DropVolumeUl(double diameterMm); // pi/6 D^3
double DiameterFromVolumeUl(double volumeUl);

// Number of drops per m^3 of air with diameter in [d0, d1].
double ConcentrationBetween(const DropSizeDistribution& dsd, double d0, double d1);

// Inverse-CDF sample of the exponential DSD truncated to [d0, d1]; u in [0,1).
double SampleDiameter(const DropSizeDistribution& dsd, double u01, double d0, double d1);

// Mundo, Sommerfeld & Tropea (1995) splash parameter K = We^0.5 Re^0.25 using the impact-normal speed.
double SplashParameter(double diameterMm, double normalSpeed);
inline constexpr double kSplashThresholdK = 57.7;

// Result of integrating the rain flux over drop sizes for a given glass orientation and relative wind.
struct ImpactStats {
    double particleRate = 0.0;    // drops / (m^2 s) with D >= particleMinDiameter (simulated as particles)
    double microRate = 0.0;       // drops / (m^2 s) smaller than that (fed into the micro-droplet layer)
    double particleVolumeFlux = 0.0; // m/s of water thickness carried by the particle-sized drops
    double microVolumeFlux = 0.0;    // m/s carried by the micro drops
    double microAreaFlux = 0.0;      // glass area covered per second by the micro drops (m^2 / (m^2 s), 45 deg caps)
    double meanNormalSpeed = 0.0;    // flux-weighted impact speed along the glass normal [m/s]
    Vec2 meanTangentialVelocity;     // flux-weighted impact velocity projected on the glass (u,v) [m/s]
    // Per-bin cumulative distribution for sampling particle diameters (flux weighted, not concentration weighted).
    static constexpr int kBins = 24;
    std::array<double, kBins + 1> binEdges{};
    std::array<double, kBins> binCdf{};
    std::array<double, kBins> binNormalSpeed{};
};

struct ImpactInputs {
    double rainRateMmH = 0.0;
    Vec3 windAndVehicleAir;   // air velocity relative to the vehicle, vehicle space [m/s] (wind - vehicle velocity)
    Vec3 glassNormal;         // outward unit normal of the glass, vehicle space
    Vec3 glassTangentU;       // glass "right" axis, vehicle space
    Vec3 glassTangentV;       // glass "up along the glass" axis, vehicle space
    double particleMinDiameter = 0.7; // mm
    double maxDiameter = 6.0;         // mm (larger drops break up in free fall)
    double turbulence = 0.0;          // m/s, std-dev of the air velocity normal to the glass (gusts, eddies of the cab wake)
    // A source other than the rain (the spray of a passing vehicle, src/simulation/spray_model.h): its own drop sizes (then
    // rainRateMmH is not used), the smallest size integrated, and the share of their terminal fall the drops keep (0: carried
    // by the air).
    const DropSizeDistribution* dsd = nullptr;
    double minDiameter = 0.1;         // mm
    double fallScale = 1.0;
};

// Integrates impacts over the DSD. Raindrops move with the horizontal air velocity and fall at v_t(D):
// v_rel(D) = windAndVehicleAir + (0, -v_t(D), 0). The normal approach speed fluctuates with the turbulence, so the
// impact flux is N(D) * E[max(0, -v_rel . n + noise)] with Gaussian noise: a sheltered (leeward) windshield still
// catches some rain, and the result converges to N(D) * max(0, -v_rel . n) when the mean flow dominates.
// A leeward pane (the relative air leaves the glass) lies in the cab's separated wake, where the air at the glass is slow
// and partly turned back onto it. The drops that slow down inside the wake (relaxation time v_t/g) follow that air onto
// the glass; the others keep the free stream's velocity and pass by. Small drops are caught far more often than large ones.
ImpactStats ComputeImpactStats(const ImpactInputs& in);

// E[max(0, X)] and E[max(0, X)^2] for X ~ Normal(mean, sigma^2).
struct PositiveMoments {
    double m1 = 0.0, m2 = 0.0;
};
PositiveMoments PositivePartMoments(double mean, double sigma);

// Samples a particle diameter from the flux-weighted bins of `stats`.
double SampleImpactDiameter(const ImpactStats& stats, double u01, double u02);

} // namespace rr::sim
