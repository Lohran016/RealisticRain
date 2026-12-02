#include "test_framework.h"

// The water sheet's numerical core (shaders/common/sheet_flux.hlsli) and its CPU reference (src/simulation/sheet_reference.*):
// the plan's unit tests (section 9.1: flux identities, caps, gate, mobility, dam break, positivity and mass) and the prototype's
// cheap checks (section 9.2: uniform sheets, frame-rate independence of a fed band, slow motion past the step cap). Each test
// prints what it measured.

#include "simulation/sheet_reference.h"
#include "common/sheet_deposit.hlsli"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace rr;
using rr::hlsl::float2;
using rr::hlsl::SheetFace;
using rr::sim::SheetRefConfig;
using rr::sim::SheetReference;

namespace {

constexpr double kPi = 3.14159265358979;
const float kGt = 9.81f * static_cast<float>(std::cos(20.0 * kPi / 180.0)); // gravity along a glass raked 20 deg from vertical
const float kGn = 9.81f * static_cast<float>(std::sin(20.0 * kPi / 180.0)); // across it

// q'(s) of a face (double), with the linear part above the cap.
double QPrime(double s, const SheetFace& f) { return s < f.hc ? s * (2.0 * f.a + 3.0 * f.b * s) : f.ud; }

// Midpoint-rule integrals over [0, h] of max(q', 0) and |q'| (an independent check of the closed form).
void Integrals(double h, const SheetFace& f, double& plus, double& absTotal) {
    const int n = 2000;
    const double ds = h / n;
    plus = absTotal = 0.0;
    for (int k = 0; k < n; ++k) {
        const double d = QPrime((k + 0.5) * ds, f);
        plus += std::max(d, 0.0) * ds;
        absTotal += std::fabs(d) * ds;
    }
}

// Faces over the sign cases of a (shear) and b (gravity), with the plan's caps and with the prototype's (0.35 mm, no speed cap).
std::vector<SheetFace> SignCaseFaces() {
    std::vector<SheetFace> faces;
    const float taus[] = {-5.0f, -2.0f, -0.5f, -0.1f, 0.0f, 0.1f, 0.5f, 2.0f, 5.0f}; // Pa
    const float gs[] = {-9.81f, -2.0f, 0.0f, 2.0f, 9.81f};                         // m/s^2
    for (float tau : taus)
        for (float g : gs) {
            faces.push_back(hlsl::SheetFaceCoeffs(tau, g, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap));
            faces.push_back(hlsl::SheetFaceCoeffs(tau, g, 0.35e-3f, 0.0f));
        }
    return faces;
}

const float kDepths[] = {0.0f, 1e-6f, 1e-5f, 2.5e-5f, 5e-5f, 1e-4f, 2e-4f, 2.5e-4f, 3e-4f, 3.5e-4f, 5e-4f, 1e-3f, 2e-3f};

// A grid of the default window: High's windshield cells, rake 20 deg, every rule on.
SheetRefConfig GlassConfig(int nx, int ny) {
    SheetRefConfig c;
    c.nx = nx;
    c.ny = ny;
    c.gravity = float2(0.0f, -kGt);
    c.gravityPerp = kGn;
    return c;
}

double Stddev(const std::vector<float>& v) {
    double m = 0.0, s = 0.0;
    for (float x : v) m += x;
    m /= static_cast<double>(v.size());
    for (float x : v) s += (x - m) * (x - m);
    return std::sqrt(s / static_cast<double>(v.size()));
}

// The lowest wet cell of each column, as a distance from the top edge (m), averaged over the columns (0 for a dry column).
double MeanReach(const SheetReference& s, double* maxReach = nullptr) {
    const auto& c = s.Config();
    double sum = 0.0, mx = 0.0;
    for (int i = 0; i < c.nx; ++i) {
        double reach = 0.0;
        for (int j = 0; j < c.ny; ++j)
            if (s.Depth()[s.Index(i, j)] >= hlsl::kSheetWetDepth) {
                reach = (c.ny - j) * static_cast<double>(c.dy);
                break;
            }
        sum += reach;
        mx = std::max(mx, reach);
    }
    if (maxReach) *maxReach = mx;
    return sum / c.nx;
}

double WetShare(const SheetReference& s) {
    int wet = 0;
    for (float h : s.Depth()) wet += h >= hlsl::kSheetWetDepth ? 1 : 0;
    return static_cast<double>(wet) / static_cast<double>(s.Depth().size());
}

struct BandResult {
    double reach = 0.0, maxReach = 0.0, wet = 0.0, stepsMean = 0.0, balance = 0.0, simulated = 0.0, maxDepth = 0.0;
    int stepsMax = 0;
    long long beads = 0;
    double film = 0.0, out = 0.0, in = 0.0, minRaw = 0.0, clamped = 0.0;
};

// The prototype's fed band (fps_test.py): 1 mm/s over the top 10 rows for 0.5 s on parked glass, gate averaged along the line,
// pin and dirt maps, holes from the 3x3 mean; run for `seconds` (courant: the step rule's, 0 for the solver's own; lag: the host's
// rate this many frames old, 0 for the reference's default).
BandResult FedBand(float fps, int nx, int ny, float seconds, SheetRefConfig::Rate rate = SheetRefConfig::Rate::Now, float courant = 0.0f,
                   int lag = 0) {
    SheetRefConfig c = GlassConfig(nx, ny);
    c.rate = rate;
    if (courant > 0.0f) c.courant = courant;
    if (lag > 0) c.hostLag = lag;
    SheetReference s(c);
    std::vector<float> feed(static_cast<size_t>(nx) * ny, 0.0f);
    for (int j = ny - 10; j < ny; ++j)
        for (int i = 0; i < nx; ++i) feed[s.Index(i, j)] = 1.0e-3f / fps;
    BandResult r;
    const int frames = static_cast<int>(seconds * fps);
    long long steps = 0;
    for (int k = 0; k < frames; ++k) {
        const int n = s.Frame(1.0f / fps, k < 0.5f * fps ? &feed : nullptr);
        steps += n;
        r.stepsMax = std::max(r.stepsMax, n);
        r.maxDepth = std::max(r.maxDepth, static_cast<double>(s.MaxDepth()));
    }
    r.reach = MeanReach(s, &r.maxReach);
    r.wet = WetShare(s);
    r.stepsMean = static_cast<double>(steps) / frames;
    r.balance = s.Balance();
    r.simulated = s.Ledger().simulated;
    r.beads = s.Ledger().beads;
    r.film = s.Ledger().film;
    r.out = s.Ledger().out;
    r.in = s.Ledger().deposited;
    r.minRaw = s.Ledger().minRaw;
    r.clamped = s.Ledger().clamped;
    return r;
}

constexpr int kBandNx = 64, kBandNy = 160; // 0.29 x 0.63 m

// The 60 fps band, run once for the tests that compare with it.
const BandResult& Band60() {
    static const BandResult r = FedBand(60.0f, kBandNx, kBandNy, 4.0f);
    return r;
}

void PrintBand(const char* label, float fps, const BandResult& r) {
    std::printf("    %s %5.0f fps: reach %.2f cm (max %.1f), wet %.2f %%, steps %.1f/%d, sheet time %.3f s, deepest %.3f mm, beads %lld, "
                "film %.1f uL, out %.1f uL, in %.1f uL, water %+.2e, min raw %.1e m\n",
                label, fps, r.reach * 100.0, r.maxReach * 100.0, r.wet * 100.0, r.stepsMean, r.stepsMax, r.simulated, r.maxDepth * 1e3,
                r.beads, r.film * 1e9, r.out * 1e9, r.in * 1e9, r.balance / r.in, r.minRaw);
}

} // namespace

// ---- plan 9.1 test 1: Engquist-Osher identities and monotonicity, every sign case of a and b
RR_TEST(SheetFlux_EngquistOsherIdentitiesAndMonotonicity) {
    const auto faces = SignCaseFaces();
    int cases[5] = {}; // a>=0 b>=0, a>0 b<0, a<0 b>0, a<=0 b<=0, of those mixed ones the sign change below the cap
    double worstId = 0.0, worstQPlus = 0.0, worstMono = 0.0;
    bool signsOk = true;
    for (const auto& f : faces) {
        if (f.a >= 0 && f.b >= 0) ++cases[0];
        else if (f.a > 0 && f.b < 0) ++cases[1];
        else if (f.a < 0 && f.b > 0) ++cases[2];
        else ++cases[3];
        if ((f.a > 0 && f.b < 0) || (f.a < 0 && f.b > 0)) cases[4] += -2.0 * f.a / (3.0 * f.b) < f.hc ? 1 : 0;
        double scale = 1e-12; // flux scale of this face over the depths
        for (float h : kDepths) scale = std::max(scale, std::fabs(static_cast<double>(hlsl::SheetQ(h, f))));
        for (float h : kDepths) {
            const double q = hlsl::SheetQ(h, f), qp = hlsl::SheetQPlus(h, f);
            worstId = std::max(worstId, std::fabs(hlsl::SheetFluxEO(h, h, f) - q) / scale);
            worstId = std::max(worstId, std::fabs(hlsl::SheetFluxEO(h, 0.0f, f) - qp) / scale);
            worstId = std::max(worstId, std::fabs(hlsl::SheetFluxEO(0.0f, h, f) - (q - qp)) / scale);
            double plus = 0.0, absTotal = 0.0;
            Integrals(h, f, plus, absTotal);
            worstQPlus = std::max(worstQPlus, std::fabs(qp - plus) / std::max(absTotal, 1e-15));
            signsOk = signsOk && qp >= -1e-6 * scale && q - qp <= 1e-6 * scale;
        }
        // dF/dhL >= 0 and dF/dhR <= 0 by finite differences (1 um), up to float rounding of the face's own flux scale (F is a
        // sum of parts as large as q itself).
        for (float hl : kDepths)
            for (float hr : kDepths) {
                const double f0 = hlsl::SheetFluxEO(hl, hr, f);
                const double fl = hlsl::SheetFluxEO(hl + 1e-6f, hr, f);
                const double fr = hlsl::SheetFluxEO(hl, hr + 1e-6f, f);
                worstMono = std::max(worstMono, std::max(f0 - fl, fr - f0) / scale);
            }
    }
    std::printf("    %zu faces: a>=0,b>=0 %d, a>0,b<0 %d, a<0,b>0 %d, a<=0,b<=0 %d (mixed with the sign change under the cap %d)\n",
                faces.size(), cases[0], cases[1], cases[2], cases[3], cases[4]);
    std::printf("    worst |F(h,h) - q|, |F(h,0) - Q+|, |F(0,h) - Q-| / flux scale %.2e; worst |Q+ - integral of max(q',0)| / "
                "integral of |q'| %.2e; worst monotonicity violation / flux scale %.2e (a 1 um step changes F by about 1e-3 of it)\n",
                worstId, worstQPlus, worstMono);
    for (int k = 0; k < 5; ++k) RR_CHECK(cases[k] > 0);
    RR_CHECK(worstId <= 1e-6);
    RR_CHECK(worstQPlus <= 2e-3); // the midpoint rule's own error at the kinks
    RR_CHECK(worstMono <= 1e-6);
    RR_CHECK(signsOk);
}

// ---- plan 9.1 test 2: the caps, and q continuous at hc
RR_TEST(SheetFlux_CapsAndContinuity) {
    double worstTerm = 0.0, worstJump = 0.0, worstJumpPlus = 0.0, worstLinear = 0.0, worstSpeed = 0.0;
    bool capOk = true;
    const float taus[] = {-10.0f, -3.0f, -1.0f, 0.0f, 0.3f, 1.0f, 3.0f, 10.0f};
    const float gs[] = {-9.81f, -5.0f, -1.0f, 0.0f, 1.0f, 9.81f};
    for (float tau : taus)
        for (float g : gs) {
            const SheetFace f = hlsl::SheetFaceCoeffs(tau, g, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
            capOk = capOk && f.hc <= hlsl::kSheetMobilityCap && f.hc > 0.0f;
            for (int k = 0; k <= 200; ++k) {
                const float h = 2e-3f * k / 200.0f;
                const double he = std::min(h, f.hc);
                // No term of u(h) faster than the cap.
                worstTerm = std::max(worstTerm, std::fabs(f.a) * he / hlsl::kSheetSpeedCap);
                worstTerm = std::max(worstTerm, std::fabs(f.b) * he * he / hlsl::kSheetSpeedCap);
                worstSpeed = std::max(worstSpeed, std::fabs(static_cast<double>(hlsl::SheetVelocity(h, f))) / hlsl::kSheetSpeedCap);
                if (h > f.hc) { // above the cap q is the line through q(hc) = hc uc with slope ud
                    const double line = static_cast<double>(f.hc) * f.uc + (h - static_cast<double>(f.hc)) * f.ud;
                    const double scale = (std::fabs(static_cast<double>(f.uc)) + std::fabs(static_cast<double>(f.ud))) * h + 1e-12;
                    worstLinear = std::max(worstLinear, std::fabs(hlsl::SheetQ(h, f) - line) / scale);
                }
            }
            const float e = 1e-4f * f.hc;
            const double slope = std::max(std::fabs(QPrime(f.hc * 0.999, f)), std::fabs(static_cast<double>(f.ud))) + 1e-9;
            const double scale = 2.0 * e * slope + 1e-15;
            worstJump = std::max(worstJump, std::fabs(hlsl::SheetQ(f.hc + e, f) - hlsl::SheetQ(f.hc - e, f)) / scale);
            worstJumpPlus = std::max(worstJumpPlus, std::fabs(hlsl::SheetQPlus(f.hc + e, f) - hlsl::SheetQPlus(f.hc - e, f)) / scale);
        }
    std::printf("    greatest term speed / cap %.6f, greatest u(h) / cap %.4f, q and Q+ jump across hc over 2 eps q' %.3f and %.3f, "
                "above hc q off its line by %.1e\n",
                worstTerm, worstSpeed, worstJump, worstJumpPlus, worstLinear);
    RR_CHECK(capOk);
    RR_CHECK(worstTerm <= 1.0 + 1e-5);
    RR_CHECK(worstSpeed <= 2.0 + 1e-5); // the two terms together
    RR_CHECK(worstJump <= 1.01);
    RR_CHECK(worstJumpPlus <= 1.01);
    RR_CHECK(worstLinear <= 1e-5);
    // The plan's numbers: a 3 Pa shear caps the mobility at u_max / a = 0.2 mm; gravity at 20 deg rake leaves the 0.30 mm cap.
    RR_CHECK_NEAR(hlsl::SheetFaceCoeffs(3.0f, 0.0f, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap).hc, 0.2e-3, 1e-9);
    RR_CHECK_NEAR(hlsl::SheetFaceCoeffs(0.0f, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap).hc, 0.30e-3, 1e-9);
    // Deep water against the shear: 5 Pa up the glass at 20 deg rake caps the mobility at 0.12 mm, where the shear still wins; u(h)
    // turns at h* = -a / b = 0.81 mm. Above the cap q falls back to 0 there and below it beyond: deeper water runs down, as it
    // physically does, instead of climbing at the shear's capped speed. With shear and gravity the same way it moves at uc.
    const SheetFace up = hlsl::SheetFaceCoeffs(5.0f, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
    const double hStar = -up.a / up.b;
    std::printf("    5 Pa up against gravity: hc %.3f mm, uc %+.3f m/s, h* %.3f mm, deep slope %+.4f m/s; q(h*) %.1e, q(1 mm) %+.2e, "
                "q(5 mm) %+.2e m^2/s\n",
                up.hc * 1e3, up.uc, hStar * 1e3, up.ud, hlsl::SheetQ(static_cast<float>(hStar), up), hlsl::SheetQ(1e-3f, up), hlsl::SheetQ(5e-3f, up));
    RR_CHECK(up.uc > 0.0f && up.ud < 0.0f && up.ud >= -hlsl::kSheetSpeedCap);
    RR_CHECK(std::fabs(hlsl::SheetQ(static_cast<float>(hStar), up)) <= 1e-3 * up.hc * up.uc);
    RR_CHECK(hlsl::SheetQ(1e-3f, up) < 0.0f && hlsl::SheetQ(5e-3f, up) < hlsl::SheetQ(1e-3f, up));
    const SheetFace down = hlsl::SheetFaceCoeffs(-5.0f, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
    RR_CHECK(down.ud == down.uc);
    // 1 Pa up: gravity wins by hc (h* 0.16 mm), the water at hc runs down slowly; deeper water at gravity's speed at hc, b hc^2.
    const SheetFace weak = hlsl::SheetFaceCoeffs(1.0f, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
    RR_CHECK(weak.uc < 0.0f && weak.ud < weak.uc);
    RR_CHECK_NEAR(weak.ud, weak.b * weak.hc * weak.hc, 1e-6);
}

// Deep water's flux is continuous as the gravity along a face goes through 0: on the x faces it is the truck's roll and steering,
// near 0 and of either sign. Before the blend the deep slope jumped from uc (gravity 0 or with the shear) to about 0 (gravity a
// hair against it, h* far away): q(1 mm) fell 5 times at 3 Pa. The y faces of a windshield at speed (h* under 2 mm) keep the slope
// that brings q back to 0 at h*. And it is continuous where h* comes down through the cap (the second seam: the slope stepped from
// that secant's b hc^2 to uc, about 0 there - 0.28 m/s on a windshield's y faces at 1.84 Pa).
RR_TEST(SheetFlux_DeepSlopeIsContinuousInGravity) {
    double worstQ = 0.0, worstF = 0.0, worstStep = 0.0, worstAt = 0.0;
    bool crossed = false;
    const float noGravity = kGt - kGt; // 0, not folded into the header's (dead) division by the compiler
    for (float tau : {1.0f, 3.0f, 6.0f}) {
        const SheetFace f0 = hlsl::SheetFaceCoeffs(tau, noGravity, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
        for (float g : {-1e-3f, -1e-4f, 1e-4f, 1e-3f}) {
            const SheetFace f = hlsl::SheetFaceCoeffs(tau, g, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
            for (int k = 1; k <= 200; ++k) {
                const float h = 2e-3f * k / 200.0f;
                const double q0 = hlsl::SheetQ(h, f0);
                worstQ = std::max(worstQ, std::fabs(hlsl::SheetQ(h, f) - q0) / std::fabs(q0));
                const float hr = 0.5f * h;
                const double F0 = hlsl::SheetFluxEO(h, hr, f0);
                worstF = std::max(worstF, std::fabs(hlsl::SheetFluxEO(h, hr, f) - F0) / std::max(std::fabs(F0), 1e-9));
            }
        }
        // And no step in the deep slope as gravity grows against the shear from 1 mm/s^2 to 10 m/s^2: through the blend (h* 4 .. 2
        // mm) and through h* = hc.
        double last = hlsl::SheetFaceCoeffs(tau, -1e-3f, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap).ud;
        for (int k = 1; k <= 4000; ++k) {
            const float g = -1e-3f * std::pow(1e4f, k / 4000.0f);
            const SheetFace f = hlsl::SheetFaceCoeffs(tau, g, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
            const double step = std::fabs(f.ud - last);
            if (step > worstStep) {
                worstStep = step;
                worstAt = -f.a / f.b / f.hc;
            }
            last = f.ud;
            crossed = crossed || -f.a / f.b < f.hc;
        }
    }
    const SheetFace roll = hlsl::SheetFaceCoeffs(3.0f, -0.1f, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap); // 0.6 deg of roll
    const SheetFace up = hlsl::SheetFaceCoeffs(5.0f, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
    const double secant = -up.uc * up.hc / (-up.a / up.b - up.hc);
    std::printf("    gravity +-1e-4..1e-3 m/s^2 against 0, h to 2 mm, 1-6 Pa: q off by %.1e, F off by %.1e; largest step of the deep slope over "
                "4000 gravities to 10 m/s^2 %.4f m/s (at h* = %.2f hc; h* went under hc: %s); 3 Pa, -0.1 m/s^2: ud %+.3f (uc %+.3f), q(1 mm) "
                "%.2e m^2/s; 5 Pa up at 20 deg: ud %+.4f (secant %+.4f)\n",
                worstQ, worstF, worstStep, worstAt, crossed ? "yes" : "no", roll.ud, roll.uc, hlsl::SheetQ(1e-3f, roll), up.ud, secant);
    RR_CHECK(worstQ <= 1e-3);
    RR_CHECK(worstF <= 1e-3);
    RR_CHECK(crossed);
    RR_CHECK(worstStep <= 0.01);
    RR_CHECK_NEAR(up.ud, secant, 1e-6); // h* 0.82 mm: the y face's tuned slope stays
}

// The step rule's wave speed is the largest |q'| over the depths up to h (sampled finely here, both caps), never under it; with
// shear and gravity of opposite signs it is well under the two terms' sum, which the windshield at speed would otherwise pay in
// substeps.
RR_TEST(SheetFlux_WaveSpeedIsTheLargestCharacteristic) {
    double worstUnder = 0.0, worstOver = 0.0, mixedRatio = 1.0;
    const float taus[] = {-10.0f, -3.0f, -1.0f, -0.3f, 0.0f, 0.3f, 1.0f, 3.0f, 10.0f};
    const float gs[] = {-9.81f, -kGt, -3.0f, 0.0f, 3.0f, kGt, 9.81f};
    for (int caps = 0; caps < 2; ++caps)
        for (float tau : taus)
            for (float g : gs) {
                const SheetFace f = hlsl::SheetFaceCoeffs(tau, g, caps ? 0.35e-3f : hlsl::kSheetMobilityCap, caps ? 0.0f : hlsl::kSheetSpeedCap);
                for (float h : {10e-6f, 50e-6f, 0.1e-3f, 0.2e-3f, 0.3e-3f, 0.5e-3f, 1.0e-3f}) {
                    const double speed = hlsl::SheetWaveSpeed(h, f);
                    double sampled = std::fabs(static_cast<double>(f.ud)) * (h > f.hc ? 1.0 : 0.0);
                    const double he = std::min(h, f.hc);
                    for (int k = 0; k <= 4000; ++k) sampled = std::max(sampled, std::fabs(QPrime(he * k / 4000.0, f)));
                    const double scale = (2.0 * std::fabs(f.a) + 3.0 * std::fabs(f.b) * he) * he + 1e-12;
                    worstUnder = std::max(worstUnder, (sampled - speed) / scale); // must not be under the true largest |q'|
                    worstOver = std::max(worstOver, (speed - sampled) / scale);   // nor (much) over it
                    if (f.a * f.b < 0.0f && h == 0.3e-3f && caps == 0) mixedRatio = std::min(mixedRatio, speed / scale);
                }
            }
    // The windshield at 80-130 km/h: 3 Pa up the glass against gravity at 20 deg rake.
    const SheetFace w = hlsl::SheetFaceCoeffs(3.0f, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap);
    const double sum = (2.0 * std::fabs(w.a) + 3.0 * std::fabs(w.b) * w.hc) * w.hc;
    std::printf("    wave speed vs the sampled largest |q'|: under by %.1e, over by %.1e of the terms' sum; mixed signs at 0.3 mm: as low as "
                "%.2f of the sum; 3 Pa against gravity: %.3f m/s against the sum's %.3f m/s\n",
                worstUnder, worstOver, mixedRatio, hlsl::SheetWaveSpeed(1e-3f, w), sum);
    RR_CHECK(worstUnder <= 1e-6);
    RR_CHECK(worstOver <= 1e-3);
    RR_CHECK(mixedRatio < 0.5);
    RR_CHECK(hlsl::SheetWaveSpeed(1e-3f, w) < 0.5 * sum);
}

// ---- plan 9.1 test 3: the gate
RR_TEST(SheetFlux_GateOpensAtTheAdvancingDepth) {
    // The depth (m) of a uniform donor row at which the gate is at `level`, for a front running down the glass (g along it).
    auto openingDepth = [](float level, float sigma, float g, float hRecv, float film) {
        float lo = 0.0f, hi = 2e-3f;
        for (int k = 0; k < 60; ++k) {
            const float mid = 0.5f * (lo + hi);
            const float gate = hlsl::SheetGate(std::max(mid, hlsl::kSheetWetDepth), hRecv, hlsl::SheetFrontDrive(mid, g, 0.0f),
                                               hlsl::SheetFrontResistance(sigma, 0.333f, hRecv, film));
            (gate < level ? lo : hi) = mid;
        }
        return 0.5 * (lo + hi);
    };
    auto gateAt = [](float h, float m) {
        return hlsl::SheetGate(h, 0.0f, hlsl::SheetFrontDrive(h, kGt, 0.0f), hlsl::SheetFrontResistance(0.072f, 0.333f * m, 0.0f, 0.0f));
    };
    // The weights of the along-line average: 1 2 3 4 3 2 1 over 16.
    double wsum = 0.0;
    for (int k = -hlsl::kSheetGateReach; k <= hlsl::kSheetGateReach; ++k) wsum += hlsl::SheetGateWeight(k);
    RR_CHECK_NEAR(wsum, 1.0, 1e-7);
    RR_CHECK_NEAR(hlsl::SheetGateWeight(0), 4.0 / 16.0, 1e-9);
    RR_CHECK_NEAR(hlsl::SheetGateWeight(3), 1.0 / 16.0, 1e-9);

    const double h50 = openingDepth(0.5f, 0.072f, kGt, 0.0f, 0.0f);       // D/R = 1
    const double h50s = openingDepth(0.5f, 0.0728f, kGt, 0.0f, 0.0f);     // the cfg's default surface tension
    const double h50v = openingDepth(0.5f, 0.072f, 9.81f, 0.0f, 0.0f);    // vertical glass
    const double h0 = openingDepth(1e-6f, 0.072f, kGt, 0.0f, 0.0f);       // first opening
    const double h1 = openingDepth(1.0f - 1e-6f, 0.072f, kGt, 0.0f, 0.0f); // fully open
    const double hFilm = openingDepth(0.5f, 0.072f, kGt, 0.0f, 20e-6f);   // prewet by 20 um of film
    const double hTrail = openingDepth(0.5f, 0.072f, kGt, hlsl::kSheetTrailDepth, 0.0f); // the 5 um a receding line leaves
    const double hDamp = openingDepth(0.5f, 0.072f, kGt, 0.5f * hlsl::kSheetWetDepth, 0.0f); // 12.5 um of sheet water
    std::printf("    default glass (sigma 0.072, dcos 0.333, l 9 mm, rake 20 deg): opens %.4f mm (D/R 1), first %.4f, fully %.4f mm; "
                "sigma 0.0728 %.4f mm; vertical %.4f mm\n",
                h50 * 1e3, h0 * 1e3, h1 * 1e3, h50s * 1e3, h50v * 1e3);
    std::printf("    prewet: film 20 um %.4f mm (x%.3f), sheet 5 um %.4f mm (x%.3f), sheet 12.5 um %.4f mm (x%.3f); m(x) 0.7 / 1.3: %.4f / "
                "%.4f mm\n",
                hFilm * 1e3, hFilm / h50, hTrail * 1e3, hTrail / h50, hDamp * 1e3, hDamp / h50, h50 * 0.7e3, h50 * 1.3e3);
    RR_CHECK_RANGE(h50, 0.29e-3 * 0.95, 0.29e-3 * 1.05);
    RR_CHECK_RANGE(h50s, 0.29e-3 * 0.95, 0.29e-3 * 1.05);
    RR_CHECK(gateAt(0.23e-3f, 1.0f) == 0.0f);
    RR_CHECK(gateAt(0.20e-3f, 1.0f) == 0.0f);
    RR_CHECK(gateAt(0.35e-3f, 1.0f) == 1.0f);
    RR_CHECK(gateAt(0.50e-3f, 1.0f) == 1.0f);
    RR_CHECK(gateAt(0.29e-3f, 1.0f) > 0.0f && gateAt(0.29e-3f, 1.0f) < 1.0f);
    RR_CHECK_NEAR(hFilm / h50, 0.5, 0.005);
    // Sheet water under the wet depth wets the glass: from 10 um on it leaves a tenth of the resistance (half that at the trail film).
    RR_CHECK_NEAR(hTrail / h50, 0.55, 0.005);
    RR_CHECK_NEAR(hDamp / h50, 0.1, 0.005);
    // Not a front: a wet receiver, a donor whose water does not flow (under kSheetPrewetSheetDepth), nothing resisting (off the glass).
    RR_CHECK(hlsl::SheetGate(0.1e-3f, 30e-6f, 0.0f, 1.0f) == 1.0f);
    RR_CHECK(hlsl::SheetGate(5e-6f, 0.0f, 0.0f, 1.0f) == 1.0f);
    RR_CHECK(hlsl::SheetGate(0.1e-3f, 0.0f, 0.0f, 0.0f) == 1.0f);
    // A film from 10 um on flows, and is a front where it would enter drier glass: with nothing pushing it, held.
    RR_CHECK(hlsl::SheetGate(20e-6f, 0.0f, 0.0f, 1.0f) == 0.0f);
    // Shear pushing the other way holds a front that gravity alone would release.
    RR_CHECK(hlsl::SheetGate(0.4e-3f, 0.0f, hlsl::SheetFrontDrive(0.4e-3f, kGt, -2.0f),
                             hlsl::SheetFrontResistance(0.072f, 0.333f, 0.0f, 0.0f)) == 0.0f);
}

// ---- plan 9.1 test 4: entropy mobility
RR_TEST(SheetFlux_EntropyMobility) {
    double worstEq = 0.0, worstMean = 0.0;
    bool bounded = true, symmetric = true;
    const float hs[] = {1e-5f, 2.5e-5f, 1e-4f, 2e-4f, 3e-4f, 1e-3f};
    for (float a : hs) {
        const double m3 = static_cast<double>(a) * a * a / (3.0 * hlsl::kSheetViscosity);
        worstEq = std::max(worstEq, std::fabs(hlsl::SheetMobility(a, a) - m3) / m3);
        RR_CHECK(hlsl::SheetMobility(a, 0.0f) == 0.0f);
        for (float b : hs) {
            const double mab = hlsl::SheetMobility(a, b);
            symmetric = symmetric && mab == hlsl::SheetMobility(b, a);
            const double ma = m3, mb = static_cast<double>(b) * b * b / (3.0 * hlsl::kSheetViscosity);
            bounded = bounded && mab >= std::min(ma, mb) * (1 - 1e-6) && mab <= std::max(ma, mb) * (1 + 1e-6);
            if (a != b) { // (b - a) / integral of ds / M(s), M = s^3 / (3 mu), in double
                const double inv = 1.5 * hlsl::kSheetViscosity * (1.0 / (static_cast<double>(a) * a) - 1.0 / (static_cast<double>(b) * b));
                worstMean = std::max(worstMean, std::fabs(mab - (static_cast<double>(b) - a) / inv) / mab);
            }
        }
    }
    std::printf("    M(h,h) vs h^3/(3 mu): %.1e; M vs (hj - hi) / integral ds/M: %.1e\n", worstEq, worstMean);
    RR_CHECK(hlsl::SheetMobility(0.0f, 0.0f) == 0.0f);
    RR_CHECK(worstEq <= 1e-6);
    RR_CHECK(worstMean <= 1e-5);
    RR_CHECK(bounded);
    RR_CHECK(symmetric);
}

// ---- plan 9.1 test 5a: dam break, the front of a released band against the kinematic wave
RR_TEST(SheetFlux_DamBreakFrontFollowsTheKinematicWave) {
    // x_f^(3/2) = 1.5 V sqrt(3 b t), b = rho g_t / (3 mu); depth at the front sqrt(x_f / (3 b t)).
    const int rows = 13;
    const double dy = 1.0 / 256.0, h0 = 0.30e-3, V = h0 * rows * dy;
    const double b = hlsl::kSheetDensity * kGt / (3.0 * hlsl::kSheetViscosity);
    auto front = [&](double t) { return std::pow(1.5 * V * std::sqrt(3.0 * b * t), 2.0 / 3.0); };
    for (float fps : {60.0f, 30.0f, 15.0f}) {
        SheetRefConfig c = GlassConfig(16, 256);
        c.gate = false;
        c.retract = false;
        c.pinMap = false;
        SheetReference s(c);
        for (int j = 256 - rows; j < 256; ++j)
            for (int i = 0; i < 16; ++i) s.Depth()[s.Index(i, j)] = static_cast<float>(h0);
        const int k05 = static_cast<int>(std::lround(0.5 * fps)), k10 = static_cast<int>(std::lround(1.0 * fps));
        for (int k = 1; k <= k10; ++k) {
            s.Frame(1.0f / fps);
            if (k != k05 && k != k10) continue;
            const double t = k / static_cast<double>(fps);
            int jmin = 256;
            double hmax = 0.0;
            for (int j = 0; j < 256; ++j) {
                const float h = s.Depth()[s.Index(8, j)];
                if (h > hlsl::kSheetWetDepth) jmin = std::min(jmin, j);
                hmax = std::max(hmax, static_cast<double>(h));
            }
            const double xf = (256 - jmin) * dy, xa = front(t);
            std::printf("    %2.0f fps t %.3f s: front %.2f cm (kinematic wave %.2f cm, %+.1f %%), front depth %.3f mm (%.3f mm), water %+.1e\n",
                        fps, t, xf * 100.0, xa * 100.0, (xf / xa - 1.0) * 100.0, hmax * 1e3, std::sqrt(xa / (3.0 * b * t)) * 1e3,
                        s.Balance() / s.Initial());
            RR_CHECK_RANGE(xf / xa, 0.95, 1.05);
            if (fps == 60.0f) RR_CHECK_RANGE(xf, (k == k05 ? 0.134 : 0.169) * 0.95, (k == k05 ? 0.134 : 0.169) * 1.05);
        }
        RR_CHECK(std::fabs(s.Balance() / s.Initial()) <= 1e-6);
    }
}

// ---- plan 9.1 test 5b: positivity and mass under random steps, every rule on
RR_TEST(SheetFlux_StaysPositiveAndConservesUnderRandomSteps) {
    SheetRefConfig c = GlassConfig(40, 40);
    c.courantCap = false; // the positivity limiter alone (the Courant cap would hold the CFL-4 run under the scheme's limit: SheetFlux_CourantCap*)
    SheetReference s(c);
    std::mt19937 rng(20261105u);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    auto randomDepth = [&]() {
        const float r = u01(rng);
        if (r < 0.3f) return 0.0f;                              // dry
        if (r < 0.5f) return hlsl::kSheetWetDepth * u01(rng);   // film-level
        const float t = u01(rng);
        return hlsl::kSheetWetDepth + 1.2e-3f * t * t;          // wet, up to 1.2 mm
    };
    for (auto& h : s.Depth()) h = randomDepth();
    // New forces: shear of +-5 Pa per cell and gravity in any direction along the glass, so a and b take every sign.
    auto randomForces = [&]() {
        for (auto& t : s.Shear()) t = float2(10.0f * (u01(rng) - 0.5f), 10.0f * (u01(rng) - 0.5f));
        const float ang = 6.2831853f * u01(rng), gt = 9.81f * u01(rng);
        s.SetGravity(float2(gt * std::cos(ang), gt * std::sin(ang)), std::sqrt(std::max(9.81f * 9.81f - gt * gt, 0.0f)));
    };
    randomForces();
    s.ResetLedger();
    const float invDx2 = 1.0f / (c.dx * c.dx), invDy2 = 1.0f / (c.dy * c.dy);
    auto run = [&](int steps, float cfl) {
        for (int k = 0; k < steps; ++k) {
            if (k % 250 == 249) randomForces();
            if (k % 500 == 499) {
                std::vector<float> dep(s.Depth().size(), 0.0f);
                for (auto& d : dep) d = u01(rng) < 0.1f ? 0.5e-3f * u01(rng) : 0.0f;
                s.Deposit(dep);
            }
            const float rate = s.StateRate();
            const float dtCap = hlsl::SheetCapillaryStep(s.MaxDepth(), c.hCap, c.sigma, invDx2, invDy2);
            s.Substep(std::min({cfl / std::max(rate, 1e-6f), dtCap, 0.02f}));
            if (k % 10 == 9) s.Events(1.0f / 60.0f);
        }
    };
    run(10000, 0.6f);
    const auto& l = s.Ledger();
    const double throughput = s.Initial() + l.deposited;
    const double drift = s.Balance() / throughput;
    std::printf("    CFL 0.6, 10000 substeps: min raw depth %.3e m, clamped %.3e m^3, drift %+.2e of %.1f uL, limited cell-steps %lld, "
                "beads %lld (%.1f uL), film %.1f uL, out %.1f uL, wet %.1f %%\n",
                l.minRaw, l.clamped, drift, throughput * 1e9, l.limitedCells, l.beads, l.beadVolume * 1e9, l.film * 1e9, l.out * 1e9,
                WetShare(s) * 100.0);
    RR_CHECK(l.substeps == 10000);
    RR_CHECK(l.minRaw >= 0.0);
    RR_CHECK(l.clamped == 0.0);
    RR_CHECK(std::fabs(drift) <= 1e-6);
    // At CFL 0.6 the limiter hardly ever has to act. Far past any stable Courant number it acts all the time, and still keeps every
    // depth >= 0 and the water conserved (the state is no longer accurate there, only positive).
    const long long limitedBefore = l.limitedCells;
    run(2000, 4.0f);
    const double drift2 = s.Balance() / (s.Initial() + l.deposited);
    std::printf("    then CFL 4, 2000 substeps: min raw depth %.3e m, clamped %.3e m^3, drift %+.2e, limited cell-steps %lld\n", l.minRaw,
                l.clamped, drift2, l.limitedCells - limitedBefore);
    RR_CHECK(l.limitedCells - limitedBefore > 100);
    RR_CHECK(l.minRaw >= 0.0);
    RR_CHECK(l.clamped == 0.0);
    RR_CHECK(std::fabs(drift2) <= 1e-6);
}

// The limiter alone against a step a hundred times too long: every cell gives at most what it holds.
RR_TEST(SheetFlux_LimiterHoldsAHugeStep) {
    SheetRefConfig c = GlassConfig(8, 8);
    c.gate = false;        // let everything flow
    c.courantCap = false;  // the limiter alone
    SheetReference s(c);
    for (auto& h : s.Depth()) h = 0.5e-3f;
    s.SetShear(float2(2.0f, 1.0f));
    s.ResetLedger();
    const float rate = s.StateRate();
    s.Substep(0.5f); // CFL = 0.5 s x rate
    const auto& l = s.Ledger();
    std::printf("    one substep at CFL %.0f: limited cells %lld of 64, min raw depth %.3e m, clamped %.1e m^3, out %.1f of %.1f uL, "
                "water %+.1e\n",
                0.5f * rate, l.limitedCells, l.minRaw, l.clamped, l.out * 1e9, s.Initial() * 1e9, s.Balance() / s.Initial());
    RR_CHECK(0.5f * rate > 50.0f);
    RR_CHECK(l.limitedCells >= 32);
    RR_CHECK(l.minRaw >= 0.0);
    RR_CHECK(l.clamped == 0.0);
    RR_CHECK(l.out > 0.0);
    RR_CHECK(std::fabs(s.Balance() / s.Initial()) <= 1e-6);
}

// ---- plan 9.2: uniform sheets do not grow, parked and sheared, 10 to 144 fps
RR_TEST(SheetFlux_UniformSheetsDoNotGrow) {
    struct Case {
        float h0, tau, fps;
    };
    std::vector<Case> cases;
    for (float h0 : {0.05f, 0.15f, 0.25f, 0.35f, 0.5f, 1.0f})
        for (float fps : {144.0f, 60.0f, 30.0f, 15.0f, 10.0f}) cases.push_back({h0, 0.0f, fps});
    for (float tau : {3.0f, 10.0f})
        for (float h0 : {0.05f, 0.1f, 0.3f})
            for (float fps : {60.0f, 15.0f}) cases.push_back({h0, tau, fps});
    double worstRatio = 0.0, worstMass = 0.0;
    for (const auto& k : cases) {
        SheetRefConfig c = GlassConfig(32, 32);
        c.periodic = true;
        c.gate = false;
        c.retract = false;
        SheetReference s(c);
        s.SetShear(float2(0.0f, k.tau));
        std::mt19937 rng(1u);
        std::normal_distribution<float> n01(0.0f, 1.0f);
        for (auto& h : s.Depth()) h = k.h0 * 1e-3f * (1.0f + 0.01f * n01(rng));
        const double s0 = Stddev(s.Depth()), v0 = s.Volume();
        int stepsMax = 0;
        long long steps = 0;
        const int frames = static_cast<int>(2.0f * k.fps);
        for (int f = 0; f < frames; ++f) {
            const int n = s.Frame(1.0f / k.fps);
            steps += n;
            stepsMax = std::max(stepsMax, n);
        }
        const double s1 = Stddev(s.Depth()), mass = s.Volume() / v0 - 1.0;
        worstRatio = std::max(worstRatio, s1 / s0);
        worstMass = std::max(worstMass, std::fabs(mass));
        std::printf("    h0 %.2f mm tau %4.1f Pa %3.0f fps: std %.5f -> %.5f mm (x%.2f), max %.4f mm, mass %+.1e, steps %.1f/%d\n", k.h0,
                    k.tau, k.fps, s0 * 1e3, s1 * 1e3, s1 / s0, s.MaxDepth() * 1e3, mass, static_cast<double>(steps) / frames, stepsMax);
        RR_CHECK(s1 < s0);
    }
    std::printf("    worst std ratio %.3f, worst mass error %.1e\n", worstRatio, worstMass);
    RR_CHECK(worstMass <= 1e-6);
}

// ---- plan 9.2: frame-rate independence of a fed band (fps_test.py), and slow motion past the step cap
RR_TEST(SheetFlux_FedBandIsFrameRateIndependent) {
    const int nx = kBandNx, ny = kBandNy;
    const BandResult r144 = FedBand(144.0f, nx, ny, 4.0f), r30 = FedBand(30.0f, nx, ny, 4.0f);
    const BandResult& r60 = Band60();
    PrintBand("rate now ", 144.0f, r144);
    PrintBand("rate now ", 60.0f, r60);
    PrintBand("rate now ", 30.0f, r30);
    const double reachLo = std::min({r144.reach, r60.reach, r30.reach}), reachHi = std::max({r144.reach, r60.reach, r30.reach});
    const double wetLo = std::min({r144.wet, r60.wet, r30.wet}), wetHi = std::max({r144.wet, r60.wet, r30.wet});
    std::printf("    30/60/144 fps spread: reach %.2f %%, wet share %.2f %%\n", (reachHi / reachLo - 1.0) * 100.0,
                (wetHi / wetLo - 1.0) * 100.0);
    RR_CHECK(reachLo > 0.05);
    RR_CHECK(reachHi / reachLo - 1.0 <= 0.02);
    RR_CHECK(wetHi / wetLo - 1.0 <= 0.02);
    for (const BandResult* r : {&r144, &r60, &r30}) {
        RR_CHECK(std::fabs(r->balance / r->in) <= 1e-6);
        RR_CHECK(r->minRaw >= 0.0 && r->clamped == 0.0);
        RR_CHECK(r->stepsMax < hlsl::kSheetMaxSubsteps);
        RR_CHECK_NEAR(r->simulated, 4.0, 1e-3);
    }
    // The host's rule (plan 4.5): the rate read back 3 frames late, the last rate decaying, this frame's deposit.
    const BandResult h60 = FedBand(60.0f, nx, ny, 4.0f, SheetRefConfig::Rate::Host);
    const BandResult h30 = FedBand(30.0f, nx, ny, 4.0f, SheetRefConfig::Rate::Host);
    PrintBand("host rule", 60.0f, h60);
    PrintBand("host rule", 30.0f, h30);
    for (const BandResult* r : {&h60, &h30}) {
        RR_CHECK(std::fabs(r->reach / r60.reach - 1.0) <= 0.02);
        RR_CHECK(std::fabs(r->balance / r->in) <= 1e-6);
        RR_CHECK(r->minRaw >= 0.0 && r->clamped == 0.0);
    }
}

// The worst growth of the noise on uniform sheets 0.05-1 mm, parked and under 3 Pa, at 15-144 fps (2 s each), stepped at `courant`
// times the sheet's own rate (so a Courant number over the presets' stands for a rate that grew within the host's lag); the worst mass
// error.
struct UniformResult {
    double worstRatio = 0.0, worstMass = 0.0;
};
UniformResult UniformSheetsAt(float courant) {
    UniformResult u;
    for (float tau : {0.0f, 3.0f})
        for (float h0 : {0.05f, 0.15f, 0.3f, 0.5f, 1.0f})
            for (float fps : {144.0f, 60.0f, 30.0f, 15.0f}) {
                SheetRefConfig c = GlassConfig(32, 32);
                c.periodic = true;
                c.gate = false;
                c.retract = false;
                c.courant = courant;
                SheetReference s(c);
                s.SetShear(float2(0.0f, tau));
                std::mt19937 rng(3u);
                std::normal_distribution<float> n01(0.0f, 1.0f);
                for (auto& h : s.Depth()) h = h0 * 1e-3f * (1.0f + 0.01f * n01(rng));
                s.ResetLedger();
                const double s0 = Stddev(s.Depth()), v0 = s.Volume();
                for (int f = 0; f < static_cast<int>(2.0f * fps); ++f) s.Frame(1.0f / fps);
                const double ratio = Stddev(s.Depth()) / s0, mass = std::fabs(s.Volume() / v0 - 1.0);
                u.worstRatio = std::max(u.worstRatio, ratio);
                u.worstMass = std::max(u.worstMass, mass);
                if (!(ratio < 1.0)) std::printf("    Courant %.2f grows: h0 %.2f mm tau %.0f Pa %3.0f fps: std x%.3f\n", courant, h0, tau, fps, ratio);
            }
    return u;
}

// The presets step at kSheetPresetCourant (src/graphics/rain_system.cpp PresetFor; the solver's own rule takes 0.48): uniform sheets
// parked and sheared decay clearly at 15-144 fps (to at most 0.6 of their noise in 2 s), and still decay at 0.75 - the presets' number
// met by a rate 7 % above the one the frame was stepped with; the onset of growth lies between 0.75 and 0.80 (thin sheets under 3 Pa at
// 15 fps) -, and the fed band, with the host's rate read back 3 and 4 frames late, reaches as far at 30, 60 and 144 fps as at the solver's
// own rule, with the water kept.
RR_TEST(SheetFlux_PresetsCourantIsStable) {
    const float courant = hlsl::kSheetPresetCourant;
    for (float c : {courant, 0.75f}) {
        const UniformResult u = UniformSheetsAt(c);
        std::printf("    Courant %.2f: uniform sheets 0.05-1 mm, parked and 3 Pa, 15-144 fps: worst std ratio %.3f, mass error %.1e\n", c, u.worstRatio,
                    u.worstMass);
        RR_CHECK(u.worstRatio < (c == courant ? 0.6 : 1.0));
        RR_CHECK(u.worstMass <= 1e-6);
    }
    const BandResult& own = Band60();
    BandResult r[3];
    const float rates[3] = {144.0f, 60.0f, 30.0f};
    for (int k = 0; k < 3; ++k) {
        r[k] = FedBand(rates[k], kBandNx, kBandNy, 4.0f, SheetRefConfig::Rate::Host, courant);
        PrintBand("presets'  ", rates[k], r[k]);
        RR_CHECK(std::fabs(r[k].balance / r[k].in) <= 1e-6);
        RR_CHECK(r[k].minRaw >= 0.0 && r[k].clamped == 0.0);
        RR_CHECK(std::fabs(r[k].reach / own.reach - 1.0) <= 0.03);
    }
    for (float fps : {30.0f, 15.0f}) { // the rate 4 frames old (a GPU further behind: 133 ms at 30 Hz, 267 ms at 15 Hz)
        const BandResult late = FedBand(fps, kBandNx, kBandNy, 4.0f, SheetRefConfig::Rate::Host, courant, 4);
        PrintBand("4 late    ", fps, late);
        RR_CHECK(std::fabs(late.balance / late.in) <= 1e-6);
        RR_CHECK(late.minRaw >= 0.0 && late.clamped == 0.0);
        RR_CHECK(late.maxDepth <= 1.15 * own.maxDepth); // no blow-up
        if (fps == 30.0f) RR_CHECK(std::fabs(late.reach / own.reach - 1.0) <= 0.03);
    }
    const double lo = std::min({r[0].reach, r[1].reach, r[2].reach}), hi = std::max({r[0].reach, r[1].reach, r[2].reach});
    const double own30 = FedBand(30.0f, kBandNx, kBandNy, 4.0f, SheetRefConfig::Rate::Host).stepsMean;
    std::printf("    30/60/144 fps reach spread %.2f %% (the solver's own rule at 60 fps: %.2f cm); substeps at 30 fps %.1f against the solver's "
                "own %.1f\n",
                (hi / lo - 1.0) * 100.0, own.reach * 100.0, r[2].stepsMean, own30);
    RR_CHECK(hi / lo - 1.0 <= 0.02);
    RR_CHECK(r[2].stepsMean < 0.75 * own30); // a quarter fewer substeps than the solver's own 0.48
}

// The Courant cap (common/sheet_flux.hlsli SheetCourantFactor): while a sheet thickens faster than the host's rate, read back 3 frames
// late, follows it - a hit's flux rising to 300 um/s in 0.3 s under the air's 1.2 Pa, and a converging flow (the air's 2 Pa toward the
// glass's middle column from either side, on a 0.06 mm sheet: the middle thickens within a frame) -, stepped at the presets' Courant
// number at 15, 30 and 60 fps, every frame meets a Courant number of at most kSheetCourantCap (under 1), the rate the step rule takes
// still the uncapped one; without the cap the same frames met more than 1. The water is kept and no depth goes under 0.
RR_TEST(SheetFlux_CourantCapFollowsAThickeningSheet) {
    float worstWith = 0.0f, worstWanted = 0.0f, worstWithout = 0.0f;
    for (int scene = 0; scene < 2; ++scene)
        for (float fps : {15.0f, 30.0f, 60.0f})
            for (int cap = 0; cap < 2; ++cap) {
                SheetRefConfig c = GlassConfig(64, 48);
                c.rate = SheetRefConfig::Rate::Host;
                c.hostLag = 3;
                c.courant = hlsl::kSheetPresetCourant;
                c.courantCap = cap == 1;
                c.pinMap = false;
                SheetReference s(c);
                const float dt = 1.0f / fps;
                std::vector<float> dep(static_cast<size_t>(c.nx) * c.ny, 0.0f);
                if (scene == 0) {
                    s.SetShear(float2(0.3f, 1.2f));
                } else {
                    for (int j = 0; j < c.ny; ++j)
                        for (int i = 0; i < c.nx; ++i) {
                            s.Shear()[s.Index(i, j)] = float2(i < c.nx / 2 ? 2.0f : -2.0f, 0.4f);
                            s.Depth()[s.Index(i, j)] = 0.06e-3f;
                        }
                }
                s.ResetLedger();
                float seen = 0.0f, wanted = 0.0f;
                for (int k = 0; k < static_cast<int>(1.2f * fps); ++k) {
                    const float t = (k + 0.5f) * dt;
                    const bool laying = scene == 0 && t < 0.6f;
                    if (laying) {
                        const float flux = 300e-6f * std::min(t / 0.3f, 1.0f); // m/s
                        for (int j = 0; j < c.ny; ++j)
                            for (int i = 0; i < c.nx; ++i)
                                dep[s.Index(i, j)] = flux * dt * (0.4f + 1.2f * (0.5f + 0.5f * std::sin(0.4f * i + 0.7f * j)));
                    }
                    s.Frame(dt, laying ? &dep : nullptr);
                    seen = std::max(seen, s.LastCourant());
                    wanted = std::max(wanted, s.LastCourantWanted());
                }
                const auto& l = s.Ledger();
                std::printf("    %s, %2.0f fps, %s cap: Courant met %.3f (without the cap it would be %.3f), capped cells %lld, deepest %.3f mm; water %+.1e\n",
                            scene == 0 ? "a hit       " : "converging  ", fps, cap ? "with the" : "no", seen, wanted, l.courantCapped, s.MaxDepth() * 1e3,
                            s.Balance() / (s.Initial() + l.deposited));
                RR_CHECK(l.minRaw >= 0.0 && l.clamped == 0.0);
                RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + l.deposited));
                if (cap == 1) {
                    worstWith = std::max(worstWith, seen);
                    worstWanted = std::max(worstWanted, wanted);
                } else {
                    worstWithout = std::max(worstWithout, seen);
                }
            }
    std::printf("    worst Courant met: %.3f with the cap (%.3f wanted), %.3f without it\n", worstWith, worstWanted, worstWithout);
    RR_CHECK(worstWith <= hlsl::kSheetCourantCap + 1e-4f);
    RR_CHECK(worstWithout > 1.0f);
    // The host's safe depth (src/graphics/rain_system.cpp): no cell shallower reaches the cap, whatever its shear up to the strongest.
    const float invDx = 512.0f / 2.3f, invDy = 256.0f / 1.05f, dtSub = 1.0f / 60.0f / 3.0f;
    volatile float lateral = 0.0f; // no gravity across the glass's x (read at run time: a constant 0 makes the compiler warn of the
    const float gx = lateral;      // face's guarded division)
    for (float tauMax : {0.5f, 1.5f, 3.0f}) {
        float safe = 1.0f;
        for (int s8 = 1; s8 <= 8; ++s8) {
            const float tau = tauMax * static_cast<float>(s8) / 8.0f;
            // (as the host takes them: on each axis the shear along gravity - none across the glass's x)
            safe = std::min(safe, 0.9f * hlsl::SheetCourantSafeDepth(hlsl::SheetFaceCoeffs(tau, gx, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap),
                                                                       hlsl::SheetFaceCoeffs(-tau, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap),
                                                                       invDx, invDy, dtSub));
        }
        float worst = 0.0f;
        for (int a = 0; a <= 100; ++a)
            for (int b = 0; b <= 100; ++b) {
                const float tx = tauMax * (a / 50.0f - 1.0f), ty = tauMax * (b / 50.0f - 1.0f);
                if (tx * tx + ty * ty > tauMax * tauMax) continue;
                const float rate = hlsl::SheetCellRate(std::min(safe, 1.0f), hlsl::SheetFaceCoeffs(tx, gx, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap),
                                                       hlsl::SheetFaceCoeffs(ty, -kGt, hlsl::kSheetMobilityCap, hlsl::kSheetSpeedCap), invDx, invDy);
                worst = std::max(worst, rate * dtSub);
            }
        std::printf("    strongest shear %.1f Pa: safe depth %.4f mm, the most a cell that deep meets %.3f\n", tauMax, std::min(safe, 1.0f) * 1e3, worst);
        RR_CHECK(worst <= hlsl::kSheetCourantCap);
    }
}

// The Courant cap holds the scheme where the step rule fell behind (the review's R4S-7): (a) a cell whose rate passes the cap over the substep
// has every face flux scaled by kSheetCourantCap over its Courant number (a uniform sheared sheet stepped at Courant 1.0, where the limiter
// does not bind: the capped faces are the uncapped ones times 0.72 to float rounding - this fails if the factor is not applied); (b) the
// same uniform sheets with a seeded noise, stepped at Courant 1.0 by a step rule that plans too long a substep for 10 frames and more: the
// noise decays with the cap (the cells move at 0.72) and grows without it.
RR_TEST(SheetFlux_CourantCapHoldsTheScheme) {
    // (a) the factor on the faces
    {
        SheetRefConfig c = GlassConfig(16, 16);
        c.periodic = true;
        c.gate = false;
        c.retract = false;
        c.pinMap = false;
        const float tau = 3.0f, h0 = 0.15e-3f;
        const float invDx = 1.0f / c.dx, invDy = 1.0f / c.dy;
        const float rate = hlsl::SheetCellRate(h0, hlsl::SheetFaceCoeffs(0.0f, 0.0f, c.hCap, c.uMax), hlsl::SheetFaceCoeffs(tau, -kGt, c.hCap, c.uMax),
                                               invDx, invDy);
        const float dt = 1.0f / rate; // Courant 1.0
        std::vector<float> faces[2];
        for (int cap = 0; cap < 2; ++cap) {
            c.courantCap = cap == 1;
            SheetReference s(c);
            s.SetShear(float2(0.0f, tau));
            for (auto& h : s.Depth()) h = h0;
            s.Substep(dt);
            faces[cap] = s.FacesY();
        }
        double worst = 0.0, biggest = 0.0;
        for (size_t k = 0; k < faces[0].size(); ++k) {
            worst = std::max(worst, static_cast<double>(std::fabs(faces[1][k] - hlsl::kSheetCourantCap * faces[0][k])));
            biggest = std::max(biggest, static_cast<double>(std::fabs(faces[0][k])));
        }
        std::printf("    a uniform 0.15 mm sheet under 3 Pa at Courant 1.0: faces %.3e m^2/s without the cap, capped/uncapped off by %.1e (factor %.2f)\n",
                    biggest, worst / biggest, hlsl::kSheetCourantCap);
        RR_CHECK(biggest > 0.0);
        RR_CHECK(worst <= 1e-5 * biggest);
    }
    // (b) stability where the plan runs at Courant 1.0
    double worstWith = 0.0, worstWithout = 0.0;
    for (float h0 : {0.05f, 0.15f})
        for (float fps : {60.0f, 15.0f})
            for (int cap = 0; cap < 2; ++cap) {
                SheetRefConfig c = GlassConfig(32, 32);
                c.periodic = true;
                c.gate = false;
                c.retract = false;
                c.pinMap = false;
                c.courant = 1.0f; // the step rule plans a substep at Courant 1.0
                c.courantCap = cap == 1;
                SheetReference s(c);
                s.SetShear(float2(0.0f, 3.0f));
                std::mt19937 rng(5u);
                std::normal_distribution<float> n01(0.0f, 1.0f);
                for (auto& h : s.Depth()) h = h0 * 1e-3f * (1.0f + 0.01f * n01(rng));
                s.ResetLedger();
                const double s0 = Stddev(s.Depth());
                float met = 0.0f;
                const int frames = std::max(10, static_cast<int>(2.0f * fps));
                for (int f = 0; f < frames; ++f) {
                    s.Frame(1.0f / fps);
                    met = std::max(met, s.LastCourant());
                }
                const double ratio = Stddev(s.Depth()) / s0;
                std::printf("    h0 %.2f mm, 3 Pa, %2.0f fps, stepped at Courant 1.0 %s the cap: std x%.3f over %d frames, Courant met %.3f, water %+.1e\n", h0,
                            fps, cap ? "with" : "without", ratio, frames, met, s.Balance() / s.Initial());
                RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
                if (cap) {
                    worstWith = std::max(worstWith, ratio);
                    RR_CHECK(met <= hlsl::kSheetCourantCap + 1e-4f);
                } else {
                    worstWithout = std::max(worstWithout, ratio);
                }
            }
    std::printf("    worst std ratio: %.3f with the cap, %.3f without\n", worstWith, worstWithout);
    RR_CHECK(worstWith <= 1.0);
    RR_CHECK(worstWithout > 1.0);
}

// ---- dewetting (the review's RV4-2): holes in a thin film
namespace {
// Flat glass (no gravity along it, no shear, no dirt: no defects, nothing pinned) under a uniform film, the rules on, the blocks' and the
// rims' beads too: a hole's growth alone.
SheetRefConfig FlatFilm(int n) {
    SheetRefConfig c = GlassConfig(n, n);
    c.gravity = float2(0.0f, 0.0f);
    c.gravityPerp = 9.81f;
    c.pinMap = false;
    c.blockBeads = true;
    c.rate = SheetRefConfig::Rate::Host;
    c.courant = hlsl::kSheetPresetCourant;
    return c;
}
// The radius (m) a hole of nucleus at covers toward the angle `deg` (from the glass's x axis): the farthest covered cell whose centre
// lies within 6 deg of that way.
double HoleRadiusToward(const SheetReference& s, float2 at, double deg) {
    const auto& c = s.Config();
    double best = 0.0;
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i) {
            if (!s.Covered(i, j)) continue;
            const float2 x = s.CellCentre(i, j);
            const double dx = x.x - at.x, dy = x.y - at.y, d = std::sqrt(dx * dx + dy * dy);
            if (d < 1e-6) continue;
            double a = std::atan2(dy, dx) * 180.0 / kPi - deg;
            a -= 360.0 * std::floor((a + 180.0) / 360.0);
            if (std::fabs(a) <= 6.0) best = std::max(best, d);
        }
    return best;
}
} // namespace

// A raindrop striking a film under kSheetStrikeDepth opens a hole that grows at the dewetting speed and stays round on the grid: an 80 um film
// on flat glass, struck at its centre - the covered cells reach along 0, 30, 45, 90, 135, 180, 225 and 270 deg to within a cell of the front,
// R = kSheetHoleSeed + V t, at 0.5 and 1.5 s, and the front ran at V between (to a tenth); inside the hole (from kSheetHoleSettle cells behind
// the front) the glass holds no more than the trail film; the rim's water is kept: in the sheet, its beads (the rims' beads gathered by
// blocks) and the film, to rounding.
RR_TEST(SheetFlux_HoleOpensAtAStrikeAndGrowsRound) {
    const int n = 112;
    SheetRefConfig c = FlatFilm(n);
    SheetReference s(c);
    for (auto& h : s.Depth()) h = 80e-6f;
    s.ResetLedger();
    const float fps = 60.0f, dt = 1.0f / fps;
    const float2 centre(0.5f * n * c.dx, 0.5f * n * c.dy);
    const double V = hlsl::SheetDewetSpeed(c.sigma), cell = std::max(c.dx, c.dy);
    s.Strike(centre.x, centre.y, true);
    s.Frame(dt); // the hole opens in this frame's events
    // The nucleus: the hole the struck cell holds.
    const int ci = static_cast<int>(centre.x / c.dx), cj = static_cast<int>(centre.y / c.dy);
    const float2 at = s.Holes()[s.Index(ci, cj)].c;
    RR_CHECK(s.Covered(ci, cj));
    RR_CHECK_EQ(s.Ledger().holeNuclei, 1);
    const double angles[] = {0.0, 30.0, 45.0, 90.0, 135.0, 180.0, 225.0, 270.0};
    double radius[2][8] = {}, front[2] = {};
    int sample = 0;
    for (int k = 1; k <= static_cast<int>(1.5f * fps); ++k) {
        s.Frame(dt);
        if (k == static_cast<int>(0.5f * fps) || k == static_cast<int>(1.5f * fps)) {
            front[sample] = s.Holes()[s.Index(ci, cj)].r;
            double lo = 1e9, hi = 0.0;
            for (int a = 0; a < 8; ++a) {
                radius[sample][a] = HoleRadiusToward(s, at, angles[a]);
                lo = std::min(lo, radius[sample][a]);
                hi = std::max(hi, radius[sample][a]);
            }
            // Inside: every cell the front passed by kSheetHoleSettle cells or more holds the trail film at most.
            double inside = 0.0;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    const float2 x = s.CellCentre(i, j);
                    const double d = std::sqrt((x.x - at.x) * (x.x - at.x) + (x.y - at.y) * (x.y - at.y));
                    if (d < front[sample] - (hlsl::kSheetHoleSettle + 1.0) * cell) inside = std::max(inside, static_cast<double>(s.Depth()[s.Index(i, j)]));
                }
            std::printf("    at %.1f s: front %.2f mm (seed + V t %.2f mm); covered to %.2f..%.2f mm along 0/30/45/90/135/180/225/270 deg (cell %.2f mm); "
                        "deepest inside %.2f um\n",
                        k * dt, front[sample] * 1e3, (hlsl::kSheetHoleSeed + V * k * dt) * 1e3, lo * 1e3, hi * 1e3, cell * 1e3, inside * 1e6);
            for (int a = 0; a < 8; ++a) {
                RR_CHECK(radius[sample][a] <= front[sample] + 1e-6);
                RR_CHECK(radius[sample][a] >= front[sample] - 1.0 * cell);
            }
            RR_CHECK(hi - lo <= 1.0 * cell);
            RR_CHECK(inside <= 1.5 * hlsl::kSheetTrailDepth);
            ++sample;
        }
    }
    RR_CHECK_NEAR(front[0], hlsl::kSheetHoleSeed + V * 31.0 * dt, 1e-6); // (born in frame 1, 30 frames on)
    double ran = 0.0;
    for (int a = 0; a < 8; ++a) ran += (radius[1][a] - radius[0][a]) / 8.0;
    ran /= 1.0; // over 1 s
    const auto& l = s.Ledger();
    std::printf("    the front ran %.1f mm/s on the grid (the dewetting speed %.1f mm/s at %.4f N/m); rims' beads %lld (%.1f uL), film %.1f uL; water %+.1e\n",
                ran * 1e3, V * 1e3, c.sigma, l.rimBeads, l.beadVolume * 1e9, l.film * 1e9, s.Balance() / s.Initial());
    RR_CHECK_NEAR(ran, V, 0.1 * V);
    RR_CHECK(l.rimBeads > 0);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
}

// A driven sheet the spray still feeds does not dewet: a 0.1 mm sheet on the glass at 80 km/h (the air's 1.2 Pa up, gravity down) fed at
// 100 um/s, struck by raindrops every frame, opens no hole for a second; once the feed stops the same strikes open holes within half a
// second; the water is kept throughout.
RR_TEST(SheetFlux_FedSheetDoesNotDewet) {
    SheetRefConfig c = GlassConfig(64, 64);
    c.pinMap = false;
    c.blockBeads = true;
    c.rate = SheetRefConfig::Rate::Host;
    c.courant = hlsl::kSheetPresetCourant;
    SheetReference s(c);
    s.SetShear(float2(0.0f, 1.2f));
    for (auto& h : s.Depth()) h = 0.1e-3f;
    s.ResetLedger();
    const float fps = 60.0f, dt = 1.0f / fps;
    std::vector<float> feed(s.Depth().size(), 100e-6f * dt);
    std::mt19937 rng(9u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    auto strikes = [&]() {
        for (int k = 0; k < 20; ++k) s.JoinDrop(uni(rng) * c.nx * c.dx, uni(rng) * c.ny * c.dy, 1.2f, 0.86f, false, false, 0.0f, true, 1e9f, true);
    };
    long long fedHoles = 0;
    for (int k = 0; k < static_cast<int>(fps); ++k) {
        strikes();
        s.Frame(dt, &feed);
        fedHoles = std::max(fedHoles, s.Ledger().holeCells);
    }
    const long long nucleiFed = s.Ledger().holeNuclei;
    long long after = 0;
    for (int k = 0; k < static_cast<int>(0.5f * fps); ++k) {
        strikes();
        s.Frame(dt);
        after = std::max(after, s.Ledger().holeCells);
    }
    std::printf("    fed at 100 um/s for 1 s with 20 strikes a frame: %lld holes opened, %lld cells covered at most; then unfed for 0.5 s: %lld holes, %lld "
                "cells covered; water %+.1e\n",
                nucleiFed, fedHoles, s.Ledger().holeNuclei - nucleiFed, after, s.Balance() / (s.Initial() + s.Ledger().deposited + s.Ledger().absorbed));
    RR_CHECK_EQ(nucleiFed, 0);
    RR_CHECK_EQ(fedHoles, 0);
    RR_CHECK(s.Ledger().holeNuclei > nucleiFed);
    RR_CHECK(after > 50);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + s.Ledger().deposited + s.Ledger().absorbed));
}

// A raindrop on the drawn sheet joins it at once (the review's RV4-3): a rain drop and a drop the film beaded join in their first frame; only
// the sheet's own drops (kSheetMadeTheta) wait kSheetAbsorbAge. The rain's film that falls on the drawn sheet joins it too: into it while
// water is laid, run off after, booked either way; a covered cell takes none (the film under the hole does).
RR_TEST(SheetFlux_RaindropOnTheDrawnSheetJoinsAtOnce) {
    const float theta = 49.5f * static_cast<float>(kPi) / 180.0f;
    SheetRefConfig c = GlassConfig(48, 48);
    c.pinMap = false;
    auto fresh = [&](SheetRefConfig cc) {
        SheetReference s(cc);
        for (auto& h : s.Depth()) h = 0.1e-3f;
        s.ResetLedger();
        return s;
    };
    const float x = 0.5f * c.nx * c.dx, y = 0.5f * c.ny * c.dy;
    {
        SheetReference s = fresh(c);
        RR_CHECK_EQ(s.JoinDrop(x, y, 1.2f, theta, false, false, 0.0f), 1200u);          // a rain drop as it lands
        RR_CHECK_EQ(s.JoinDrop(x, y, 1.2f, theta, false, false, 0.05f), 1200u);         // a drop the film beaded, 50 ms old
        RR_CHECK_EQ(s.JoinDrop(x, y, 1.2f, theta, false, true, 0.1f), 0u);              // the sheet's own bead, 0.1 s old
        RR_CHECK_EQ(s.JoinDrop(x, y, 1.2f, theta, false, true, hlsl::kSheetAbsorbAge), 1200u);
        RR_CHECK(hlsl::SheetMadeDrop(hlsl::kSheetMadeTheta));
        RR_CHECK(!hlsl::SheetMadeDrop(0.0f) && !hlsl::SheetMadeDrop(theta));
    }
    // The rain's film: 60 um/s on the drawn sheet, a frame with the spray laying (it feeds), then one without (it runs off).
    {
        SheetRefConfig cc = c;
        cc.rainUmPerS = 60.0f;
        cc.rainImpactShare = 0.5f;
        SheetReference s = fresh(cc);
        const float dt = 1.0f / 60.0f;
        std::vector<float> lay(s.Depth().size(), 10e-6f * dt); // 10 um/s: over the fed flux
        const double v0 = s.Volume();
        s.Deposit(lay);
        s.Events(dt);
        const double cells = static_cast<double>(s.Depth().size()), area = static_cast<double>(c.dx) * c.dy;
        const double rain = 60e-6 * dt * cells * area;
        const double fedIn = s.Ledger().rainFilm;
        std::printf("    rain's film on the drawn sheet: %.4f uL in a fed frame (%.4f uL fell), sheet +%.4f uL with the deposit %.4f uL\n", fedIn * 1e9,
                    rain * 1e9, (s.Volume() - v0) * 1e9, s.Ledger().deposited * 1e9);
        RR_CHECK_NEAR(fedIn, rain, 1e-3 * rain);
        RR_CHECK_NEAR(s.Ledger().joinRunOff, 0.0, 1e-18);
        const double v1 = s.Volume();
        s.Deposit(std::vector<float>(s.Depth().size(), 0.0f)); // nothing laid this frame ...
        s.Events(dt);                                          // ... the rain's film runs off
        RR_CHECK_NEAR(s.Ledger().rainFilm, 2.0 * fedIn, 1e-3 * rain);
        RR_CHECK_NEAR(s.Ledger().joinRunOff, fedIn, 1e-3 * rain);
        RR_CHECK(s.Volume() <= v1 + 1e-15); // (only the hand-over and the beads change it)
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + s.Ledger().deposited + s.Ledger().absorbed));
        float w = 0.0f;
        for (float v : s.Turbidity()) w = std::max(w, v);
        RR_CHECK(w > 0.0f); // the striking share churns the water
    }
    // A covered cell takes no rain: a hole struck open, then a frame of rain.
    {
        SheetRefConfig cc = FlatFilm(48);
        cc.rainUmPerS = 60.0f;
        SheetReference s(cc);
        for (auto& h : s.Depth()) h = 80e-6f;
        s.ResetLedger();
        s.Strike(x, y, true);
        for (int k = 0; k < 20; ++k) s.Frame(1.0f / 60.0f);
        int coveredWet = 0, covered = 0;
        for (int j = 0; j < cc.ny; ++j)
            for (int i = 0; i < cc.nx; ++i)
                if (s.Covered(i, j)) {
                    ++covered;
                    coveredWet += s.Depth()[s.Index(i, j)] >= hlsl::kSheetJoinDepth ? 1 : 0;
                }
        std::printf("    a hole under the rain: %d cells covered, %d of them over the join depth\n", covered, coveredWet);
        RR_CHECK(covered > 5);
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + s.Ledger().deposited + s.Ledger().absorbed));
    }
    // Raindrops that have just landed, striking a 0.1 mm sheet: their craters open holes (odds 1 - h / kSheetStrikeDepth, two thirds).
    {
        SheetRefConfig cc = FlatFilm(64);
        SheetReference s(cc);
        for (auto& h : s.Depth()) h = 0.1e-3f;
        s.ResetLedger();
        std::mt19937 rng(4u);
        std::uniform_real_distribution<float> uni(0.1f, 0.9f);
        for (int k = 0; k < 20; ++k) s.JoinDrop(uni(rng) * cc.nx * cc.dx, uni(rng) * cc.ny * cc.dy, 1.2f, theta, false, false, 0.0f, true, 1e9f, true);
        s.Events(1.0f / 60.0f);
        std::printf("    20 strikes on a 0.1 mm sheet: %lld holes (odds %.2f)\n", s.Ledger().holeNuclei, hlsl::SheetStrikeOdds(0.1e-3f));
        RR_CHECK(s.Ledger().holeNuclei >= 5);
        RR_CHECK_NEAR(hlsl::SheetStrikeOdds(0.1e-3f), 1.0 - 0.1e-3 / hlsl::kSheetStrikeDepth, 1e-6);
        RR_CHECK_EQ(hlsl::SheetStrikeOdds(hlsl::kSheetStrikeDepth), 0.0f);
    }
}

// The dewetting helpers: the packed way out keeps its shares (|x| + |y| = 1, the sign of each), the push gives the cell's water over the
// trail film along it at kSheetDewetPush times the speed, and a front offered by a neighbour that passed it while the cell could not follow
// resumes half a cell past that neighbour (no jump).
RR_TEST(SheetFlux_DewetHelpers) {
    double worst = 0.0;
    for (int k = 0; k < 360; k += 7) {
        const float a = static_cast<float>(k * kPi / 180.0);
        const float2 d(std::cos(a), std::sin(a));
        const float w = hlsl::SheetHolePack(float2(0.1f, 0.2f) + d * 0.03f, float2(0.1f, 0.2f));
        RR_CHECK(hlsl::SheetHolePacked(w));
        const float2 o = hlsl::SheetHoleOutward(w);
        const float n = std::fabs(d.x) + std::fabs(d.y);
        worst = std::max({worst, static_cast<double>(std::fabs(o.x - d.x / n)), static_cast<double>(std::fabs(o.y - d.y / n))});
    }
    std::printf("    packed way out: worst share off by %.1e\n", worst);
    RR_CHECK(worst <= 1e-5);
    RR_CHECK(!hlsl::SheetHolePacked(0.0f) && !hlsl::SheetHolePacked(1.5f)); // an uncovered cell's dirt
    const hlsl::float4 p = hlsl::SheetDewetPush(105e-6f, float2(-0.25f, 0.75f), 0.045f);
    const double q = hlsl::kSheetDewetPush * 0.045 * 100e-6;
    RR_CHECK_NEAR(p.x, 0.0, 1e-12);
    RR_CHECK_NEAR(p.y, 0.25 * q, 1e-6 * q);
    RR_CHECK_NEAR(p.z, 0.75 * q, 1e-6 * q);
    RR_CHECK_NEAR(p.w, 0.0, 1e-12);
    RR_CHECK_NEAR(hlsl::SheetDewetSpeed(0.0728f), 0.0728 * std::pow(0.43633231, 3) / (9e-3 * 15.0), 1e-6);
    // The offer: a neighbour 1 cell on the way to the nucleus, covered by a front 5 cells past it, offers its front half a cell past itself.
    hlsl::SheetHole none{}, n{};
    n.c = float2(0.0f, 0.0f);
    n.r = 0.05f;
    const float cell = 0.0045f;
    const float2 xn(0.02f, 0.0f), x(0.02f + cell, 0.0f);
    hlsl::SheetHole best = none;
    float score = -1e30f;
    hlsl::SheetHoleOffer(best, score, none, n, xn, x, 0.5f * cell);
    RR_CHECK_NEAR(best.r, 0.02 + 0.5 * cell, 1e-7);
    RR_CHECK_NEAR(score, -0.5 * cell, 1e-7);
    // A neighbour whose front has not reached it yet offers its own front.
    n.r = 0.01f;
    best = none;
    score = -1e30f;
    hlsl::SheetHoleOffer(best, score, none, n, xn, x, 0.5f * cell);
    RR_CHECK_NEAR(best.r, 0.01, 1e-7);
    // A flooded cell (covered, the front kSheetHoleSettle cells past it, the heal depth found) lets go and holds off for kSheetHoleHold.
    hlsl::SheetHole own{};
    own.c = float2(0.0f, 0.0f);
    own.r = 0.05f;
    bool eligible = true;
    float sc = 0.0f;
    const hlsl::SheetHole healed = hlsl::SheetHoleBegin(own, float2(0.02f, 0.0f), 2.0f * hlsl::kSheetWetDepth, false, false, cell, 1.0f / 60.0f, eligible, sc);
    RR_CHECK(!eligible && healed.r == 0.0f);
    RR_CHECK_NEAR(healed.hold, hlsl::kSheetHoleHold, 1e-7);
    // ... but not a cell its front has just passed: it still drains.
    const hlsl::SheetHole draining = hlsl::SheetHoleBegin(own, float2(0.05f - cell, 0.0f), 0.2e-3f, false, false, cell, 1.0f / 60.0f, eligible, sc);
    RR_CHECK(eligible && draining.r == own.r);
}

RR_TEST(SheetFlux_SlowMotionBeyondTheStepCap) {
    // The rule: N = ceil(dt R 1.25 / 0.6) up to 24, then the stable substep, so the frame advances less than dt.
    float dtSub = 0.0f;
    RR_CHECK_EQ(hlsl::SheetSubsteps(1.0f / 60.0f, 212.0f, 1.0f, dtSub), 8);
    RR_CHECK_NEAR(dtSub, 1.0 / 480.0, 1e-9);
    RR_CHECK_EQ(hlsl::SheetSubsteps(1.0f / 60.0f, 0.0f, 1.0f, dtSub), 1);
    RR_CHECK_NEAR(dtSub, 1.0 / 60.0, 1e-9);
    RR_CHECK_EQ(hlsl::SheetSubsteps(0.1f, 1000.0f, 1.0f, dtSub), 24);
    RR_CHECK_NEAR(dtSub, 0.6 / (1.25 * 1000.0), 1e-9);
    RR_CHECK_EQ(hlsl::SheetSubsteps(24.0f * 0.48e-3f, 1000.0f, 1.0f, dtSub), 24); // exactly at the cap: still dt / 24
    RR_CHECK_NEAR(dtSub, 0.48e-3, 1e-8);
    // The capillary limit: 7.3 ms at 0.3 mm on 4.5 x 3.9 mm cells; it sets the count on flat glass where nothing flows.
    const float invDx2 = (512.0f / 2.3f) * (512.0f / 2.3f), invDy2 = 256.0f * 256.0f;
    const float dtCap = hlsl::SheetCapillaryStep(0.30e-3f, hlsl::kSheetMobilityCap, 0.072f, invDx2, invDy2);
    std::printf("    capillary limit at 0.3 mm: %.2f ms (at 1 mm, capped: %.2f ms)\n", dtCap * 1e3,
                hlsl::SheetCapillaryStep(1e-3f, hlsl::kSheetMobilityCap, 0.072f, invDx2, invDy2) * 1e3);
    RR_CHECK_RANGE(dtCap, 7.3e-3 * 0.97, 7.3e-3 * 1.03);
    RR_CHECK_EQ(hlsl::SheetSubsteps(1.0f / 60.0f, 0.0f, dtCap, dtSub), 3);
    RR_CHECK_NEAR(hlsl::SheetStepRate(100.0f, 200.0f, 1.0f / 60.0f, 50.0f), 200.0 * std::exp(-1.0 / 15.0), 1e-3);
    RR_CHECK_NEAR(hlsl::SheetStepRate(300.0f, 200.0f, 1.0f / 60.0f, 50.0f), 300.0, 1e-4);
    RR_CHECK_NEAR(hlsl::SheetStepRate(0.0f, 0.0f, 1.0f / 60.0f, 50.0f), 50.0, 1e-4);

    // The fed band at 15 and 10 fps: the count hits the cap, the sheet runs slow (less sheet time than real time), nothing blows
    // up and no water is made. At 10 fps it visibly lags the 60 fps band. (At 15 fps it is fed 8 frames, 7 % more water.)
    const BandResult& r60 = Band60();
    for (float fps : {15.0f, 10.0f}) {
        const BandResult r = FedBand(fps, kBandNx, kBandNy, 4.0f);
        PrintBand("slow     ", fps, r);
        RR_CHECK_EQ(r.stepsMax, hlsl::kSheetMaxSubsteps);
        RR_CHECK(r.simulated < 4.0 - 0.5);
        if (fps == 10.0f) RR_CHECK(r.reach < 0.95 * r60.reach);
        RR_CHECK(r.maxDepth <= 1.15 * r60.maxDepth); // no blow-up: as deep as the 60 fps band gets (ridges reach 1.2 mm unshed)
        RR_CHECK(std::fabs(r.balance / r.in) <= 1e-6);
        RR_CHECK(r.minRaw >= 0.0 && r.clamped == 0.0);
    }
}

// ---- the per-cell pieces: pressure, capillary flux, retraction, limiter, events
RR_TEST(SheetFlux_PressureRetractionLimiterAndEvents) {
    const float invDx2 = 1.0f / (4.5e-3f * 4.5e-3f), invDy2 = 1.0f / (3.9e-3f * 3.9e-3f);
    const float h = 0.2e-3f;
    // A flat wet neighbourhood has only the hydrostatic part; a dry neighbour reads as the cell itself (Neumann).
    RR_CHECK_NEAR(hlsl::SheetPressure(h, h, h, h, h, invDx2, invDy2, 0.072f, kGn, hlsl::kSheetMobilityCap), 998.0 * kGn * h, 1e-6);
    RR_CHECK_NEAR(hlsl::SheetPressure(h, 0.0f, h, h, 10e-6f, invDx2, invDy2, 0.072f, kGn, hlsl::kSheetMobilityCap),
                  998.0 * kGn * h, 1e-6);
    // A crest has the higher pressure, so the capillary flux runs from it to its lower neighbour.
    const float pc = hlsl::SheetPressure(0.3e-3f, h, h, h, h, invDx2, invDy2, 0.072f, kGn, hlsl::kSheetMobilityCap);
    const float pn = hlsl::SheetPressure(h, 0.3e-3f, h, h, h, invDx2, invDy2, 0.072f, kGn, hlsl::kSheetMobilityCap);
    RR_CHECK(pc > pn);
    RR_CHECK(hlsl::SheetCapillaryFlux(0.3e-3f, h, pc, pn, 1.0f / 4.5e-3f, hlsl::kSheetMobilityCap) > 0.0f);
    RR_CHECK(hlsl::SheetCapillaryFlux(0.3e-3f, 20e-6f, pc, pn, 1.0f / 4.5e-3f, hlsl::kSheetMobilityCap) == 0.0f);

    // Retraction: along the line's normal, toward the wet side; U_r (1 - h/e_r)^2 h. Arguments: h, the depths E W N S, their wet
    // flags, pinned, hole site, the in-plane gravity (down the glass here).
    const float hr = 60e-6f, wd = 0.1e-3f;
    const float2 down(0.0f, -kGt);
    const double q = 10e-3 * std::pow(1.0 - hr / 0.48e-3, 2.0) * hr;
    auto ret = [&](float h, float e, float w, float n, float s, bool pinned = false, bool hole = false) {
        const float wet = hlsl::kSheetWetDepth;
        return hlsl::SheetRetraction(h, e, w, n, s, e >= wet, w >= wet, n >= wet, s >= wet, pinned, hole, down);
    };
    const auto east = ret(hr, wd, 0.0f, wd, wd); // dry on the west
    RR_CHECK_NEAR(east.x, q, 1e-12);
    RR_CHECK(east.y == 0.0f && east.z == 0.0f && east.w == 0.0f);
    const auto corner = ret(hr, wd, 0.0f, wd, 0.0f); // dry west and south
    RR_CHECK_NEAR(corner.x, 0.5 * q, 1e-12);
    RR_CHECK_NEAR(corner.z, 0.5 * q, 1e-12);
    const auto hole = ret(hr, wd, wd, wd, wd, false, true);
    RR_CHECK_NEAR(hole.x + hole.y + hole.z + hole.w, q, 1e-12);
    RR_CHECK_NEAR(hole.y, 0.25 * q, 1e-12);
    const auto none1 = ret(hr, wd, wd, wd, wd);             // interior, no hole
    const auto none2 = ret(hr, wd, 0.0f, wd, wd, true);     // pinned
    const auto none3 = ret(0.5e-3f, wd, 0.0f, wd, wd);      // a puddle, not thin
    const auto none4 = ret(4e-6f, wd, 0.0f, wd, wd);        // the trail film
    RR_CHECK(none1.x + none1.y + none1.z + none1.w == 0.0f);
    RR_CHECK(none2.x + none3.x + none4.x == 0.0f);
    // A line one cell wide (both neighbours on one axis dry): its water goes along the line, into the neighbour that holds more - the
    // deeper of two - and on equal depths downhill; a cell holding more than its line neighbours keeps its water (a bead's centre).
    const auto mid = ret(hr, 0.0f, 0.0f, 80e-6f, 0.12e-3f);     // a vertical line, deeper below
    RR_CHECK_NEAR(mid.w, q, 1e-12);
    RR_CHECK(mid.x == 0.0f && mid.y == 0.0f && mid.z == 0.0f);
    const auto midUp = ret(hr, 0.0f, 0.0f, 0.12e-3f, 80e-6f);   // deeper above: up the line
    RR_CHECK_NEAR(midUp.z, q, 1e-12);
    const auto tie = ret(hr, 0.0f, 0.0f, hr, hr);               // equal: downhill
    RR_CHECK_NEAR(tie.w, q, 1e-12);
    const auto peak = ret(hr, 0.0f, 0.0f, 40e-6f, 50e-6f);      // a bead's centre
    RR_CHECK(peak.x + peak.y + peak.z + peak.w == 0.0f);
    const auto tip = ret(hr, 0.0f, 0.0f, 0.1e-3f, 0.0f);        // the line's top end recedes into it
    RR_CHECK_NEAR(tip.z, q, 1e-12);
    const auto head = ret(hr, 0.0f, 0.0f, 40e-6f, 0.0f);        // an end holding more than the line: it keeps
    RR_CHECK(head.x + head.y + head.z + head.w == 0.0f);
    const auto across = ret(hr, 0.1e-3f, 70e-6f, 0.0f, 0.0f);   // a line across the slope: along it, to the deeper side
    RR_CHECK_NEAR(across.x, q, 1e-12);
    RR_CHECK(across.y == 0.0f && across.z == 0.0f && across.w == 0.0f);
    const auto lone = ret(hr, 0.0f, 0.0f, 0.0f, 0.0f);          // dry all round: the events pass's
    RR_CHECK(lone.x + lone.y + lone.z + lone.w == 0.0f);
    // A neighbour off the glass is wet with no water: a line ending at the frame never empties into it along itself.
    const auto frame = hlsl::SheetRetraction(hr, 0.0f, 0.0f, 0.0f, 80e-6f, false, false, true, true, false, false, down);
    RR_CHECK_NEAR(frame.w, q, 1e-12);
    RR_CHECK(hlsl::SheetHoleSite(20e-6f, 0.0f, 1.0f) && !hlsl::SheetHoleSite(20e-6f, 0.0f, 0.0f));
    RR_CHECK_NEAR(hlsl::SheetHoleDepth(0.0f), 0.10e-3, 1e-9);
    RR_CHECK_NEAR(hlsl::SheetHoleDepth(4.0f), 0.05e-3, 1e-9);
    RR_CHECK_NEAR(hlsl::SheetHoleDepth(20.0f), 0.03e-3, 1e-9);

    // The limiter: a cell never gives more than it holds.
    const float dt = 1e-3f;
    for (float out : {0.0f, 1e-3f, 0.2f, 1.0f, 50.0f}) {
        const float lam = hlsl::SheetLimiter(h, out, dt);
        RR_CHECK(lam >= 0.0f && lam <= 1.0f);
        RR_CHECK(h - dt * lam * out >= 0.0f);
        if (out * dt < 0.9f * h) RR_CHECK(lam == 1.0f);
    }
    RR_CHECK(hlsl::SheetLimiter(0.0f, 1.0f, dt) == 0.0f);

    // Events: film-level water hands over at 1/s; an isolated wet cell becomes a bead of (h - h_res) A.
    RR_CHECK_NEAR(hlsl::SheetHandOver(10e-6f, 1.0f / 60.0f), 10e-6 * (1.0 - std::exp(-1.0 / 60.0)), 1e-12);
    RR_CHECK(hlsl::SheetHandOver(30e-6f, 1.0f / 60.0f) == 0.0f);
    const float area = 4.49e-3f * 3.9e-3f;
    RR_CHECK_NEAR(hlsl::SheetBeadVolume(0.1e-3f, true, area), (0.1e-3 - 5e-6) * area, 1e-15);
    RR_CHECK(hlsl::SheetBeadVolume(0.1e-3f, false, area) == 0.0f);
    RR_CHECK(hlsl::SheetBeadVolume(20e-6f, true, area) == 0.0f);
    RR_CHECK(hlsl::SheetBeadVolume(30e-6f, true, 1e-6f) == 0.0f); // under 0.3 uL on a small cell: it stays

    // In the reference: an isolated wet cell becomes a bead, the film-level cells hand over, and the books balance.
    SheetRefConfig c = GlassConfig(8, 8);
    SheetReference s(c);
    s.Depth()[s.Index(4, 4)] = 0.2e-3f;
    s.Depth()[s.Index(1, 1)] = 10e-6f;
    s.Events(1.0f / 60.0f);
    RR_CHECK_EQ(s.Ledger().beads, 1);
    RR_CHECK_NEAR(s.Ledger().beadVolume, (0.2e-3 - 5e-6) * c.dx * c.dy, 1e-15);
    RR_CHECK(s.Ledger().film > 0.0);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
}

// ---- the glass's edge holds a contact line
// A parked sheet of 0.15 mm draining down a glass between its side frames: the edge columns stay wet as deep as the middle. When
// the frame counted as dry glass every edge cell was a receding contact line: the side columns emptied within 2 s and a dry strip
// with a ridge grew inward (rain_lab sheet_band_parked: column 0 at 5 % wet by 2 s).
RR_TEST(SheetFlux_TheFrameHoldsTheLine) {
    SheetRefConfig c = GlassConfig(32, 96);
    c.pinMap = false; // no hole sites: the edge alone
    SheetReference s(c);
    for (auto& h : s.Depth()) h = 0.15e-3f;
    s.ResetLedger();
    auto column = [&](int i, double& meanUm, double& wetShare) {
        double sum = 0.0;
        int rows = 0, wet = 0;
        for (int j = 0; j < c.ny; ++j) {
            if (s.Depth()[s.Index(c.nx / 2, j)] < hlsl::kSheetWetDepth) continue; // the rows the middle still covers
            ++rows;
            sum += s.Depth()[s.Index(i, j)];
            wet += s.Depth()[s.Index(i, j)] >= hlsl::kSheetWetDepth ? 1 : 0;
        }
        meanUm = rows ? sum / rows * 1e6 : 0.0;
        wetShare = rows ? static_cast<double>(wet) / rows : 0.0;
    };
    double worstWet = 1.0, worstRatio = 10.0, bestRatio = 0.0;
    for (int k = 1; k <= 240; ++k) {
        s.Frame(1.0f / 60.0f);
        if (k % 60 != 0) continue;
        double mid = 0.0, midWet = 0.0;
        column(c.nx / 2, mid, midWet);
        std::printf("    %.0f s: middle %.1f um;", k / 60.0, mid);
        for (int i : {0, 1, 2, c.nx - 1}) {
            double m = 0.0, w = 0.0;
            column(i, m, w);
            std::printf(" col %d %.1f um %.0f %%", i, m, 100.0 * w);
            worstWet = std::min(worstWet, w);
            worstRatio = std::min(worstRatio, m / mid);
            bestRatio = std::max(bestRatio, m / mid);
        }
        std::printf("\n");
    }
    std::printf("    edge columns: wet at least %.1f %% of the middle's rows, depth %.2f..%.2f of the middle's; water %+.1e\n", 100.0 * worstWet,
                worstRatio, bestRatio, s.Balance() / s.Initial());
    RR_CHECK(worstWet >= 0.95);
    RR_CHECK(worstRatio >= 0.8 && bestRatio <= 1.25);
    RR_CHECK(std::fabs(s.Balance() / s.Initial()) <= 1e-6);
}

// ---- loose water beads by blocks (the events pass; review F4, V3)
// A settled sheet's leftovers: thin lines one cell high across the slope, a diagonal chain, a block of film-level water - none of
// which any face can move - and a rivulet one cell wide along the slope. The loose water of each 4 x 4 block goes into one bead;
// the rivulet stays. A block laid this frame waits.
namespace {
// Wet cells that no face can carry down: dry above and below (across a slope along y), not isolated.
int StuckCells(const SheetReference& s) {
    const auto& c = s.Config();
    auto wet = [&](int i, int j) { return i >= 0 && j >= 0 && i < c.nx && j < c.ny && s.Depth()[s.Index(i, j)] >= hlsl::kSheetWetDepth; };
    int n = 0;
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i) {
            if (!wet(i, j) || wet(i, j + 1) || wet(i, j - 1)) continue;
            bool any = false;
            for (int b = -1; b <= 1; ++b)
                for (int a = -1; a <= 1; ++a) any = any || ((a || b) && wet(i + a, j + b));
            n += any ? 1 : 0;
        }
    return n;
}
} // namespace

// A trail film is never loose water (the fix step; the review's F2): not as the substeps' m -> mm round trips store it (5.0000003 um),
// nor as a blade's sweep leaves it to within the whole nanolitre it takes (0.057 um on a 4.5 x 3.9 mm cell), nor after a bead's float
// rounding; a film a little thicker is.
RR_TEST(SheetFlux_TrailFilmIsNotLooseWater) {
    const float roundTrip = (hlsl::kSheetTrailDepth * 1000.0f) * 1e-3f; // mm and back
    const float swept = hlsl::kSheetTrailDepth + 1e-12f / (0.0045f * 0.0039f); // one nanolitre over the trail film
    for (float h : {hlsl::kSheetTrailDepth, roundTrip, std::nextafter(hlsl::kSheetTrailDepth, 1.0f), swept, hlsl::kSheetTrailDepth - 1e-12f / (0.0045f * 0.0039f)})
        RR_CHECK(hlsl::SheetLooseWater(h, false, false, false, false, true, true) == 0.0f);
    RR_CHECK(hlsl::SheetLooseWater(8e-6f, false, false, false, false, true, true) == 8e-6f);
    RR_CHECK(hlsl::SheetLooseWater(15e-6f, true, true, true, true, false, true) == 15e-6f);
}

RR_TEST(SheetFlux_LooseWaterBeadsByBlocks) {
    SheetRefConfig c = GlassConfig(32, 32);
    c.pinMap = false;
    c.blockBeads = true;
    c.gather = false; // the blocks alone: the gathering would take the diagonal chain first (SheetFlux_CheckerResolves)
    // Blocks of 4 x 4 cells from the top-left corner: column i / 4, row (31 - j) / 4.
    auto lay = [&](SheetReference& s) {
        for (int i = 4; i < 8; ++i) s.Depth()[s.Index(i, 28)] = 60e-6f;          // a line across the slope, in one block (3.9 uL)
        for (int i = 9; i < 15; ++i) s.Depth()[s.Index(i, 20)] = 0.2e-3f;        // a deeper one over two blocks (10 uL each)
        for (int k = 0; k < 4; ++k) s.Depth()[s.Index(20 + k, 27 - k)] = 80e-6f; // a diagonal chain, in one block (5.3 uL)
        for (int j = 4; j < 8; ++j)
            for (int i = 4; i < 8; ++i) s.Depth()[s.Index(i, j)] = 15e-6f;       // film-level water filling a block (2.8 uL)
        for (int j = 0; j < 4; ++j)
            for (int i = 16; i < 24; ++i) s.Depth()[s.Index(i, j)] = 6e-6f;      // thinner film over two blocks of a tile: 1.7 uL
                                                                                 // each, too little alone, pooled
        for (int j = 2; j < 18; ++j) s.Depth()[s.Index(26, j)] = 60e-6f;         // a rivulet along the slope
    };
    SheetReference s(c);
    lay(s);
    s.ResetLedger();
    const int stuckBefore = StuckCells(s);
    s.Events(5.0f); // odds 1 - e^-10: every block that holds enough beads
    const auto& l = s.Ledger();
    int rivulet = 0;
    for (int j = 2; j < 18; ++j) rivulet += s.Depth()[s.Index(26, j)] >= hlsl::kSheetWetDepth ? 1 : 0;
    double left = 0.0; // what the line, chain and film cells still hold: a bead takes all of a cell's water
    for (int i = 2; i < 24; ++i)
        for (int j = 0; j < 30; ++j) left += s.Depth()[s.Index(i, j)];
    std::printf("    stuck cells %d -> %d, beads %lld (%.2f uL), film %.3f uL, rivulet cells still wet %d of 16, left in the beaded cells "
                "%.2e m, water %+.1e\n",
                stuckBefore, StuckCells(s), l.beads, l.beadVolume * 1e9, l.film * 1e9, rivulet, left, s.Balance() / s.Initial());
    RR_CHECK_EQ(stuckBefore, 14); // the two lines and the chain
    RR_CHECK_EQ(StuckCells(s), 0);
    RR_CHECK_EQ(l.beads, 6); // one block each for the thin line, the chain and the film; two for the deeper line; one pool
    RR_CHECK(left < 1e-9);
    RR_CHECK_EQ(rivulet, 16);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());

    // Laid this frame faster than the fed flux: the blocks wait (and their film-level water with them, not to the film).
    SheetReference f(c);
    lay(f);
    f.ResetLedger();
    std::vector<float> dep(f.Depth().size(), 0.0f);
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i) dep[f.Index(i, j)] = f.Depth()[f.Index(i, j)] > 0.0f ? 1e-6f : 0.0f; // 1 um in 0.1 s: 10 um/s
    f.Deposit(dep);
    f.Events(0.1f);
    std::printf("    fed: beads %lld, film %.3f uL\n", f.Ledger().beads, f.Ledger().film * 1e9);
    RR_CHECK_EQ(f.Ledger().beads, 0);
    RR_CHECK(f.Ledger().film < 1e-12);

    // The odds and the fall rule's share do not depend on the frame rate: what stays after 0.2 s is the same at any rate (the fall
    // over a 5 cm length, so that the number is not lost under the float rounding).
    for (float fps : {15.0f, 30.0f, 60.0f, 150.0f}) {
        const double frames = 0.2 * fps;
        const double stay = std::pow(1.0 - hlsl::SheetDewetOdds(1.0f / fps), frames);
        const double kept = std::pow(1.0 - hlsl::SheetFallShare(1.0f / fps, 0.05f), frames);
        RR_CHECK_NEAR(stay, std::exp(-0.2 * hlsl::kSheetDewetRate), 1e-5);
        RR_CHECK_NEAR(kept, std::exp(-0.2 * hlsl::kSheetFallSpeed / 0.05), 1e-5);
    }
}

// ---- no structure stays one cell wide by the grid's accident (the cleanup step)
namespace {
// Wet cells with no wet 4-neighbour but a wet diagonal one: a checker or a diagonal chain, which no face can move.
int CheckerCells(const SheetReference& s) {
    const auto& c = s.Config();
    auto wet = [&](int i, int j) { return i >= 0 && j >= 0 && i < c.nx && j < c.ny && s.Depth()[s.Index(i, j)] >= hlsl::kSheetWetDepth; };
    int n = 0;
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i)
            if (wet(i, j) && !wet(i + 1, j) && !wet(i - 1, j) && !wet(i, j + 1) && !wet(i, j - 1) &&
                (wet(i + 1, j + 1) || wet(i - 1, j + 1) || wet(i + 1, j - 1) || wet(i - 1, j - 1)))
                ++n;
    return n;
}
} // namespace

// A line one cell high across a parked glass's slope (60 um and 0.2 mm, a little uneven), with the glass's pin and dirt maps: the
// gate holds it (its donor depth along the face is its own), and before this step no rule moved it - its cells had no side to
// recede from - so it stayed for good (rain_lab: 847 such cells at spray_truck_80's pass + 4.5 s). Now its water collects along it
// into beads, which become drops. The line must be gone (no wet cell dry above and below with a wet neighbour) within 1.5 s, with
// the water kept.
RR_TEST(SheetFlux_LineAcrossTheSlopeBeads) {
    for (float depth : {60e-6f, 0.2e-3f}) {
        SheetRefConfig c = GlassConfig(48, 24);
        SheetReference s(c);
        for (int i = 4; i < 44; ++i) s.Depth()[s.Index(i, 12)] = depth * (1.0f + 0.03f * std::sin(1.7f * static_cast<float>(i)));
        s.ResetLedger();
        const int before = StuckCells(s);
        double gone = -1.0;
        int bodies = 0;
        for (int k = 1; k <= 180 && gone < 0.0; ++k) {
            s.Frame(1.0f / 60.0f);
            if (StuckCells(s) == 0) gone = k / 60.0;
        }
        bodies = static_cast<int>(s.Ledger().bodies);
        const auto& l = s.Ledger();
        std::printf("    %.0f um line of 40 cells: line cells %d -> 0 after %.3f s; beads %lld (%.2f uL, bodies gathered %d), film %.3f uL, in the sheet "
                    "%.3f uL, out %.3f uL, of %.2f uL; water %+.1e\n",
                    depth * 1e6, before, gone, l.beads, l.beadVolume * 1e9, bodies, l.film * 1e9, s.Volume() * 1e9, l.out * 1e9, s.Initial() * 1e9,
                    s.Balance() / s.Initial());
        RR_CHECK_EQ(before, 40);
        RR_CHECK(gone > 0.0 && gone <= 1.5);
        RR_CHECK(l.beads >= 1);
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
    }
}

// A line across the slope at film level, as the thin far side of a pass holds them (rain_lab spray_truck_80, High 60 Hz, pass + 1.5 s:
// 576 cells of such lines at a median 31 um, 90 % under 60 um, their neighbours at a median 15 um, under the air's 1.6 Pa to the side
// and 0.6 Pa up the glass, the pass's mist still laying a few um/s; 57-61 % of them still there 50 ms later; the fix3c step): water that
// thin on damp glass has no contact line of its own to hold it one cell wide. A line of 32 cells at 31 um +- 6 um over damp glass (15 um
// +- 4 um), every rule on as the GPU runs them (the blocks' beads waiting while a mist feeds), under that air with an 8 um/s mist, and
// parked with nothing laid: within 0.5 s at most 10 (with the mist: its water drains along it into a few cells, which wait for their
// blocks' beads) and 4 (nothing laid: it beads) of its cells are still a line across the slope (wet, both neighbours across it dry). With
// the mist the fix3a step's rules (damp water frozen, pulled into any wet neighbour) kept at least twice as many - the damp cells beside
// the line fed it -; with nothing laid they beaded it as well. The water is kept.
RR_TEST(SheetFlux_FilmLevelLineAcrossTheSlopeGoes) {
    struct Case { const char* name; float2 shear; float mist; int most; };
    const Case cases[] = {{"the air, an 8 um/s mist", float2(1.5f, 0.55f), 8e-6f, 10}, {"parked, nothing laid", float2(0.0f, 0.0f), 0.0f, 4}};
    for (const Case& cs : cases) {
        int left[2] = {0, 0};
        for (int rules = 0; rules < 2; ++rules) { // 0: the GPU's; 1: the fix3a step's
            SheetRefConfig c = GlassConfig(48, 32);
            c.blockBeads = true;
            c.shed = true;
            c.filmFlows = rules == 0;
            c.filmPullsThin = rules == 1;
            SheetReference s(c);
            s.SetShear(cs.shear);
            std::mt19937 rng(31u);
            std::uniform_real_distribution<float> u(-1.0f, 1.0f);
            for (int j = 0; j < c.ny; ++j)
                for (int i = 0; i < c.nx; ++i) s.Depth()[s.Index(i, j)] = 15e-6f + 4e-6f * u(rng);
            const int row = 16;
            for (int i = 8; i < 40; ++i) s.Depth()[s.Index(i, row)] = 31e-6f + 6e-6f * u(rng);
            s.ResetLedger();
            auto lineCells = [&] {
                auto wet = [&](int i, int j) { return i >= 0 && j >= 0 && i < c.nx && j < c.ny && s.Depth()[s.Index(i, j)] >= hlsl::kSheetWetDepth; };
                int n = 0;
                for (int i = 8; i < 40; ++i) n += wet(i, row) && !wet(i, row + 1) && !wet(i, row - 1) ? 1 : 0;
                return n;
            };
            const float fps = 60.0f, dt = 1.0f / fps;
            const std::vector<float> mist(static_cast<size_t>(c.nx) * c.ny, cs.mist * dt);
            const int before = lineCells();
            for (int k = 1; k <= 30; ++k) s.Frame(dt, cs.mist > 0.0f ? &mist : nullptr);
            left[rules] = lineCells();
            const auto& l = s.Ledger();
            std::printf("    film-level line, %s, %s rules: line cells %d -> %d after 0.5 s; beads %lld (%.2f uL), film %.2f uL, out %.2f uL, in the "
                        "sheet %.2f uL; water %+.1e\n",
                        cs.name, rules == 0 ? "the GPU's" : "fix3a's", before, left[rules], l.beads, l.beadVolume * 1e9, l.film * 1e9, l.out * 1e9,
                        s.Volume() * 1e9, s.Balance() / (s.Initial() + l.deposited));
            RR_CHECK(before >= 30);
            RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + l.deposited));
        }
        RR_CHECK(left[0] <= cs.most);
        if (cs.mist > 0.0f) RR_CHECK(2 * left[0] <= left[1]); // (with nothing laid both rules bead it: the blocks no longer wait)
    }
}

// A checker of single wet cells (60 um on every other cell of a 12 x 12 patch) on dry glass: no cell has a wet 4-neighbour, so no
// face moves it, and none is isolated enough to bead. The corner gathering collects it into the cells that rank highest, which
// gather or bead from there: no checker cell within 0.25 s, the water kept.
RR_TEST(SheetFlux_CheckerResolves) {
    SheetRefConfig c = GlassConfig(24, 24);
    SheetReference s(c);
    for (int j = 6; j < 18; ++j)
        for (int i = 6; i < 18; ++i)
            if ((i + j) % 2 == 0) s.Depth()[s.Index(i, j)] = 60e-6f;
    s.ResetLedger();
    const int before = CheckerCells(s);
    double gone = -1.0;
    for (int k = 1; k <= 60 && gone < 0.0; ++k) {
        s.Frame(1.0f / 60.0f);
        if (CheckerCells(s) == 0) gone = k / 60.0;
    }
    const auto& l = s.Ledger();
    std::printf("    checker of 72 cells: checker cells %d -> 0 after %.3f s; corner gifts %lld, bodies %lld, beads %lld (%.2f uL), film %.3f uL, "
                "in the sheet %.3f uL of %.2f uL; water %+.1e\n",
                before, gone, l.cornerGifts, l.bodies, l.beads, l.beadVolume * 1e9, l.film * 1e9, s.Volume() * 1e9, s.Initial() * 1e9,
                s.Balance() / s.Initial());
    RR_CHECK_EQ(before, 72);
    RR_CHECK(gone > 0.0 && gone <= 0.25);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
}

// A body of 100 uL that drew together - a 3 x 3 block at 0.63 mm on dry, parked glass - is a drop: the events gather it into its
// anchor, which sheds all of it but the trail film as one bead in the same frame. A smaller body (2 x 2 cells at 0.5 mm, 35 uL)
// with a one-cell trail of 40 um above it - how sheet_patch_thin ended - first runs down as one-cell heads, which the gate holds
// a cell at a time while their thin trails feed them: they run off as drops once the trails no longer can. Within 2.5 s nothing of
// it is left in the sheet but film-level water, and at least 85 % of it went into drops (beads and heads). (92 % before film-level
// water receded only into sheet water of kSheetPullDepth: the 40 um trail's damp remnants now stay a film, 88 %; the fix3c step.)
RR_TEST(SheetFlux_BodySheds) {
    SheetRefConfig c = GlassConfig(24, 64);
    const float cellArea = c.dx * c.dy;
    const float depth = 100e-9f / (9.0f * cellArea);
    {
        SheetReference s(c);
        for (int j = 50; j < 53; ++j)
            for (int i = 10; i < 13; ++i) s.Depth()[s.Index(i, j)] = depth;
        s.ResetLedger();
        s.Events(1.0f / 60.0f);
        const auto& l = s.Ledger();
        std::printf("    compact body %.1f uL (%.3f mm a cell): beads %lld, %.3f uL; left in the sheet %.3f uL (the trail film), water %+.1e\n",
                    s.Initial() * 1e9, depth * 1e3, l.beads, l.beadVolume * 1e9, s.Volume() * 1e9, s.Balance() / s.Initial());
        RR_CHECK_EQ(l.beads, 1);
        RR_CHECK_EQ(l.bodies, 1);
        RR_CHECK_NEAR(l.beadVolume, s.Initial() - hlsl::kSheetTrailDepth * cellArea, 1e-12);
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
    }
    {
        SheetReference s(c);
        for (int j = 50; j < 52; ++j)
            for (int i = 10; i < 12; ++i) s.Depth()[s.Index(i, j)] = 0.5e-3f;
        for (int j = 52; j < 57; ++j) s.Depth()[s.Index(11, j)] = 40e-6f;
        s.ResetLedger();
        auto wetLeft = [&] {
            double v = 0.0;
            for (float h : s.Depth()) v += h >= hlsl::kSheetWetDepth ? h * cellArea : 0.0;
            return v;
        };
        double gone = -1.0;
        for (int k = 1; k <= 180 && gone < 0.0; ++k) {
            s.Frame(1.0f / 60.0f);
            if (wetLeft() == 0.0) gone = k / 60.0;
        }
        const auto& l = s.Ledger();
        const double drops = l.beadVolume + l.shedVolume;
        std::printf("    body with a trail, %.1f uL: no wet cell after %.3f s; beads %lld (%.2f uL), heads run off %lld (%.2f uL), film %.3f uL, out "
                    "%.3f uL, left in the sheet %.3f uL; water %+.1e\n",
                    s.Initial() * 1e9, gone, l.beads, l.beadVolume * 1e9, l.heads, l.shedVolume * 1e9, l.film * 1e9, l.out * 1e9, s.Volume() * 1e9,
                    s.Balance() / s.Initial());
        RR_CHECK(gone > 0.0 && gone <= 2.5);
        RR_CHECK(drops >= 0.85 * s.Initial());
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
    }
}

// No rule makes or loses water: a glass strewn with every structure the rules act on - sheet patches, lines both ways, checkers,
// compact bodies, deep heads - run for 4 s at 60 fps with a deposit on some frames (the gathering waits on those) and every rule on
// (the block beads and the shedding too). Balance within 1e-6 of the water, no depth under 0.
RR_TEST(SheetFlux_EveryRuleKeepsTheWater) {
    SheetRefConfig c = GlassConfig(64, 64);
    c.blockBeads = true;
    c.shed = true;
    SheetReference s(c);
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i) {
            const float r = u(rng);
            float h = 0.0f;
            if (j > 48 && i < 32) h = 0.1e-3f + 0.2e-3f * u(rng);                       // a sheet patch
            else if (j == 40 || i == 40) h = r < 0.8f ? 30e-6f + 0.2e-3f * u(rng) : 0.0f; // lines across and along
            else if ((i + j) % 2 == 0 && j < 20 && i < 20) h = 60e-6f * (0.5f + u(rng)); // a checker
            else if (r < 0.03f) h = 1.5e-3f * u(rng);                                   // bodies and heads
            else if (r < 0.10f) h = 20e-6f * u(rng);                                    // film-level water
            s.Depth()[s.Index(i, j)] = h;
        }
    s.ResetLedger();
    std::vector<float> dep(s.Depth().size(), 0.0f);
    for (size_t k = 0; k < dep.size(); ++k) dep[k] = u(rng) < 0.2f ? 2e-6f : 0.0f;
    for (int k = 0; k < 240; ++k) s.Frame(1.0f / 60.0f, k % 20 < 3 ? &dep : nullptr);
    const auto& l = s.Ledger();
    const double water = s.Initial() + l.deposited;
    std::printf("    4 s: bodies %lld, corner gifts %lld, beads %lld (%.1f uL), shed %lld (%.1f uL), film %.1f uL, out %.1f uL, in the sheet %.1f of "
                "%.1f uL; water %+.1e, min raw depth %.1e m, clamped %.1e m^3\n",
                l.bodies, l.cornerGifts, l.beads, l.beadVolume * 1e9, l.sheds, l.shedVolume * 1e9, l.film * 1e9, l.out * 1e9, s.Volume() * 1e9,
                water * 1e9, s.Balance() / water, l.minRaw, l.clamped);
    RR_CHECK(l.bodies > 0 && l.cornerGifts > 0);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * water);
    RR_CHECK(l.minRaw >= 0.0 && l.clamped == 0.0);
}

// ---- the glass maps and the drive
RR_TEST(SheetFlux_PinMapAndAirShear) {
    double mMin = 10.0, mMax = -10.0, mSum = 0.0, dMax = 0.0, nearDiff = 0.0, farDiff = 0.0;
    int pinned = 0, dirty = 0, n = 0;
    for (int j = 0; j < 200; ++j)
        for (int i = 0; i < 300; ++i) {
            const float2 p((i + 0.5f) * 4.49e-3f, (j + 0.5f) * 3.9e-3f);
            const float2 m = hlsl::SheetPinMap(p, 7u);
            mMin = std::min(mMin, static_cast<double>(m.x));
            mMax = std::max(mMax, static_cast<double>(m.x));
            mSum += m.x;
            dMax = std::max(dMax, static_cast<double>(m.y));
            pinned += hlsl::SheetPinned(m.y) ? 1 : 0;
            dirty += m.y > 0.0f ? 1 : 0;
            nearDiff += std::fabs(m.x - hlsl::SheetPinMap(float2(p.x + 4.49e-3f, p.y), 7u).x);
            farDiff += std::fabs(m.x - hlsl::SheetPinMap(float2(p.x + 0.1f, p.y), 7u).x);
            ++n;
        }
    std::printf("    m(x) %.3f..%.3f, mean %.4f; d(x) max %.3f, dirty %.1f %%, pinned %.1f %%; |dm| next cell %.4f, 10 cm away %.4f\n",
                mMin, mMax, mSum / n, dMax, 100.0 * dirty / n, 100.0 * pinned / n, nearDiff / n, farDiff / n);
    RR_CHECK(mMin >= 0.7 - 1e-6 && mMax <= 1.3 + 1e-6);
    RR_CHECK_NEAR(mSum / n, 1.0, 0.03);
    RR_CHECK(dMax <= 1.5);
    RR_CHECK(pinned > 0 && pinned < dirty);
    RR_CHECK(nearDiff < 0.5 * farDiff);
    // The air's shear: 0.5-3 Pa from 50 to 130 km/h on a smooth film, up to 3x on a wavy one.
    const float t50 = hlsl::length(hlsl::SheetAirShear(float2(0.0f, 50.0f / 3.6f)));
    const float t130 = hlsl::length(hlsl::SheetAirShear(float2(0.0f, 130.0f / 3.6f)));
    std::printf("    air shear %.2f Pa at 50 km/h, %.2f Pa at 130 km/h\n", t50, t130);
    RR_CHECK_RANGE(t50, 0.4, 0.6);
    RR_CHECK_RANGE(t130, 2.8, 3.4);
    RR_CHECK(hlsl::SheetAirShear(float2(0.0f, 20.0f)).y > 0.0f);
    RR_CHECK_NEAR(hlsl::SheetWaveFactor(0.04e-3f), 1.0, 1e-6);
    RR_CHECK_NEAR(hlsl::SheetWaveFactor(0.3e-3f), 3.0, 1e-6);
}

// ---- a drop joining the sheet (shaders/sheet.hlsl CSSheetAbsorb; the review's A)
// A drop lying in the sheet joins it over its own footprint. A small one goes into the 2 x 2 cells around its centre by its bilinear
// weights, as before; a large one - the wipers' stroke-end runners are 0.5-6.5 mL - over a square of its contact area, so that no cell
// gains more than the drop's mean depth over its footprint (at most a puddle's height) and every nanolitre lands, also at the glass's
// edges and corners. Given to 2 x 2 cells, a 2 mL drop made one cell 61-108 mm deep (the review's absorb_depth.txt).
RR_TEST(SheetFlux_AbsorbedDropSpreadsOverItsFootprint) {
    const float theta = 49.5f * static_cast<float>(kPi) / 180.0f;
    const float puddleMm = 2.0f * hlsl::kCapillaryLength * 1e3f * std::sin(0.5f * theta);
    // The footprint: the cap's radius up to about 0.6 mL, then a puddle's disc; continuous, and the mean depth over it at most a puddle.
    double prev = 0.0, worstJump = 0.0, deepestMean = 0.0;
    for (float v = 0.5f; v < 8000.0f; v *= 1.01f) {
        const double r = hlsl::SheetDropFootprintMm(v, theta);
        if (prev > 0.0) worstJump = std::max(worstJump, r / prev - 1.0);
        prev = r;
        deepestMean = std::max(deepestMean, v / (kPi * r * r));
    }
    std::printf("    footprint: %.2f mm at 8 uL, %.2f at 120 uL, %.2f at 2 mL, %.2f at 6.5 mL; largest step %.4f per 1 %% volume; mean depth at most "
                "%.3f mm (puddle %.3f mm)\n",
                hlsl::SheetDropFootprintMm(8.0f, theta), hlsl::SheetDropFootprintMm(120.0f, theta), hlsl::SheetDropFootprintMm(2000.0f, theta),
                hlsl::SheetDropFootprintMm(6500.0f, theta), worstJump, deepestMean, puddleMm);
    RR_CHECK(worstJump < 0.01);
    RR_CHECK(deepestMean <= puddleMm * 1.0001);
    RR_CHECK_NEAR(hlsl::SheetDropFootprintMm(6500.0f, theta), std::sqrt(6500.0 / (kPi * puddleMm)), 1e-3);

    // The reference's absorb on the lab's windshield grid (4.49 x 4.10 mm cells), drops at random places, edges and corners included.
    SheetRefConfig c = GlassConfig(96, 64);
    c.dx = 2.3f / 512.0f;
    c.dy = 1.05f / 256.0f;
    const double area = static_cast<double>(c.dx) * c.dy, nlPerMm = area * 1e9;
    std::mt19937 rng(17u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    int lost = 0, deep = 0, small = 0, smallOff = 0, partial = 0, partialUncut = 0, edgeOut = 0;
    double worstGainOverMean = 0.0, deepestGainMm = 0.0, leastPartShare = 1.0;
    for (int trial = 0; trial < 3000; ++trial) {
        SheetReference s(c);
        const float v = uni(rng) < 0.3f ? 1.0f + 60.0f * uni(rng) : 60.0f + 6500.0f * uni(rng) * uni(rng);
        const float gw = c.nx * c.dx, gh = c.ny * c.dy;
        float x = uni(rng) * gw, y = uni(rng) * gh;
        if (trial % 10 == 0) x = 0.3f * c.dx * uni(rng);      // at the left edge
        if (trial % 15 == 0) y = gh - 0.3f * c.dy * uni(rng); // at the top edge (a corner now and then)
        const std::uint32_t given = s.AbsorbDrop(x, y, v, theta);
        const std::uint32_t nl = static_cast<std::uint32_t>(v * 1000.0f + 0.5f);
        double sumNl = 0.0, maxMm = 0.0;
        for (float h : s.Depth()) {
            sumNl += h * 1e3 * nlPerMm;
            maxMm = std::max(maxMm, static_cast<double>(h) * 1e3);
        }
        // What joined is in the cells or out over the edge it was laid past (a bump is cut by the glass's edge, not moved onto it); a drop
        // joins whole unless its bump needs more than the reach (SheetJoinFitNl), and then most of it.
        const double outNl = s.Ledger().out * 1e12;
        edgeOut += outNl > 0.5 ? 1 : 0;
        if (given > nl || std::fabs(sumNl + outNl - given) > 1e-4 * nl + 1.0) ++lost;
        if (given < nl) {
            ++partial;
            leastPartShare = std::min(leastPartShare, static_cast<double>(given) / nl);
            const float foot = hlsl::SheetDropFootprintMm(v, theta);
            if (hlsl::SheetJoinBumpMm(foot, std::min(c.dx, c.dy) * 1e3f) >= hlsl::kSheetJoinSmooth * foot) ++partialUncut;
        }
        const double r = hlsl::SheetDropFootprintMm(v, theta);
        const double mean = v / (kPi * r * r); // mm over the footprint
        const double halfX = hlsl::SheetAbsorbHalfCells(static_cast<float>(r), c.dx * 1e3f), halfY = hlsl::SheetAbsorbHalfCells(static_cast<float>(r), c.dy * 1e3f);
        // No cell gains more than the drop over its square (its mean depth over the footprint while the square is not held to a cell or
        // to the reach), but for the whole nanolitres' rounding, which the last cell takes for all of them (half a nanolitre a cell). A
        // footprint wider than a cell is a smooth bump of the same peak (SheetJoinWeight): its centre cell gains the mean depth to within
        // the grid's sampling of the bump (a tenth); a bump the reach would cut is as wide as the reach and joins what it holds at that peak.
        const bool smooth = std::max(halfX, halfY) > 1.0;
        const double bound = smooth ? 1.1 * mean : v / (4.0 * halfX * halfY * c.dx * c.dy * 1e6);
        const double cells = (2.0 * std::ceil(halfX) + 1.0) * (2.0 * std::ceil(halfY) + 1.0);
        if (maxMm > bound * 1.0001 + (0.5 * cells + 1.0) / nlPerMm) ++deep;
        if (halfX > 0.5 && halfY > 0.5) worstGainOverMean = std::max(worstGainOverMean, maxMm / mean);
        if (halfX == 0.5 && halfY == 0.5) {
            // A drop narrower than a cell: its centre's bilinear weights over the 2 x 2 cells around it (held on the glass).
            ++small;
            const float px = x / c.dx - 0.5f, py = (c.ny - y / c.dy) - 0.5f; // rows down, as the GPU's texture
            const int ix = static_cast<int>(std::floor(px)), iy = static_cast<int>(std::floor(py));
            const float fx = px - ix, fy = py - iy;
            for (int k = 0; k < 4; ++k) {
                const int ox = k & 1, oy = k >> 1;
                const int cx = std::clamp(ix + ox, 0, c.nx - 1), cy = std::clamp(iy + oy, 0, c.ny - 1);
                if (cx != ix + ox || cy != iy + oy) continue; // (at an edge the square moves onto the glass)
                const double w = (ox ? fx : 1.0f - fx) * (oy ? fy : 1.0f - fy);
                const double got = s.Depth()[s.Index(cx, c.ny - 1 - cy)] * 1e3 * nlPerMm;
                if (ix >= 0 && iy >= 0 && ix + 1 < c.nx && iy + 1 < c.ny && std::fabs(got - w * nl) > 1.5 + 1e-4 * nl) ++smallOff;
            }
        }
        deepestGainMm = std::max(deepestGainMm, maxMm);
    }
    std::printf("    3000 drops of 1 uL to 6.5 mL: %d off their volume, %d cells over their square's depth; drops wider than a cell: deepest cell "
                "%.3f of their mean depth; deepest cell of all %.3f mm; %d drops under a cell wide, %d cells off their bilinear weight; %d joined "
                "in part (at least %.3f of them; %d whose bump the reach did not cut); %d laid water past an edge\n",
                lost, deep, worstGainOverMean, deepestGainMm, small, smallOff, partial, leastPartShare, partialUncut, edgeOut);
    RR_CHECK_EQ(lost, 0);
    RR_CHECK_EQ(deep, 0);
    RR_CHECK_EQ(smallOff, 0);
    RR_CHECK(small > 0);
    RR_CHECK_EQ(partialUncut, 0);
    RR_CHECK(leastPartShare > 0.8);
    RR_CHECK(edgeOut > 0);
    RR_CHECK(deepestGainMm < puddleMm * 1.01); // (the largest drops' square is held to the reach on the short cells' axis)

    // A 3.9 mL runner absorbed into a band 1.2 mm deep (the bow wave's band at a stroke end) and then run as the sheet: the water is kept
    // and the deepest cell stays near the band plus a puddle's height, not the 118-211 mm of 2 x 2 cells.
    SheetReference band(c);
    for (int j = 0; j < 12; ++j)
        for (int i = 0; i < c.nx; ++i) band.Depth()[band.Index(i, j)] = 1.2e-3f;
    band.ResetLedger();
    band.AbsorbDrop(0.5f * c.nx * c.dx, 6.5f * c.dy, 3900.0f, theta);
    const float right = band.MaxDepth();
    for (int k = 0; k < 30; ++k) band.Frame(1.0f / 60.0f);
    std::printf("    3.9 mL into a 1.2 mm band: deepest %.3f mm at once, %.3f mm after 0.5 s; absorbed %.1f uL; water %+.1e\n", right * 1e3,
                band.MaxDepth() * 1e3, band.Ledger().absorbed * 1e9, band.Balance() / (band.Initial() + band.Ledger().absorbed));
    RR_CHECK(right * 1e3f < 1.2f + puddleMm + 0.01f);
    RR_CHECK_NEAR(band.Ledger().absorbed * 1e9, 3900.0, 0.05);
    RR_CHECK(std::fabs(band.Balance()) <= 1e-6 * (band.Initial() + band.Ledger().absorbed));
}

// ---- drops joining the sheet (the review's RV3-2)
// A drop that touches the sheet where it is drawn joins it whatever its height: a sheet 0.1 mm deep over the glass's left half (a hit's
// mean is 0.12 mm) takes drops of 0.3-20 uL lying wholly over it - the old rule wanted half the drop's cap height (0.27 mm for 1.2 uL,
// 0.43 mm for 5 uL) and turned them all away -; a drop astride the contact line, or on the dry half, stays a drop; nor does a drop a blade
// carries join, nor one the sheet or the film made less than kSheetAbsorbAge ago (it does once older). Every joined nanolitre is
// booked, the water kept, and the impact shows in the turbidity after the frame's events.
RR_TEST(SheetFlux_DropsJoinTheDrawnSheet) {
    const float theta = 49.5f * static_cast<float>(kPi) / 180.0f;
    SheetRefConfig c = GlassConfig(96, 64);
    c.dx = 2.3f / 512.0f;
    c.dy = 1.05f / 256.0f;
    c.pinMap = false;
    const float gw = c.nx * c.dx, gh = c.ny * c.dy, half = 0.5f * gw;
    auto fresh = [&]() {
        SheetReference s(c);
        for (int j = 0; j < c.ny; ++j)
            for (int i = 0; i < c.nx / 2; ++i) s.Depth()[s.Index(i, j)] = 0.1e-3f;
        s.ResetLedger();
        return s;
    };
    // The old rule's depth for a drop (shaders/sheet.hlsl before: max(60 um, half the cap height)).
    auto oldNeed = [&](float v) { return std::max(0.060f, 0.5f * hlsl::CapHeightMm(hlsl::ContactRadiusMm(v, theta), theta)) * 1e-3f; };
    std::mt19937 rng(23u);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    int inside = 0, insideJoined = 0, astride = 0, astrideJoined = 0, dry = 0, dryJoined = 0, oldWouldJoin = 0;
    double worst = 0.0;
    // The drawn contact line: where the depth read between the last wet cell's centre (0.1 mm) and the first dry one's (0) is 30 um, 0.2
    // of a cell past their common edge.
    const float line = half + 0.2f * c.dx;
    for (int trial = 0; trial < 2000; ++trial) {
        SheetReference s = fresh();
        const float v = 0.3f + 19.7f * uni(rng) * uni(rng);
        const float r = hlsl::ContactRadiusMm(v, theta) * 1e-3f;
        const int kind = trial % 3; // 0 wholly over the sheet, 1 astride its contact line, 2 on dry glass
        float x = kind == 0 ? (r + 2.0f * c.dx + (half - 2.0f * r - 4.0f * c.dx) * uni(rng))
                            : (kind == 1 ? line + (uni(rng) - 0.5f) * 0.8f * r : half + r + 2.0f * c.dx + (half - 2.0f * r - 4.0f * c.dx) * uni(rng));
        const float y = r + 2.0f * c.dy + (gh - 2.0f * r - 4.0f * c.dy) * uni(rng);
        const float hBefore = s.SampleDepth(x, y);
        const std::uint32_t given = s.JoinDrop(x, y, v, theta, false, false, 1.0f);
        const bool joined = given > 0u;
        if (kind == 0) {
            ++inside;
            insideJoined += joined ? 1 : 0;
            oldWouldJoin += hBefore > oldNeed(v) ? 1 : 0;
        } else if (kind == 1) {
            ++astride;
            astrideJoined += joined ? 1 : 0;
        } else {
            ++dry;
            dryJoined += joined ? 1 : 0;
        }
        if (joined) {
            RR_CHECK_EQ(given, static_cast<std::uint32_t>(v * 1000.0f + 0.5f));
            worst = std::max(worst, std::fabs(s.Balance()) / (s.Initial() + s.Ledger().absorbed));
        }
    }
    std::printf("    drops of 0.3-20 uL: wholly over a 0.1 mm sheet %d of %d joined (the old rule: %d); astride its contact line %d of %d; on dry "
                "glass %d of %d; worst water %.1e\n",
                insideJoined, inside, oldWouldJoin, astrideJoined, astride, dryJoined, dry, worst);
    RR_CHECK_EQ(insideJoined, inside);
    RR_CHECK_EQ(oldWouldJoin, 0); // every one of them stood on the sheet before
    RR_CHECK_EQ(astrideJoined, 0);
    RR_CHECK_EQ(dryJoined, 0);
    RR_CHECK(worst <= 1e-6);
    // Who may join: not a carried drop; a bead of the sheet or the film only from kSheetAbsorbAge on; a rain drop at any age.
    RR_CHECK(!hlsl::SheetDropMayJoin(true, false, 5.0f));
    RR_CHECK(!hlsl::SheetDropMayJoin(false, true, 0.5f * hlsl::kSheetAbsorbAge));
    RR_CHECK(hlsl::SheetDropMayJoin(false, true, hlsl::kSheetAbsorbAge));
    RR_CHECK(hlsl::SheetDropMayJoin(false, false, 0.0f));
    SheetReference s = fresh();
    const float x = 0.25f * gw, y = 0.5f * gh;
    RR_CHECK_EQ(s.JoinDrop(x, y, 2.0f, theta, true, false, 1.0f), 0u);                                   // carried by a blade
    RR_CHECK_EQ(s.JoinDrop(x, y, 2.0f, theta, false, true, 0.5f * hlsl::kSheetAbsorbAge), 0u);           // a young bead of the sheet
    RR_CHECK_EQ(s.JoinDrop(x, y, 2.0f, theta, false, true, 1.5f * hlsl::kSheetAbsorbAge), 2000u);        // older: it joins
    RR_CHECK_EQ(s.Ledger().absorbedDrops, 1);
    // With nothing laid on the sheet (SheetJoinFeeds false) a drop still joins - it does not stay on the sheet - but its water runs off
    // with the sheet at once: the depths do not change, the water is booked, and its impact churns the water all the same.
    {
        SheetReference q = fresh();
        const double before = q.Volume();
        RR_CHECK_EQ(q.JoinDrop(x, y, 3.0f, theta, false, false, 1.0f, false), 3000u);
        RR_CHECK(std::fabs(q.Volume() - before) < 1e-15);
        RR_CHECK_NEAR(q.Ledger().joinRunOff * 1e9, 3.0, 1e-6);
        RR_CHECK(std::fabs(q.Balance()) <= 1e-6 * (q.Initial() + q.Ledger().absorbed));
        q.Events(1.0f / 60.0f);
        float w = 0.0f;
        for (float v : q.Turbidity()) w = std::max(w, v);
        RR_CHECK(w > 0.5f);
        // Laying something - the pass's flux over the fed flux, or a slap, a test's deposit, the edge's strip - keeps the water in the sheet.
        RR_CHECK(hlsl::SheetJoinFeeds(2.5e-3f, false));
        RR_CHECK(!hlsl::SheetJoinFeeds(1.5e-3f, false));
        RR_CHECK(hlsl::SheetJoinFeeds(0.0f, true));
    }
    // On a sheet thinner than the mobility cap a joining drop spreads as wide as it must not to raise the water past the depth the frame
    // was stepped for (the host's deepest): a 20 uL drop on the 0.1 mm sheet, stepped for 0.15 mm, leaves no cell over 0.15 mm (over its
    // own footprint the deepest cell is 0.37 mm), a drop on water at the cap keeps its footprint, and the water is kept either way.
    {
        SheetReference q = fresh();
        RR_CHECK_EQ(q.JoinDrop(x, y, 20.0f, theta, false, false, 1.0f, true, 0.15f), 20000u);
        const float deepest = q.MaxDepth() * 1000.0f;
        SheetReference own = fresh();
        own.AbsorbDrop(x, y, 20.0f, theta);
        std::printf("    a 20 uL drop joining a 0.1 mm sheet stepped for 0.15 mm: deepest cell %.3f mm (over its own footprint %.3f mm)\n", deepest,
                    own.MaxDepth() * 1000.0f);
        RR_CHECK(deepest <= 0.15f + 0.002f);
        RR_CHECK(own.MaxDepth() * 1000.0f > 0.3f);
        RR_CHECK(std::fabs(q.Balance()) <= 1e-6 * (q.Initial() + q.Ledger().absorbed));
        // At the cap, or stepped over it, the drop still raises the water by no more than it holds there (SheetJoinGainMm).
        const float shedMm = hlsl::kSheetShedDepth * 1000.0f;
        RR_CHECK_NEAR(hlsl::SheetJoinFootprintMm(20.0f, theta, 0.35f, 0.15f, shedMm), std::sqrt(20.0 / (kPi * 0.35)), 1e-4);
        RR_CHECK_NEAR(hlsl::SheetJoinFootprintMm(20.0f, theta, 0.1f, 0.4f, shedMm), std::sqrt(20.0 / (kPi * 0.1)), 1e-4);
        // A small drop on a deep sheet keeps its own footprint (it adds less than the sheet holds).
        RR_CHECK_NEAR(hlsl::SheetJoinFootprintMm(1.0f, theta, 0.35f, 0.15f, shedMm), hlsl::SheetDropFootprintMm(1.0f, theta), 1e-6);
        // Where the sheet is the deepest already (here = step), each cell may still gain a tenth of its depth.
        RR_CHECK_NEAR(hlsl::SheetJoinFootprintMm(5.0f, theta, 0.1f, 0.1f, shedMm), std::sqrt(5.0 / (kPi * 0.01)), 1e-4);
    }
    // The rule's depth is the drawn contact line's (common/sheet_surface.hlsli kSheetEdgeMm, tests/test_sheet_surface.cpp checks it).
    RR_CHECK(hlsl::SheetDropJoins(30e-6f, 30e-6f, 30e-6f, 30e-6f, 30e-6f));
    RR_CHECK(!hlsl::SheetDropJoins(1e-3f, 1e-3f, 1e-3f, 1e-3f, 29e-6f));
    // Its impact: the cells it joined turn turbid after the frame's events (a 2 uL drop over its footprint), then clear.
    s.Events(1.0f / 60.0f);
    float peak = 0.0f;
    for (float w : s.Turbidity()) peak = std::max(peak, w);
    for (int k = 0; k < 30; ++k) s.Events(1.0f / 60.0f);
    float later = 0.0f;
    for (float w : s.Turbidity()) later = std::max(later, w);
    std::printf("    a 2 uL drop joining: turbidity %.3f after its frame, %.3f half a second later\n", peak, later);
    RR_CHECK(peak > 0.5f);
    RR_CHECK(later < 0.1f * peak);
}

// The turbidity is the air impacts entrain (the review's RV3-3): a splash deposit churns the water, the same flux of mist does not; it
// is gone a few tenths of a second after the splash stops.
RR_TEST(SheetFlux_TurbidityFromImpactsOnly) {
    SheetRefConfig c = GlassConfig(32, 32);
    c.pinMap = false;
    const float fps = 60.0f, dt = 1.0f / fps;
    std::vector<float> flux(static_cast<size_t>(c.nx) * c.ny, 300e-6f * dt); // 300 um/s, a hit's near side
    auto mean = [](const SheetReference& s) {
        double m = 0.0;
        for (float w : s.Turbidity()) m += w;
        return m / static_cast<double>(s.Turbidity().size());
    };
    // The deposit through Deposit with its splash share (a: all splash, b: all mist), then the frame's events and substeps.
    SheetReference a(c), b(c);
    for (int k = 0; k < static_cast<int>(0.3f * fps); ++k) {
        a.Deposit(flux, 1.0f);
        a.Frame(dt);
        b.Deposit(flux, 0.0f);
        b.Frame(dt);
    }
    const double hitA = mean(a), hitB = mean(b);
    for (int k = 0; k < static_cast<int>(0.3f * fps); ++k) {
        a.Frame(dt);
        b.Frame(dt);
    }
    const double afterA = mean(a);
    const double steady = 300.0 * hlsl::kSprayTurbidSeconds / hlsl::kSprayTurbidDepthUm;
    std::printf("    300 um/s for 0.3 s: turbidity %.3f from a splash (steady %.3f), %.3f from mist; 0.3 s after the splash %.3f\n", hitA,
                steady / (1.0 + steady), hitB, afterA);
    RR_CHECK(hitA > 0.7 * steady / (1.0 + steady));
    RR_CHECK(hitB == 0.0);
    RR_CHECK(afterA < 0.25 * hitA);
    RR_CHECK_NEAR(afterA, hitA * std::exp(-0.3 / hlsl::kSprayTurbidSeconds), 0.02);
}

// ---- the solver's stop (the review's R2V4)
// When the host stops the solver (a still residue, or its time is up), what is left as sheet water beads by blocks at once and only
// film-level water and the trail films go to the film: handed over whole, a light pass's residue (2.8 mL, heads up to 0.9 mm) became
// thick film in bars a cell wide and beaded a burst of drops (rain_lab spray_truck_light_30). A residue of lines, heads and film on dry
// glass: after Flush the sheet is empty, the water kept, every block holding 2 uL or more of sheet water made a bead, and the film took
// the film-level water, the trail films and the thin block's water only.
RR_TEST(SheetFlux_StopBeadsTheResidue) {
    SheetRefConfig c = GlassConfig(32, 32);
    c.pinMap = false;
    const double area = static_cast<double>(c.dx) * c.dy;
    SheetReference s(c);
    auto& h = s.Depth();
    // Blocks of 4 x 4 cells from the top-left corner: column i / 4, row (31 - j) / 4; tiles of 2 x 2 blocks.
    for (int j = 4; j < 20; ++j) h[s.Index(9, j)] = 0.12e-3f;    // a rivulet along the slope: 4 blocks of 8.1 uL
    h[s.Index(9, 3)] = 0.9e-3f;                                   // its head, in a block of its own (15.7 uL)
    h[s.Index(20, 10)] = 0.6e-3f;                                 // a head on its own (10.4 uL)
    for (int j = 0; j < 4; ++j)
        for (int i = 24; i < 28; ++i) h[s.Index(i, j)] = 15e-6f;  // film-level water filling a block: the film's
    h[s.Index(28, 15)] = 40e-6f;                                  // a lone thin cell (0.6 uL: its tile holds too little for a bead)
    s.ResetLedger();
    double beadNl = 0.0, filmNl = 0.0, wetCells = 0.0;
    for (int j = 0; j < c.ny; ++j)
        for (int i = 0; i < c.nx; ++i) {
            const float v = h[s.Index(i, j)];
            const bool beads = v >= hlsl::kSheetWetDepth && !(i == 28 && j == 15);
            wetCells += v >= hlsl::kSheetWetDepth ? 1.0 : 0.0;
            beadNl += beads ? (v - hlsl::kSheetTrailDepth) * area * 1e12 : 0.0;
            filmNl += (beads ? hlsl::kSheetTrailDepth : v) * area * 1e12;
        }
    s.Flush();
    const auto& l = s.Ledger();
    std::printf("    residue of %.0f wet cells: beads %lld (%.2f uL, %.2f uL expected), film %.3f uL (%.3f uL expected); sheet now %.2e m^3; "
                "water %+.1e\n",
                wetCells, l.beads, l.beadVolume * 1e9, beadNl * 1e-3, l.film * 1e9, filmNl * 1e-3, s.Volume(), s.Balance() / s.Initial());
    RR_CHECK(s.MaxDepth() == 0.0f);
    RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * s.Initial());
    // The rivulet's four blocks, its head's and the lone head's: everything over the trail films but the lone thin cell.
    RR_CHECK_EQ(l.beads, 6);
    RR_CHECK_NEAR(l.beadVolume * 1e12, beadNl, 1.0);
    RR_CHECK_NEAR(l.film * 1e12, filmNl, 1.0);
    // A bead takes no more than the largest drop: with 10 uL the head's block and the lone head leave the rest to the film.
    SheetReference t(c);
    t.Depth()[t.Index(20, 10)] = 0.6e-3f;
    t.ResetLedger();
    t.Flush(5.0f);
    RR_CHECK_EQ(t.Ledger().beads, 1);
    RR_CHECK_NEAR(t.Ledger().beadVolume * 1e9, 5.0, 1e-3);
    RR_CHECK(std::fabs(t.Balance()) <= 1e-6 * t.Initial());
}

// ---- the fix4c step: beads off the cell lattice, joins at the glass's edge, large joins, a frame's joins (the reviews' RV4-4, R4S-5)
// Where the events pass's beads and shed drops are born in their cells (common/sheet_flux.hlsli SheetBeadSpot, SheetShedSpot), with the GPU's
// hashes of cell and frame (shaders/sheet.hlsl AppendBead, rules 6 and 6c): their positions within the cell spread evenly over it - beads over
// the whole cell, sheds across it and over its downslope half - so that a region beading in one frame draws no rows and columns. The old
// rule (the cell's centre and a third of a cell either way) left the outer two fifths of every cell empty.
RR_TEST(SheetFlux_BeadSpotsAreOffTheGrid) {
    const float2 cell(2.3f / 512.0f, 1.05f / 256.0f);
    constexpr int kBins = 10;
    std::vector<int> bead(kBins * kBins, 0), shedAcross(kBins, 0), shedAlong(kBins, 0), old(kBins * kBins, 0);
    int outside = 0, n = 0;
    for (std::uint32_t frame = 0; frame < 8u; ++frame) {
        const std::uint32_t frameSeed = hlsl::rr_hash(frame * 2654435761u ^ 0x51ED270Bu);
        for (int ty = 0; ty < 64; ++ty)
            for (int tx = 0; tx < 64; ++tx) {
                const float2 centre((tx + 0.5f) * cell.x, (ty + 0.5f) * cell.y);
                const std::uint32_t seed = hlsl::rr_hash3(static_cast<std::uint32_t>(tx), static_cast<std::uint32_t>(ty), frameSeed);
                const float u = hlsl::rr_unorm(seed), v = hlsl::rr_unorm(hlsl::rr_hash(seed + 1u));
                const float2 p = hlsl::SheetBeadSpot(centre, cell, u, v);
                const float fx = p.x / cell.x - tx, fy = p.y / cell.y - ty; // within the cell, 0..1
                if (fx < 0.0f || fx >= 1.0f || fy < 0.0f || fy >= 1.0f) ++outside;
                ++bead[std::clamp(static_cast<int>(fy * kBins), 0, kBins - 1) * kBins + std::clamp(static_cast<int>(fx * kBins), 0, kBins - 1)];
                const float2 q = centre + (float2(u, v) - 0.5f) * 0.6f * cell; // the old rule
                ++old[std::clamp(static_cast<int>((q.y / cell.y - ty) * kBins), 0, kBins - 1) * kBins +
                      std::clamp(static_cast<int>((q.x / cell.x - tx) * kBins), 0, kBins - 1)];
                // A shed down the glass (way (0, -1)): across uniform, along over the lower half (0 .. 0.5 of the cell below its middle).
                const float2 s = hlsl::SheetShedSpot(centre, cell, float2(0.0f, -1.0f), u, v);
                const float sx = s.x / cell.x - tx, sy = 0.5f - (s.y / cell.y - ty); // 0 at the middle, 0.5 at the downslope edge
                if (sx < 0.0f || sx >= 1.0f || sy < 0.0f || sy > 0.5f) ++outside;
                ++shedAcross[std::clamp(static_cast<int>(sx * kBins), 0, kBins - 1)];
                ++shedAlong[std::clamp(static_cast<int>(sy * 2.0f * kBins), 0, kBins - 1)];
                ++n;
            }
    }
    auto chi2 = [](const std::vector<int>& h, int total) {
        const double e = static_cast<double>(total) / h.size();
        double c = 0.0;
        for (int k : h) c += (k - e) * (k - e) / e;
        return c;
    };
    int oldEmpty = 0;
    for (int k : old) oldEmpty += k == 0 ? 1 : 0;
    const double cBead = chi2(bead, n), cAcross = chi2(shedAcross, n), cAlong = chi2(shedAlong, n);
    std::printf("    %d spots: outside their cell %d; chi-square over the cell (10 x 10, 99 dof) beads %.1f, sheds across %.1f and along %.1f (9 dof); the "
                "old rule left %d of 100 bins of the cell empty\n",
                n, outside, cBead, cAcross, cAlong, oldEmpty);
    RR_CHECK_EQ(outside, 0);
    RR_CHECK(cBead < 160.0);  // 99 degrees of freedom: p of 1e-4 at 160
    RR_CHECK(cAcross < 35.0); // 9 degrees of freedom: p of 1e-4 at 33.7
    RR_CHECK(cAlong < 35.0);
    RR_CHECK(oldEmpty >= 60);
}

// A drop joining by the bottom edge leaves its water where it joined (the review's R4S-5): the bump is laid at the drop and cut by the
// edge - the part past it out over the bottom edge, booked -, not moved up onto the glass by its reach (up to 12.5 cells, 49 mm, against
// gravity). Drops of 0.05-0.4 mL (the largest whose bump fits the reach on 0.15 mm) joining the lab's sheet of 0.15 mm on its bottom row:
// the water laid on the glass lies around the drop (its centroid within half the bump's radius above it; moved up by the reach it lay a
// whole radius up), the water past the edge is booked as out over the bottom edge, the bound holds and the water is kept.
RR_TEST(SheetFlux_JoinAtTheBottomEdgeStaysPut) {
    const float theta = 49.5f * static_cast<float>(kPi) / 180.0f;
    SheetRefConfig c = GlassConfig(128, 64);
    c.dx = 2.3f / 512.0f;
    c.dy = 1.05f / 256.0f;
    c.pinMap = false;
    const double nlPerMm = static_cast<double>(c.dx) * c.dy * 1e9;
    const float shedMm = hlsl::kSheetShedDepth * 1000.0f;
    for (float v : {50.0f, 200.0f, 400.0f}) {
        SheetReference s(c);
        for (auto& h : s.Depth()) h = 0.15e-3f;
        s.ResetLedger();
        const std::vector<float> before = s.Depth();
        const float x = 0.5f * c.nx * c.dx, y = 0.3f * c.dy; // on the bottom row
        const std::uint32_t given = s.JoinDrop(x, y, v, theta, false, false, 1.0f);
        double laid = 0.0, moment = 0.0, peakMm = 0.0;
        for (int j = 0; j < c.ny; ++j)
            for (int i = 0; i < c.nx; ++i) {
                const double dh = (s.Depth()[s.Index(i, j)] - before[s.Index(i, j)]) * 1e3; // mm
                laid += dh;
                moment += dh * (j + 0.5) * c.dy;
                peakMm = std::max(peakMm, dh);
            }
        const double centroidMm = (moment / std::max(laid, 1e-12)) * 1e3 - y * 1e3; // mm above the join point
        const float foot = hlsl::SheetJoinFootprintMm(v, theta, 0.15f, 1e9f, shedMm);
        const double radiusMm = hlsl::SheetJoinBumpMm(foot, c.dy * 1e3f);
        const double bound = hlsl::SheetJoinGainMm(0.15f, 1e9f, shedMm);
        const double outBottomNl = s.Ledger().outBottom * 1e12;
        std::printf("    %.0f uL on the bottom row: joined %u nL, %.0f nL out over the bottom edge; on the glass its centroid %.1f mm above where it "
                    "joined (bump radius %.1f mm); peak gain %.3f mm (bound %.3f mm)\n",
                    v, given, outBottomNl, centroidMm, radiusMm, peakMm, bound);
        RR_CHECK_EQ(given, static_cast<std::uint32_t>(v * 1000.0f + 0.5f));
        RR_CHECK(outBottomNl > 0.0);
        RR_CHECK_NEAR(laid * nlPerMm + outBottomNl, given, 1e-4 * given + 2.0);
        RR_CHECK(centroidMm < 0.5 * radiusMm);
        RR_CHECK(peakMm <= 1.1 * bound + 1.0 / nlPerMm);
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + s.Ledger().absorbed));
    }
}

// A drop too large for a bump within the reach joins what fits at its bound and stays a drop with the rest, which joins on the next frames
// (the review's R4S-5: cut to the reach, a 3 mL drop on 0.15 mm stood 0.47 mm against the bound's 0.30 mm, 6.2 mL 0.72 mm). Drops of 1-12 mL
// on the lab's sheet of 0.15 mm: no frame's join raises a cell past the bound, and frame after frame the whole drop joins, the water kept.
RR_TEST(SheetFlux_LargeJoinHoldsTheBound) {
    const float theta = 49.5f * static_cast<float>(kPi) / 180.0f;
    SheetRefConfig c = GlassConfig(160, 128);
    c.dx = 2.3f / 512.0f;
    c.dy = 1.05f / 256.0f;
    c.pinMap = false;
    const double nlPerMm = static_cast<double>(c.dx) * c.dy * 1e9;
    const double bound = hlsl::SheetJoinGainMm(0.15f, 1e9f, hlsl::kSheetShedDepth * 1000.0f); // 0.15 mm: the sheet doubles at most
    for (float v : {1000.0f, 3000.0f, 6200.0f, 12000.0f}) {
        SheetReference s(c);
        for (auto& h : s.Depth()) h = 0.15e-3f;
        s.ResetLedger();
        const float x = 0.5f * c.nx * c.dx, y = 0.5f * c.ny * c.dy;
        float left = v;
        int frames = 0;
        double worstGain = 0.0, firstShare = 0.0;
        while (left > 1e-3f && frames < 60) {
            const std::vector<float> before = s.Depth();
            const std::uint32_t nl = s.JoinDrop(x, y, left, theta, false, false, 1.0f);
            if (frames == 0) firstShare = nl * 1e-3 / v;
            for (size_t k = 0; k < before.size(); ++k) worstGain = std::max(worstGain, (s.Depth()[k] - before[k]) * 1e3);
            left -= nl * 1e-3f;
            // The sheet spreads the joined water between frames (as the substeps would); here it is levelled back to 0.15 mm, its excess
            // booked away, so that each frame's join meets the same sheet.
            for (auto& h : s.Depth()) h = 0.15e-3f;
            s.ResetLedger();
            ++frames;
        }
        std::printf("    %.0f uL on 0.15 mm: %.1f %% joined in the first frame, all in %d frames; worst gain in a frame %.3f mm (bound %.3f mm)\n", v,
                    100.0 * firstShare, frames, worstGain, bound);
        RR_CHECK(left <= 1e-3f);
        RR_CHECK(worstGain <= 1.1 * bound + 1.0 / nlPerMm);
        if (v >= 3000.0f) RR_CHECK(firstShare < 0.99); // (these need a bump wider than the reach)
    }
}

// A frame's joins see each other (the review's RV4-4): drops joining in one frame read the sheet as the frame found it, and their bumps
// stacked - every join of a stroke end's throw onto the same cells. Now each drop reserves its parts in the frame's joins per cell and waits
// a frame where they would go past the bound: 30 drops of 60 uL at one spot of the lab's sheet of 0.15 mm in one JoinDrops raise no cell by
// more than the bound; the others join on the next frames, the water kept. Without the reservation (each drop alone) the cell gained 30 times.
RR_TEST(SheetFlux_FrameJoinsSeeEachOther) {
    using rr::sim::SheetRefDrop;
    const float theta = 49.5f * static_cast<float>(kPi) / 180.0f;
    SheetRefConfig c = GlassConfig(96, 64);
    c.dx = 2.3f / 512.0f;
    c.dy = 1.05f / 256.0f;
    c.pinMap = false;
    SheetReference s(c);
    for (auto& h : s.Depth()) h = 0.15e-3f;
    s.ResetLedger();
    const double bound = hlsl::SheetJoinGainMm(0.15f, 1e9f, hlsl::kSheetShedDepth * 1000.0f);
    std::vector<SheetRefDrop> drops(30);
    for (size_t k = 0; k < drops.size(); ++k) {
        drops[k].x = 0.5f * c.nx * c.dx + (k % 3) * 0.3f * c.dx;
        drops[k].y = 0.5f * c.ny * c.dy;
        drops[k].volumeUl = 60.0f;
        drops[k].theta = theta;
    }
    int frames = 0;
    double worst = 0.0, total = 0.0;
    while (!drops.empty() && frames < 60) {
        const std::vector<float> before = s.Depth();
        std::vector<std::uint32_t> each;
        total += s.JoinDrops(drops, true, 1e9f, &each) * 1e-3;
        for (size_t k = 0; k < before.size(); ++k) worst = std::max(worst, (s.Depth()[k] - before[k]) * 1e3);
        std::vector<SheetRefDrop> still;
        for (size_t k = 0; k < drops.size(); ++k)
            if (each[k] == 0u) still.push_back(drops[k]);
        drops.swap(still);
        // between frames the sheet runs the joined water off (levelled back here, booked away)
        for (auto& h : s.Depth()) h = 0.15e-3f;
        s.ResetLedger();
        ++frames;
    }
    std::printf("    30 drops of 60 uL at one spot of 0.15 mm: joined %.0f uL over %d frames, the worst gain in a frame %.3f mm (bound %.3f mm)\n", total,
                frames, worst, bound);
    RR_CHECK(drops.empty());
    RR_CHECK_NEAR(total, 1800.0, 0.05);
    RR_CHECK(frames >= 10);
    RR_CHECK(worst <= 1.1 * bound + 1e-3);
}
