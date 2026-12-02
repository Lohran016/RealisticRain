#include "simulation/spray_model.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "common/sheet_deposit.hlsli"

namespace rr::sim {
namespace {

constexpr double kRefSpeed = 22.0;   // m/s (80 km/h): the speed the shares are given at
constexpr double kMyHalfWidth = 1.27; // m: half the width of my truck's cab

// Where the axles of each kind lie behind its front (m): the splash comes off its wheels.
struct Axles {
    double at[5];
    int count;
};
Axles AxlesOf(VehicleKind k) {
    switch (k) {
    case VehicleKind::Car: return {{0.9, 3.6}, 2};
    case VehicleKind::Van: return {{1.0, 4.6}, 2};
    case VehicleKind::Bus: return {{2.6, 9.6}, 2};
    case VehicleKind::Truck: return {{1.4, 5.0, 13.0, 14.3, 15.6}, 5};
    }
    return {{1.0}, 1};
}

double Gauss(double x) { return std::exp(-x * x); }

// The mean of exp(-((tau - centre) / sigma)^2) over the frame (t - dt, t]: the pulse's integral in closed form, so that a slow
// frame holds the whole pulse and a fast one the part it covers. dt = 0 is the value at t.
double PulseMean(double t, double dt, double centre, double sigma) {
    if (dt < 1e-6) return Gauss((t - centre) / sigma);
    return 0.5 * sigma * std::sqrt(kPi) * (std::erf((t - centre) / sigma) - std::erf((t - dt - centre) / sigma)) / dt;
}

unsigned Mix(unsigned x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
// A uniform in [0, 1) from the seed and a salt.
double Unit(unsigned seed, unsigned salt) { return static_cast<double>(Mix(seed ^ Mix(salt + 0x9e3779b9u)) >> 8) / 16777216.0; }

double Saturate(double x) { return std::clamp(x, 0.0, 1.0); }

// A big vehicle's wake keeps its mist up longer.
double TrailSeconds(const VehicleClass& c, const SprayTuning& tu) { return tu.trailSeconds * (0.5 + 0.5 * c.height / 4.0); }

struct Source {
    VehicleClass cls;
    double vt = 0.0, vrel = 0.0;
    double lwc0 = 0.0;      // g/m^3 of mist at the rear of the body, at my windshield's height and gap
    double splash0 = 0.0;   // g/m^3 of splash at my windshield across the gap, at the peak of one axle's pulse
    double cloudH = 0.0, cloudHalfW = 0.0;
    double lane = 0.0;      // m: their middle from mine, across
};

Source SourceOf(const OncomingPass& p, double mySpeed, double depthMm, const SprayTuning& tu) {
    Source s;
    s.cls = ClassOf(p.kind);
    s.vt = std::max(p.theirSpeed, 0.0);
    s.vrel = std::max(mySpeed + s.vt, 1.0);
    const double gap = std::max(p.gap, 0.3);
    s.lane = p.side * (kMyHalfWidth + gap + 0.5 * s.cls.width);
    // The water its tyres sweep off the tracks (kg/s) and what rises as mist.
    const double swept = s.cls.wetTracks * s.cls.tyreWidth * std::max(depthMm, 0.0) * 1e-3 * s.vt * 1000.0;
    const double ratio = s.vt / kRefSpeed;
    const double fine = tu.fineShare * std::pow(ratio, 2.5) * s.cls.openArches * swept; // the wake carries the mist round the body
    // The mist cloud: as wide as the body and spreading, moving on at half its speed. The wake lifts it: a truck's to 3 m and
    // over, a car's stays low and thins fast above (a car's spray hardly reaches a truck's windshield).
    const double x = 0.5 * s.cls.length;
    const double width = s.cls.width + x / (1.0 + x / 20.0);
    s.cloudH = std::min(4.0, 0.6 * s.cls.height + 0.5);
    s.cloudHalfW = 0.5 * width;
    const double uc = std::max(0.5 * s.vt, 1.0);
    double lwc = fine / (width * s.cloudH * uc) * 1000.0; // g/m^3
    lwc *= 1.0 / (1.0 + (gap / 3.0) * (gap / 3.0));      // across the gap
    if (tu.windshieldHeight > s.cloudH) lwc *= std::exp(-(tu.windshieldHeight - s.cloudH) / (0.25 + 0.45 * s.cls.height / 4.0));
    s.lwc0 = std::min(lwc, 10.0);
    // The splash: one axle's share. A row of two tracks, the far one behind the body (shielded); the axles add up in time. Dense
    // by the wheel (1.2 m high, 1 m out, at their speed), a little of it still at my windshield across the gap; a low vehicle
    // throws it lower.
    const double rowTracks = 1.0 + tu.farSideShield;
    const double sweptRow = rowTracks * s.cls.tyreWidth * std::max(depthMm, 0.0) * 1e-3 * s.vt * 1000.0;
    const double splashRow = tu.splashShare * ratio * sweptRow;
    const double source = splashRow / (1.2 * 1.0 * std::max(s.vt, 1.0)) * 1000.0;
    const double low = std::min(1.0, (s.cls.height / 4.0) * (s.cls.height / 4.0));
    s.splash0 = std::min(source * tu.splashReach * std::exp(-std::max(gap - 1.5, 0.0) / 1.0) * low, 20.0);
    return s;
}

} // namespace

const char* ToString(VehicleKind kind) {
    switch (kind) {
    case VehicleKind::Car: return "car";
    case VehicleKind::Van: return "van";
    case VehicleKind::Bus: return "bus";
    case VehicleKind::Truck: return "truck";
    }
    return "?";
}

VehicleClass ClassOf(VehicleKind kind) {
    switch (kind) {
    case VehicleKind::Car: return {4.5, 1.8, 1.5, 0.20, 2.0, 1.0};
    case VehicleKind::Van: return {6.0, 2.0, 2.6, 0.22, 2.0, 1.0};
    case VehicleKind::Bus: return {12.0, 2.55, 3.2, 0.30, 3.0, 0.9};
    case VehicleKind::Truck: return {16.5, 2.55, 4.0, 0.30, 6.0, 0.8};
    }
    return {4.5, 1.8, 1.5, 0.2, 2.0, 1.0};
}

VehicleKind KindFromHeight(double h) {
    if (h >= 2.7) return VehicleKind::Truck;
    if (h >= 1.9) return VehicleKind::Van;
    return VehicleKind::Car;
}

double RoadWater::GallawayMm(double rate) {
    if (rate <= 0.0) return 0.0;
    // D = 0.103 T^0.11 L^0.43 I^0.59 / S^0.42 - T (mm), T texture depth (mm), L drainage path (m), I rain (mm/h), S crossfall (%).
    const double d = 0.103 * std::pow(kTextureMm, 0.11) * std::pow(5.0, 0.43) * std::pow(rate, 0.59) / std::pow(2.5, 0.42) - kTextureMm;
    return std::max(d, 0.0);
}

void RoadWater::Step(double dt, double rate) {
    if (dt <= 0.0) return;
    rate = std::max(rate, 0.0);
    // The film follows the rain over a minute and a half and drains in some 40 s; the texture fills with the rain that falls
    // (0.7 mm: 81 s at 31 mm/h) and dries over ten minutes.
    const double target = GallawayMm(rate);
    const double tau = target > film_ ? 90.0 : 40.0;
    film_ += (target - film_) * (1.0 - std::exp(-dt / tau));
    if (rate > 0.2) texture_ = std::min(1.0, texture_ + rate / 3600.0 * dt / kTextureMm);
    else texture_ *= std::exp(-dt / 600.0);
}

void RoadWater::Reset(double rate) {
    film_ = GallawayMm(rate);
    texture_ = rate > 0.2 ? 1.0 : 0.0;
}

DropSizeDistribution MistDsd(double lwc) {
    // Exponential, Sauter diameter 3 / lambda = 40 um; LWC = pi 1e-3 n0 / lambda^4 (g/m^3, n0 per m^3 per mm).
    DropSizeDistribution d;
    d.lambda = 3.0 / 0.040;
    d.n0 = std::max(lwc, 0.0) * std::pow(d.lambda, 4.0) / (kPi * 1e-3);
    return d;
}

DropSizeDistribution SplashDsd(double lwc) {
    // Exponential, median volume diameter 3.67 / lambda = 1.2 mm.
    DropSizeDistribution d;
    d.lambda = 3.67 / 1.2;
    d.n0 = std::max(lwc, 0.0) * std::pow(d.lambda, 4.0) / (kPi * 1e-3);
    return d;
}

double PassDuration(const OncomingPass& pass, double mySpeed, const SprayTuning& tu) {
    const VehicleClass c = ClassOf(pass.kind);
    const double vt = std::max(pass.theirSpeed, 3.0);
    const double vrel = std::max(mySpeed + vt, 1.0);
    // The body, then its trail until the mist is down to 2 %.
    const double trail = 0.5 * vt * TrailSeconds(c, tu) * std::log(50.0);
    return (c.length + trail) / vrel;
}

double SprayTurbiditySource(double splash) { return std::max(splash, 0.0) / static_cast<double>(hlsl::kSprayTurbidDepthUm); }

unsigned PassSeed(int id, double start) {
    const std::int64_t ms = static_cast<std::int64_t>(std::llround(start * 1000.0));
    const unsigned h = Mix(Mix(static_cast<unsigned>(id) ^ 0x51ed270bu) + static_cast<unsigned>(ms) * 0x9e3779b1u + static_cast<unsigned>(ms >> 32));
    return h != 0u ? h : 1u;
}

unsigned SeedOf(const OncomingPass& p) { return p.seed != 0u ? p.seed : PassSeed(p.id, p.start); }

double PassOnset(const OncomingPass& p, double mySpeed) {
    return p.start - 3.0 / std::max(std::max(mySpeed, 0.0) + std::max(p.theirSpeed, 0.0), 1.0);
}

SprayAtCab EvaluateSpray(const std::vector<OncomingPass>& passes, double t, double mySpeed, double depthMm, double strength,
                         const SprayTuning& tu, double dt) {
    SprayAtCab out;
    strength = std::clamp(strength, 0.0, 2.0);
    if (strength <= 0.0 || passes.empty()) return out;
    mySpeed = std::max(mySpeed, 0.0);
    dt = std::max(dt, 0.0);
    double mistMass = 0.0, splashMass = 0.0, best = 0.0, splashFlux = 0.0;
    for (const OncomingPass& p : passes) {
        const Source s = SourceOf(p, mySpeed, depthMm, tu);
        if (s.vt < 3.0) continue;
        const double L = s.cls.length;
        // How far behind their front my windshield is (m; negative while they are still ahead).
        const double D = s.vrel * (t - p.start);
        // The mist: some in their bow, building along the body, then the trail, which ages as it falls behind.
        double mist = 0.0, age = 0.0;
        if (D >= -3.0 && D < 0.0) {
            mist = 0.4 * s.lwc0 * SmoothStep(-3.0, 0.0, D);
        } else if (D >= 0.0 && D <= L) {
            mist = s.lwc0 * (0.4 + 0.6 * D / L);
        } else if (D > L) {
            age = (D - L) / (0.5 * s.vt);
            mist = s.lwc0 * std::exp(-age / TrailSeconds(s.cls, tu));
        }
        // The splash: by each wheel; the axles add up. One pulse is exp(-((D - axle) / 1.2 m)^2), taken as a pulse in time.
        double splash = 0.0;
        const Axles ax = AxlesOf(p.kind);
        const double sigma = 1.2 / s.vrel;
        for (int a = 0; a < ax.count; ++a) splash += PulseMean(t, dt, p.start + ax.at[a] / s.vrel, sigma);
        splash *= s.splash0;
        mist *= strength;
        splash *= strength;
        // Velocities relative to my vehicle (x right, y up, z backward): toward my side, streaming back at my speed plus what
        // speed their air still has (half theirs by the body, slowing in the trail); the splash keeps more of their speed.
        const double toward = -static_cast<double>(p.side);
        const Vec3 mistAir{toward * 1.5, 0.3, mySpeed + 0.5 * s.vt * std::exp(-age / 3.0)};
        const Vec3 splashVel{toward * 0.3 * s.vt, 1.0, mySpeed + 0.8 * s.vt};
        out.mistAir = out.mistAir + mistAir * mist;
        out.splashVelocity = out.splashVelocity + splashVel * splash;
        mistMass += mist;
        splashMass += splash;
        out.mistLwc += mist;
        out.splashLwc += splash;
        // What a glass facing the flow collects per second (um/s): the mist's share and every splash drop. Its momentum and its
        // lateral speed across the glass follow the same weights.
        const double wMist = kMistCollection * mist * Length(mistAir), wSplash = splash * Length(splashVel);
        out.fluxUmPerSecond += wMist + wSplash;
        splashFlux += wSplash;
        out.momentum = out.momentum + (mistAir * wMist + splashVel * wSplash) * 1e-3;
        if (mist + splash > best) {
            best = mist + splash;
            out.side = p.side;
            const double w = wMist + wSplash;
            out.sweepSpeed = w > 0.0 ? (wMist * std::fabs(mistAir.x) + wSplash * std::fabs(splashVel.x)) / w : std::fabs(splashVel.x);
            out.onset = PassOnset(p, mySpeed);
            out.passSeed = SeedOf(p);
            out.passId = p.id;
        }
        // The air pulse: their bow pressure pushes the air toward me as their front passes, the wake draws it back at their
        // tail; stronger the bigger they are, the nearer and the faster, and weaker with the gap [research 3.5, review L7].
        const double centre = kMyHalfWidth + std::max(p.gap, 0.3) + 0.5 * s.cls.width;
        const double ug = (0.15 * s.vt * std::pow(0.5 * s.cls.width / centre, 2.0) + 3.0 * s.cls.height / 4.0) * strength *
                          std::exp(-std::max(p.gap, 0.0) / tu.gustRange);
        const double pulse = PulseMean(t, dt, p.start, 0.12) - 0.5 * PulseMean(t, dt, p.start + L / s.vrel, 0.15);
        out.gust = out.gust + Vec3{toward * ug * pulse, 0.0, 0.0};
        // The slaps: a close pass on a deep road throws a bolus off an axle now and then. The pass's seed alone says which axles
        // do (the first two whose draw is under the odds), so the count does not depend on the frame rate; the frame that holds
        // an axle's passing reports its slap.
        if (dt > 0.0) {
            const double odds = Saturate((1.5 - p.gap) / 1.0) * Saturate((depthMm - 0.5) / 1.0) * strength;
            const unsigned seed = SeedOf(p);
            int chosen = 0;
            for (int a = 0; a < ax.count && chosen < kMaxSlapsPerPass; ++a) {
                if (Unit(seed, 0x100u + static_cast<unsigned>(a)) >= odds) continue;
                ++chosen;
                const double when = p.start + ax.at[a] / s.vrel;
                if (when > t - dt && when <= t && out.slapCount < kMaxSlapsPerFrame) {
                    const double ml = kSlapMinMl + (kSlapMaxMl - kSlapMinMl) * Unit(seed, 0x200u + static_cast<unsigned>(a));
                    out.slaps[out.slapCount++] = SprayWaterSlap{ml, when, a, p.id, seed};
                }
            }
        }
    }
    if (mistMass > 1e-9) out.mistAir = out.mistAir * (1.0 / mistMass);
    if (splashMass > 1e-9) out.splashVelocity = out.splashVelocity * (1.0 / splashMass);
    out.turbiditySource = SprayTurbiditySource(splashFlux); // the splash's impacts churn the water, the mist's do not
    return out;
}

SprayOnPane SprayOnGlass(const SprayAtCab& s, Vec3 mistAir, Vec3 splashVel, Vec3 n, Vec3 u, Vec3 v, double gusts, double gain) {
    SprayOnPane out;
    gusts = std::max(gusts, 0.0);
    gain = std::max(gain, 0.0);
    // What streams into the glass: the normal part of each velocity, and the turbulence's gusts.
    const double intoMist = std::max(0.0, -Dot(mistAir, n)) + gusts;
    const double intoSplash = std::max(0.0, -Dot(splashVel, n)) + gusts;
    out.mistUmPerSecond = gain * kMistCollection * std::max(s.mistLwc, 0.0) * intoMist;
    out.splashUmPerSecond = gain * std::max(s.splashLwc, 0.0) * intoSplash;
    out.fluxUmPerSecond = out.mistUmPerSecond + out.splashUmPerSecond;
    const Vec2 mistWay{Dot(mistAir, u), Dot(mistAir, v)};
    out.splashWay = Vec2{Dot(splashVel, u), Dot(splashVel, v)};
    if (out.fluxUmPerSecond <= 0.0) return out;
    const double wm = out.mistUmPerSecond / out.fluxUmPerSecond, ws = out.splashUmPerSecond / out.fluxUmPerSecond;
    out.way = mistWay * wm + out.splashWay * ws;
    out.sweepSpeed = wm * std::fabs(mistWay.x) + ws * std::fabs(out.splashWay.x);
    // Its momentum: tau = rho_w F v_t (F in m/s), a stress on the water the glass holds [plan 6.5]. It dies within h^2 / nu of
    // arriving (2.5 ms at 50 um, 90 ms at 0.3 mm), so a surface stress is the right form.
    constexpr double kWaterDensity = 998.0;
    const Vec2 tau = (mistWay * out.mistUmPerSecond + out.splashWay * out.splashUmPerSecond) * (kWaterDensity * 1e-6);
    const double mag = Length(tau);
    const double cap = static_cast<double>(hlsl::kSheetSprayShearCap);
    out.shear = mag > cap ? tau * (cap / mag) : tau;
    return out;
}

SlapOnGlass PlaceSlap(const SprayWaterSlap& slap, double width, double height, int nearSide, Vec2 splashWay, double cellM) {
    SlapOnGlass out;
    out.volumeMl = slap.volumeMl;
    const std::uint32_t seed = hlsl::rr_hash3(slap.seed, static_cast<std::uint32_t>(slap.axle), 0x51a9u);
    out.seed = hlsl::rr_hash(seed + 5u);
    if (nearSide == 0 || width <= 0.0 || height <= 0.0 || slap.volumeMl <= 0.0) return out;
    auto unit = [&](std::uint32_t salt) { return static_cast<double>(hlsl::rr_unorm(hlsl::rr_hash2(seed, salt))); };
    // A bigger bolus spreads wider: the length follows the volume (with some scatter), so the depth stays 0.05-0.20 mm [plan 6.3].
    const double size = std::clamp((slap.volumeMl - kSlapMinMl) / (kSlapMaxMl - kSlapMinMl) + 0.3 * (unit(1u) - 0.5), 0.0, 1.0);
    const double length = 0.30 + 0.20 * size;
    const double aspect = 1.5 + 0.5 * unit(2u);
    out.along = 0.5 * length;
    out.across = out.along / aspect;
    out.dir = Normalize(splashWay, Vec2{0.0, 1.0});
    // The half extents of the ellipse along the glass's axes, so that its centre keeps it on the glass where it fits.
    const double ex = std::sqrt(out.along * out.along * out.dir.x * out.dir.x + out.across * out.across * out.dir.y * out.dir.y);
    const double ey = std::sqrt(out.along * out.along * out.dir.y * out.dir.y + out.across * out.across * out.dir.x * out.dir.x);
    // The upper half of the near half.
    double fromNear = (0.08 + 0.34 * unit(3u)) * width;
    double up = (0.55 + 0.30 * unit(4u)) * height;
    fromNear = std::clamp(fromNear, std::min(ex, 0.5 * width), std::max(0.5 * width, width - ex));
    up = std::clamp(up, std::min(ey, height - ey), std::max(ey, height - ey));
    out.centre = Vec2{nearSide < 0 ? -0.5 * width + fromNear : 0.5 * width - fromNear, up};
    // Its depth inside: the volume over the shape's integral (the rim and the torn edge), on a grid of about the cells' size over its
    // box (some 9000 samples, once per slap).
    const float cell = static_cast<float>(std::max(cellM, 1e-4));
    const int steps = 96;
    const double boxX = ex * 1.1 + cellM, boxY = ey * 1.1 + cellM;
    const double hx = 2.0 * boxX / steps, hy = 2.0 * boxY / steps;
    double area = 0.0;
    for (int j = 0; j < steps; ++j)
        for (int i = 0; i < steps; ++i) {
            const hlsl::float2 g(static_cast<float>(-boxX + (i + 0.5) * hx), static_cast<float>(-boxY + (j + 0.5) * hy));
            area += hlsl::SpraySlapShape(g, hlsl::float2(0.0f, 0.0f), hlsl::float2(static_cast<float>(out.dir.x), static_cast<float>(out.dir.y)),
                                         static_cast<float>(out.along), static_cast<float>(out.across), out.seed, cell);
        }
    area *= hx * hy; // m^2 of glass at the inside's depth
    out.depthMm = area > 0.0 ? slap.volumeMl * 1e-6 / area * 1e3 : 0.0; // mL -> m^3, over m^2, in mm
    return out;
}

} // namespace rr::sim
