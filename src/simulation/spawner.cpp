#include "simulation/spawner.h"

#include <algorithm>
#include <cmath>

#include "common/random.hlsli"

namespace rr::sim {
namespace {

double ValueNoise2(double x, double y, std::uint32_t seed) {
    const double ix = std::floor(x), iy = std::floor(y);
    const double fx = x - ix, fy = y - iy;
    const double ux = fx * fx * (3.0 - 2.0 * fx), uy = fy * fy * (3.0 - 2.0 * fy);
    auto h = [&](double a, double b) {
        return hlsl::rr_unorm(hlsl::rr_hash3(static_cast<std::uint32_t>(static_cast<std::int32_t>(a)),
                                             static_cast<std::uint32_t>(static_cast<std::int32_t>(b)), seed));
    };
    const double v00 = h(ix, iy), v10 = h(ix + 1, iy), v01 = h(ix, iy + 1), v11 = h(ix + 1, iy + 1);
    return (v00 + (v10 - v00) * ux) + ((v01 + (v11 - v01) * ux) - (v00 + (v10 - v00) * ux)) * uy;
}

constexpr double kWaterDensity = 1000.0;
constexpr double kSurfaceTension = 0.0728;

// The shape an impact leaves. Water does not settle into one equilibrium cap: its contact line stays where the impact
// threw it, anywhere between the advancing and the receding angle (about half the equilibrium angle, shaders' hysteresis
// 55/25 deg), flatter the harder it landed. Thrown along the glass it lies stretched that way: on a truck's near-vertical
// glass rain standing still strikes at a glancing angle, 5 times as fast along the glass as into it (a mark about 2.5
// times as long as wide, a choice: no measurement found). Numbers: the design notes.
// How much of what a splash leaves lies as a sheet instead of a bead: none for a soft landing (Weber number below 1500, up to
// about 30 km/h head-on for a 2 mm drop), all of it past 6000 (from about 50 km/h). The range is a choice, no measurement found.
double SheetShare(double weber, const SpawnParams& p) {
    const double x = std::clamp((weber - 1500.0) / 4500.0, 0.0, 1.0);
    return std::clamp(p.impactMarks, 0.0, 1.0) * x * x * (3.0 - 2.0 * x);
}

// The variation comes from the seed: the marks draw nothing from the generator, so positions do not depend on them.
void SetLanding(hlsl::SpawnRecord& r, const SpawnParams& p, double weber, double alongOverInto, const Vec2& direction, double star) {
    const double strength = std::clamp(p.impactMarks, 0.0, 1.0);
    if (strength <= 0.0) return;
    const double flat = std::clamp(std::log10(std::max(weber, 1.0)) / 3.0, 0.0, 1.0);
    const double vary = 0.9 + 0.2 * static_cast<double>((r.seed >> 8) & 0xFFu) / 255.0;
    const double elongation = std::min(0.3 * alongOverInto, 1.6) * strength;
    r.theta = static_cast<float>(p.contactAngle * (1.0 - 0.5 * flat * strength) * vary);
    r.mark = hlsl::float2(static_cast<float>(direction.x * elongation), static_cast<float>(direction.y * elongation));
    r.star = static_cast<float>(star * strength);
}

} // namespace

double ImpactDensity(double u, double v, const SpawnParams& p) {
    // Rain bands / gust cells: two octaves of drifting value noise, never below 35 % so no area stays dry.
    const double t = p.time;
    const double n = 0.65 * ValueNoise2(u * 1.1 + t * 0.11, v * 1.1 - t * 0.07, 0x51u) + 0.35 * ValueNoise2(u * 3.3 - t * 0.23, v * 3.3 + t * 0.19, 0x7Au);
    const double band = 0.35 + 0.65 * n;
    // Roof / sun-visor shielding of the top of the glass when the rain falls steeply (parked trucks).
    const double steep = std::clamp(p.rainSteepness, 0.0, 1.0);
    const double topT = std::clamp((v - (p.glassHeight - 0.28)) / 0.28, 0.0, 1.0);
    const double shield = 1.0 - 0.65 * steep * steep * topT * topT * (3.0 - 2.0 * topT);
    // A source from one side lands more on that side: 1 at its edge to 1/3 at the far one.
    double side = 1.0;
    if (p.nearSide != 0.0 && p.glassWidth > 0.0) {
        const double across = std::clamp(u / p.glassWidth + 0.5, 0.0, 1.0); // 0 left edge .. 1 right edge
        const double fromNear = p.nearSide < 0.0 ? across : 1.0 - across;
        side = 1.0 - (2.0 / 3.0) * fromNear * std::min(std::fabs(p.nearSide), 1.0);
    }
    return std::clamp(band * shield * side, 0.0, 1.0);
}

void GenerateImpacts(const ImpactStats& s, double dt, const SpawnParams& p, Pcg32& rng, std::vector<hlsl::SpawnRecord>& out,
                     SpawnFrameStats& sum) {
    SpawnFrameStats fs;
    if (!p.append) {
        sum = {};
        out.clear();
    }
    const size_t first = out.size();
    struct Merge {
        SpawnFrameStats& to;
        const SpawnFrameStats& from;
        const std::vector<hlsl::SpawnRecord>& out;
        size_t first;
        ~Merge() {
            to.expectedImpacts += from.expectedImpacts;
            to.filmDepositUmPerSec += from.filmDepositUmPerSec;
            to.filmImpactUmPerSec += from.filmImpactUmPerSec;
            to.microDepositPerSec += from.microDepositPerSec;
            to.arrivalUmPerSec += from.arrivalUmPerSec;
            to.splashFraction = std::max(to.splashFraction, from.splashFraction);
            to.particles += static_cast<std::uint32_t>(out.size() - first);
            to.skipped += from.skipped;
        }
    } merge{sum, fs, out, first};
    const double open = std::clamp(1.0 - p.coverFactor, 0.0, 1.0);
    const double area = p.glassWidth * p.glassHeight;
    if (dt <= 0.0 || open <= 0.0 || (s.particleRate <= 0.0 && s.microRate <= 0.0)) return;

    const double expected = s.particleRate * area * dt * p.densityScale * open;
    fs.expectedImpacts = expected;
    const double budget = p.particleBudget * dt;
    const double keep = expected > budget ? budget / expected : 1.0;
    const std::uint32_t count = SamplePoisson(expected * keep, rng);
    fs.arrivalUmPerSec = (s.particleVolumeFlux + s.microVolumeFlux) * 1e6 * p.accumulation * open * p.densityScale;

    // Splash statistics of the flux-weighted size bins (normal impact speed per bin).
    double splashWeight = 0.0, total = 0.0;
    for (int b = 0; b < ImpactStats::kBins; ++b) {
        const double w = s.binCdf[b] - (b ? s.binCdf[b - 1] : 0.0);
        const double d = 0.5 * (s.binEdges[b] + s.binEdges[b + 1]);
        if (SplashParameter(d, s.binNormalSpeed[b]) > kSplashThresholdK) splashWeight += w;
        total += w;
    }
    fs.splashFraction = total > 0.0 ? splashWeight / total : 0.0;

    // Water that is not represented by particles feeds the film; splash mist and sub-particle drops feed the micro layer.
    const double sizeVol = p.sizeScale * p.sizeScale * p.sizeScale;
    fs.filmImpactUmPerSec = s.particleVolumeFlux * 1e6 * (1.0 - keep) * 0.6 * p.accumulation * open * p.densityScale;
    fs.filmDepositUmPerSec = fs.filmImpactUmPerSec + s.microVolumeFlux * 1e6 * 0.3 * p.accumulation * open;
    // Coverage per second: footprints of the micro drops plus the fine ejecta of splashing impacts (~0.4 mm^2 each).
    fs.microDepositPerSec = (s.microAreaFlux + s.particleRate * fs.splashFraction * 0.4e-6) * p.microScale * open * p.densityScale;
    if (p.statsOnly) { // (the rates above and the count only: SpawnParams::statsOnly)
        fs.skipped = count;
        return;
    }

    double sheetWater = 0.0; // uL lying in sheets this frame: not in the drops, it ends up in the film
    const Vec2 tangential = s.meanTangentialVelocity;
    const double tanLen = Length(tangential);
    const Vec2 tanDir = tanLen > 1e-3 ? tangential / tanLen : Vec2{0.0, -1.0};
    const Vec2 tanPerp{-tanDir.y, tanDir.x};

    for (std::uint32_t i = 0; i < count; ++i) {
        // Position: rejection sampling against the density field.
        double u = 0.0, v = 0.0;
        for (int attempt = 0; attempt < 12; ++attempt) {
            u = (rng.NextDouble01() - 0.5) * p.glassWidth;
            v = rng.NextDouble01() * p.glassHeight;
            if (rng.NextDouble01() <= ImpactDensity(u, v, p)) break;
        }
        const double d = SampleImpactDiameter(s, rng.NextDouble01(), rng.NextDouble01());
        int bin = 0;
        while (bin < ImpactStats::kBins - 1 && s.binEdges[bin + 1] < d) ++bin;
        const double vn = s.binNormalSpeed[bin];
        const double weber = kWaterDensity * vn * vn * d * 1e-3 / kSurfaceTension;
        const double volume = DropVolumeUl(d) * sizeVol;
        const double k = SplashParameter(d, vn);
        const bool splash = k > kSplashThresholdK;
        const std::uint32_t seed = rng.NextU32();
        if (!splash) {
            // Intact deposit: the drop keeps a little of its tangential momentum (skids a few mm).
            out.push_back({hlsl::float2(static_cast<float>(u), static_cast<float>(v)),
                           hlsl::float2(static_cast<float>(tangential.x * 0.02), static_cast<float>(tangential.y * 0.02)),
                           static_cast<float>(volume), seed});
            SetLanding(out.back(), p, weber, tanLen / std::max(vn, 0.1), tanDir, 0.0);
            continue;
        }
        // Splash: a central remnant plus satellites spread along the tangential impact direction (Bird et al. 2009:
        // the downstream side is suppressed, ejecta go mostly against/along the skid line). The ejected mass grows
        // continuously with the splash parameter: a few percent just above the threshold, most of the drop at highway
        // speeds (Mundo et al. 1995); about 40 % of the ejecta land again nearby, the rest is blown away as mist.
        const double spread = std::clamp(0.45 * d * std::pow(weber, 0.25), 1.0, 25.0) * 1e-3; // m
        const double ejected = 0.75 * std::clamp((k - kSplashThresholdK) / (4.0 * kSplashThresholdK), 0.0, 1.0) * (0.8 + 0.4 * rng.NextDouble01());
        const double central = volume * (1.0 - std::min(ejected, 0.9));
        const double sheet = SheetShare(weber, p);
        const double bead = central * (1.0 - sheet);
        if (bead >= p.minParticleVolume) {
            out.push_back({hlsl::float2(static_cast<float>(u), static_cast<float>(v)), hlsl::float2(0.0f, 0.0f), static_cast<float>(bead), seed});
            // The rim of the sheet tears into the satellites: what is left of the drop keeps its fingers, more the harder it hit.
            const double star = 0.10 + 0.12 * std::clamp((k / kSplashThresholdK - 1.0) / 20.0, 0.0, 1.0);
            SetLanding(out.back(), p, weber, tanLen / std::max(vn, 0.1), tanDir, star);
        }
        if (sheet > 0.02) {
            // A layer of micrometres would bend no light at all: what shows a real one is its edge, so it is drawn a little
            // thicker than the water it holds (a choice, tuned on 4K frames: the sheet's water itself goes to the film).
            const double vary = static_cast<double>((seed >> 16) & 0xFFu) / 255.0;
            const double radius = spread * (0.7 + 0.6 * vary) * (0.6 + 0.4 * sheet);
            // (sheetsHoldWater: the sheet's own share of the remnant is its water, in the drops' own measure - what it turns into
            // when it draws together is a drop among the others)
            out.push_back({hlsl::float2(static_cast<float>(u), static_cast<float>(v)), hlsl::float2(0.0f, 0.0f),
                           static_cast<float>(p.sheetsHoldWater ? central * sheet : central), seed});
            SetLanding(out.back(), p, weber, tanLen / std::max(vn, 0.1), tanDir, 0.0);
            out.back().sheet = hlsl::float2(static_cast<float>(radius), static_cast<float>((0.028 + 0.018 * d) * sheet));
            // The rain's own water, not the drop as Drop Size draws it: at 3 the sheets fed the film 27 times the water that
            // fell, it passed the blur onset right behind the blades and the storm stayed a blur with the wipers at their
            // fastest (the user's settings, 2026-11-04).
            if (!p.sheetsHoldWater) sheetWater += central * sheet / sizeVol;
        }
        const int satellites = 2 + static_cast<int>(rng.NextU32() % 4u);
        const double satelliteVolume = volume * ejected * 0.4;
        for (int k2 = 0; k2 < satellites; ++k2) {
            const double sv = satelliteVolume / satellites * (0.5 + rng.NextDouble01());
            if (sv < p.minParticleVolume) continue;
            const double along = (rng.NextDouble01() * 2.0 - 0.6) * spread;
            const double across = (rng.NextDouble01() - 0.5) * spread * 0.6;
            const Vec2 q = Vec2{u, v} + tanDir * along + tanPerp * across;
            out.push_back({hlsl::float2(static_cast<float>(q.x), static_cast<float>(q.y)), hlsl::float2(0.0f, 0.0f), static_cast<float>(sv),
                           rng.NextU32()});
            SetLanding(out.back(), p, 30.0, 0.0, tanDir, 0.0); // falls back onto the glass, gently
        }
    }
    fs.filmDepositUmPerSec += sheetWater * 1e-3 / area / dt;
    fs.filmImpactUmPerSec += sheetWater * 1e-3 / area / dt;
}

} // namespace rr::sim
