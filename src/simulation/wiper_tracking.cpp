#include "simulation/wiper_tracking.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "utils/log.h"
#include "utils/random.h"

namespace rr::sim {
namespace {

constexpr double kDeg = kPi / 180.0;
constexpr double kLineSigma = 0.004;   // m: a band's line (texels of about 9 x 6 mm, bands about 2 cm wide)
constexpr double kTipSigma = 0.008;    // m: a band's far end
constexpr double kLineBias = 0.002;    // m: what every line may share (the glass's curvature, parallax)
constexpr double kTipBias = 0.004;     // m: ... every tip
constexpr double kTandemSigma = 0.05;  // m: arms in tandem are alike, not equal
constexpr double kWeakLimit = 0.02;    // m: beyond this along the weak direction, the reference decides it
constexpr double kLockedSigma = 0.03;  // m: the weak direction's reference when it is a stored or locked arm
constexpr double kPriorSigma = 0.10;   // m: ... when it is the typical layout
constexpr double kPullSigma = 0.5;     // m: keeps the fit defined when the bands cannot (all nearly parallel)
constexpr size_t kMaxBands = 600;

double Quantile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    const size_t k = static_cast<size_t>(std::clamp(q, 0.0, 1.0) * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

Vec2 Normal(Vec2 dir) { return {-dir.y, dir.x}; }
Vec2 Direction(double angle) { return {std::cos(angle), std::sin(angle)}; }

double Wrap(double a) { // to [-pi, pi)
    a = std::fmod(a + kPi, kTwoPi);
    if (a < 0.0) a += kTwoPi;
    return a - kPi;
}

// The fit's unknowns: the pivot, the offset of the blade's line and the radius of the blade's tip circle.
struct Geo {
    Vec2 p;
    double d = 0.0, r = 0.0;
};

// One band as the fit sees it: its line n.p + d = c (n left of its outward direction) and its far end.
struct Obs {
    Vec2 n, tip;
    double c = 0.0, angle = 0.0; // angle: unwrapped about the bands' mean direction
    bool tipUsable = true; // the far end is the blade's own tip, inside the glass
};

// What pulls the fit besides the bands: the weak direction's reference, a tandem partner, a weak pull to the start.
struct Terms {
    Vec2 n0, pRef;
    double dRef = 0.0, refSigma = 0.0; // (n0.(p - pRef) - (d - dRef)) / (2 sigma): the slide along the weak direction
    bool tandem = false;
    double dPartner = 0.0, yPartner = 0.0, rPartner = 0.0;
    Geo pull;
};

struct Normal4 {
    double m[4][4] = {}, v[4] = {};
    double chi = 0.0;
    int rows = 0;
    void Add(const double j[4], double r, double w) {
        for (int x = 0; x < 4; ++x) {
            for (int y = 0; y < 4; ++y) m[x][y] += w * j[x] * j[y];
            v[x] += w * j[x] * r;
        }
        chi += w * r * r;
        ++rows;
    }
};

// m x = v by elimination with partial pivoting; false when singular.
bool Solve4(const double m[4][4], const double v[4], double x[4]) {
    double a[4][5];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) a[r][c] = m[r][c];
        a[r][4] = v[r];
    }
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-14) return false;
        for (int k = 0; k < 5; ++k) std::swap(a[c][k], a[p][k]);
        for (int r = c + 1; r < 4; ++r) {
            const double f = a[r][c] / a[c][c];
            for (int k = c; k < 5; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int c = 3; c >= 0; --c) {
        double s = a[c][4];
        for (int k = c + 1; k < 4; ++k) s -= a[c][k] * x[k];
        x[c] = s / a[c][c];
    }
    return true;
}

// The largest eigenvalue of a symmetric 3x3 matrix (closed form).
double LargestEigen(const double a[3][3]) {
    const double p1 = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];
    if (p1 < 1e-30) return std::max({a[0][0], a[1][1], a[2][2]});
    const double q = (a[0][0] + a[1][1] + a[2][2]) / 3.0;
    const double p2 = (a[0][0] - q) * (a[0][0] - q) + (a[1][1] - q) * (a[1][1] - q) + (a[2][2] - q) * (a[2][2] - q) + 2.0 * p1;
    const double p = std::sqrt(p2 / 6.0);
    double b[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) b[r][c] = (a[r][c] - (r == c ? q : 0.0)) / p;
    const double det = b[0][0] * (b[1][1] * b[2][2] - b[1][2] * b[2][1]) - b[0][1] * (b[1][0] * b[2][2] - b[1][2] * b[2][0]) +
                       b[0][2] * (b[1][0] * b[2][1] - b[1][1] * b[2][0]);
    return q + 2.0 * p * std::cos(std::acos(std::clamp(0.5 * det, -1.0, 1.0)) / 3.0);
}

void AddTerms(Normal4& eq, const Terms& t, const Geo& g) {
    if (t.refSigma > 0.0) {
        const double s = 1.0 / (2.0 * t.refSigma), j[4] = {t.n0.x * s, t.n0.y * s, -s, 0.0};
        eq.Add(j, (Dot(t.n0, g.p - t.pRef) - (g.d - t.dRef)) * s, 1.0);
    }
    if (t.tandem) {
        const double w = 1.0 / (kTandemSigma * kTandemSigma);
        const double jd[4] = {0, 0, 1, 0}, jy[4] = {0, 1, 0, 0}, jr[4] = {0, 0, 0, 1};
        eq.Add(jd, g.d - t.dPartner, w);
        eq.Add(jy, g.p.y - t.yPartner, w);
        eq.Add(jr, g.r - t.rPartner, w);
    }
    const double w = 1.0 / (kPullSigma * kPullSigma);
    const double jx[4] = {1, 0, 0, 0}, jy[4] = {0, 1, 0, 0}, jd[4] = {0, 0, 1, 0}, jr[4] = {0, 0, 0, 1};
    eq.Add(jx, g.p.x - t.pull.p.x, w);
    eq.Add(jy, g.p.y - t.pull.p.y, w);
    eq.Add(jd, g.d - t.pull.d, w);
    eq.Add(jr, g.r - t.pull.r, w);
}

// Line rows (linear in pivot and offset) and tip rows |tip - p| = r (Gauss-Newton), each kept one.
void AddRows(Normal4& eq, const std::vector<Obs>& obs, const std::vector<char>& keepLine, const std::vector<char>& keepTip, const Geo& g,
             double lineWeight = 1.0 / (kLineSigma * kLineSigma), double tipWeight = 1.0 / (kTipSigma * kTipSigma)) {
    for (size_t i = 0; i < obs.size(); ++i) {
        if (keepLine[i]) {
            const double j[4] = {obs[i].n.x, obs[i].n.y, 1.0, 0.0};
            eq.Add(j, Dot(obs[i].n, g.p) + g.d - obs[i].c, lineWeight);
        }
        if (keepTip[i]) {
            const Vec2 e = obs[i].tip - g.p;
            const double len = std::max(Length(e), 1e-6);
            const double j[4] = {-e.x / len, -e.y / len, 0.0, -1.0};
            eq.Add(j, len - g.r, tipWeight);
        }
    }
}

void GaussNewton(const std::vector<Obs>& obs, const std::vector<char>& keepLine, const std::vector<char>& keepTip, const Terms& t, Geo& g, int iterations) {
    for (int it = 0; it < iterations; ++it) {
        Normal4 eq;
        AddRows(eq, obs, keepLine, keepTip, g);
        AddTerms(eq, t, g);
        const double rhs[4] = {-eq.v[0], -eq.v[1], -eq.v[2], -eq.v[3]};
        double step[4];
        if (!Solve4(eq.m, rhs, step)) return;
        g.p += Vec2{step[0], step[1]};
        g.d += step[2];
        g.r += step[3];
    }
}

// How far the data leaves the pivot along its weakest direction: the largest axis of the pivot and offset's covariance
// (the tip radius marginalised). Two parts: the noise (scaled up by the residuals when they exceed the rows' sigmas),
// which averages down with more bands, and a bias every band shares (the glass's curvature, parallax: about 2 mm on a
// line, 4 mm on a tip), which does not - what a slide must move the rows by, on average, to stand out of it.
double WeakSigma(const std::vector<Obs>& obs, const std::vector<char>& keepLine, const std::vector<char>& keepTip, const Geo& g) {
    const double lines = static_cast<double>(std::count(keepLine.begin(), keepLine.end(), char{1}));
    const double tips = static_cast<double>(std::count(keepTip.begin(), keepTip.end(), char{1}));
    auto axis = [&](double lineWeight, double tipWeight, bool scaled) {
        Normal4 eq;
        AddRows(eq, obs, keepLine, keepTip, g, lineWeight, tipWeight);
        if (tips == 0.0) {
            const double j[4] = {0, 0, 0, 1};
            eq.Add(j, 0.0, 1.0); // no tips: the radius is free and plays no part
        }
        double cov[4][4];
        for (int c = 0; c < 4; ++c) {
            const double unit[4] = {c == 0 ? 1.0 : 0.0, c == 1 ? 1.0 : 0.0, c == 2 ? 1.0 : 0.0, c == 3 ? 1.0 : 0.0};
            double col[4];
            if (!Solve4(eq.m, unit, col)) return 1.0;
            for (int r = 0; r < 4; ++r) cov[r][c] = col[r];
        }
        const double scale = scaled ? std::max(1.0, eq.chi / std::max(1, eq.rows - 4)) : 1.0;
        double block[3][3];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) block[r][c] = 0.5 * (cov[r][c] + cov[c][r]) * scale;
        return std::sqrt(std::max(0.0, LargestEigen(block)));
    };
    const double noise = axis(1.0 / (kLineSigma * kLineSigma), 1.0 / (kTipSigma * kTipSigma), true);
    const double bias = axis(1.0 / (kLineBias * kLineBias * std::max(lines, 1.0)), 1.0 / (kTipBias * kTipBias * std::max(tips, 1.0)), false);
    return std::sqrt(noise * noise + bias * bias);
}

} // namespace

std::vector<BladeLine> FindBladeLines(const std::vector<Vec2>& points, int maxLines, double tolerance, int minInliers, double minLength) {
    std::vector<BladeLine> out;
    std::vector<Vec2> pts = points;
    Pcg32 rng(0x5EEDB1ADEull); // deterministic: the same frame gives the same lines
    for (int attempt = 0; attempt < maxLines + 2 && static_cast<int>(out.size()) < maxLines && static_cast<int>(pts.size()) >= minInliers; ++attempt) {
        const auto n = static_cast<std::uint32_t>(pts.size());
        int bestCount = 0;
        Vec2 origin, dir;
        for (int it = 0; it < 300; ++it) {
            const Vec2 a = pts[rng.NextU32() % n], b = pts[rng.NextU32() % n];
            const double len = Length(b - a);
            if (len < 0.05) continue; // far-apart pairs give a stable direction
            const Vec2 u = (b - a) / len, nrm = Normal(u);
            int count = 0;
            for (const Vec2& p : pts) count += std::fabs(Dot(p - a, nrm)) < tolerance ? 1 : 0;
            if (count > bestCount) {
                bestCount = count;
                origin = a;
                dir = u;
            }
        }
        if (bestCount < minInliers) break;
        // Least squares: the principal axis of the inliers, twice (the second pass with the refined line).
        std::vector<Vec2> in;
        for (int pass = 0; pass < 2; ++pass) {
            in.clear();
            const Vec2 nrm = Normal(dir);
            for (const Vec2& p : pts)
                if (std::fabs(Dot(p - origin, nrm)) < tolerance) in.push_back(p);
            if (in.size() < 2) break;
            Vec2 c;
            for (const Vec2& p : in) c += p;
            c = c / static_cast<double>(in.size());
            double sxx = 0.0, sxy = 0.0, syy = 0.0;
            for (const Vec2& p : in) {
                const Vec2 d = p - c;
                sxx += d.x * d.x;
                sxy += d.x * d.y;
                syy += d.y * d.y;
            }
            const double a = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
            dir = {std::cos(a), std::sin(a)};
            origin = c;
        }
        std::vector<double> ts;
        ts.reserve(in.size());
        for (const Vec2& p : in) ts.push_back(Dot(p - origin, dir));
        BladeLine l;
        l.point = origin;
        l.dir = dir;
        l.tMin = Quantile(ts, 0.02);
        l.tMax = Quantile(ts, 0.98);
        l.inliers = static_cast<int>(in.size());
        // The band's points leave the set whether it counts or not (a short blob is no blade).
        const Vec2 nrm = Normal(dir);
        std::erase_if(pts, [&](const Vec2& p) { return std::fabs(Dot(p - origin, nrm)) < 1.5 * tolerance; });
        if (l.tMax - l.tMin >= minLength && l.inliers >= minInliers) out.push_back(l);
    }
    return out;
}

std::vector<BladeLine> BladeBands(const std::vector<Vec2>& points) {
    // More bands than arms first: an arm raised off the glass shows as a band of its own beside its blade, and lines
    // fitted through what is left (the arms' roots, scattered texels) are sparse.
    std::vector<BladeLine> lines = FindBladeLines(points, WiperCalibrator::kMaxArms + 3);
    auto density = [](const BladeLine& l) { return l.inliers / std::max(l.tMax - l.tMin, 0.05); };
    double densest = 0.0;
    for (const auto& l : lines) densest = std::max(densest, density(l));
    std::erase_if(lines, [&](const BladeLine& l) { return density(l) < 0.5 * densest; });
    // One band per wiper: of two nearly parallel bands side by side (arm and blade), the longer.
    std::sort(lines.begin(), lines.end(), [](const BladeLine& a, const BladeLine& b) { return a.tMax - a.tMin > b.tMax - b.tMin; });
    std::vector<BladeLine> out;
    for (const auto& l : lines) {
        const Vec2 c = l.point + l.dir * (0.5 * (l.tMin + l.tMax));
        bool twin = false;
        for (const auto& o : out) {
            const Vec2 oc = o.point + o.dir * (0.5 * (o.tMin + o.tMax));
            const double along = std::fabs(Dot(c - oc, o.dir)), across = std::fabs(Dot(c - oc, Normal(o.dir)));
            twin |= std::fabs(Dot(l.dir, o.dir)) > std::cos(10.0 * kPi / 180.0) && across < 0.12 && along < 0.5 * (o.tMax - o.tMin);
        }
        if (!twin && static_cast<int>(out.size()) < WiperCalibrator::kMaxArms) out.push_back(l);
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ set-up

WiperCalibrator::ArmFit WiperCalibrator::NewArm(const WiperArm& prior) {
    ArmFit f;
    f.key = nextKey_++;
    f.prior = f.fit = prior;
    return f;
}

void WiperCalibrator::Restart() {
    arms_.clear();
    for (const auto& a : prior_) arms_.push_back(NewArm(a));
    for (int& c : bandCounts_) c = 0;
    framesWithBands_ = 0;
    frames_ = 0;
    nextId_ = 0;
    pool_.clear();
    applied_.clear();
    confirmFrames_ = 0;
    confirmResiduals_.clear();
    recentLengths_.clear();
}

void WiperCalibrator::SetPrior(const std::vector<WiperArm>& arms) {
    // Left to right: the order the bands of one frame are matched in before anything is locked.
    prior_ = arms;
    std::sort(prior_.begin(), prior_.end(), [](const WiperArm& l, const WiperArm& r) { return l.pivot.x < r.pivot.x; });
    template_ = prior_.empty() ? WiperArm{} : prior_.front();
    store_ = StoreState::None;
    Restart();
}

void WiperCalibrator::Reset() {
    store_ = StoreState::None;
    Restart();
}

void WiperCalibrator::UpdatePrior(const std::vector<WiperArm>& arms) {
    if (arms.empty()) return;
    prior_ = arms;
    std::sort(prior_.begin(), prior_.end(), [](const WiperArm& l, const WiperArm& r) { return l.pivot.x < r.pivot.x; });
    template_ = prior_.front();
    // The arms still measuring take the nearest new guess; their bands stay.
    for (auto& a : arms_) {
        if (a.locked) continue;
        const WiperArm* best = &prior_.front();
        for (const auto& p : prior_)
            if (std::fabs(p.pivot.x - a.prior.pivot.x) < std::fabs(best->pivot.x - a.prior.pivot.x)) best = &p;
        a.prior = *best;
    }
}

void WiperCalibrator::SetGlass(double width, double height) {
    glassW_ = std::max(0.0, width);
    glassH_ = std::max(0.0, height);
}

bool WiperCalibrator::InGlass(Vec2 p) const {
    if (glassW_ <= 0.0 || glassH_ <= 0.0) return true;
    return std::fabs(p.x) <= 0.5 * glassW_ - 0.03 && p.y >= 0.03 && p.y <= glassH_ - 0.03;
}

void WiperCalibrator::SetStored(const std::vector<WiperArm>& arms, const std::vector<Quality>& quality) {
    std::vector<size_t> order(arms.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t l, size_t r) { return arms[l].pivot.x < arms[r].pivot.x; });
    if (prior_.empty() && !arms.empty()) { // measuring from scratch (a stored set the glass does not confirm) starts from them
        for (size_t i : order) prior_.push_back(arms[i]);
        template_ = prior_.front();
    }
    Restart();
    arms_.clear();
    for (size_t i : order) {
        const WiperArm& w = arms[i];
        ArmFit f = NewArm(w);
        f.locked = f.stored = f.goodTipFit = f.everFitted = true;
        f.id = nextId_++;
        f.lastGood = w;
        f.good = {w.pivot, w.offset, w.length};
        f.lastGoodQ = i < quality.size() ? quality[i] : Quality{};
        f.lockX = w.pivot.x;
        f.lo = std::min(w.parkAngle, w.parkAngle + w.sweepAngle);
        f.hi = std::max(w.parkAngle, w.parkAngle + w.sweepAngle);
        f.centre = 0.5 * (f.lo + f.hi);
        f.parkLow = w.sweepAngle >= 0.0;
        f.n0 = Normal(Direction(f.centre));
        arms_.push_back(f);
    }
    store_ = arms.empty() ? StoreState::None : StoreState::Confirming;
    // The caller wipes with them from the start: they are what was applied.
    MarkApplied();
}

void WiperCalibrator::Transform(const double a[4], Vec2 b) {
    auto point = [&](Vec2 v) { return Vec2{a[0] * v.x + a[1] * v.y + b.x, a[2] * v.x + a[3] * v.y + b.y}; };
    auto dir = [&](Vec2 v) { return Normalize(Vec2{a[0] * v.x + a[1] * v.y, a[2] * v.x + a[3] * v.y}, v); };
    const double turn = std::atan2(a[2], a[0]);
    auto move = [&](WiperArm& w) {
        w.pivot = point(w.pivot);
        w.parkAngle = Wrap(w.parkAngle + turn);
    };
    for (auto& w : prior_) move(w);
    move(template_);
    for (auto& f : arms_) {
        move(f.prior);
        move(f.fit);
        move(f.lastGood);
        for (auto& h : f.history) move(h);
        f.cand.pivot = point(f.cand.pivot);
        f.good.pivot = point(f.good.pivot);
        f.lastCentre = point(f.lastCentre);
        f.n0 = dir(f.n0);
        f.centre += turn;
        f.lo += turn;
        f.hi += turn;
        f.candLo += turn;
        f.candHi += turn;
        for (auto& band : f.bands) {
            band.nearEnd = point(band.nearEnd);
            band.farEnd = point(band.farEnd);
            band.dir = dir(band.dir);
        }
    }
    for (auto& p : pool_) {
        p.centre = point(p.centre);
        p.line.point = point(p.line.point);
        p.line.dir = dir(p.line.dir);
    }
    for (auto& [id, w] : applied_) move(w);
}

// ------------------------------------------------------------------------------------------------ bands

void WiperCalibrator::AddBand(ArmFit& a, const BladeLine& l, Vec2 centre, bool outward, bool merged) {
    // Oriented away from a locked arm's pivot; otherwise like the arm's previous band (a blade turns smoothly), the first
    // one upward, the way blades point on the glass (rightward when it lies flat). A guessed pivot must not orient them:
    // one a few decimetres off flips the bands seen beside it and wrecks the stroke.
    Band b;
    if (outward) b.dir = Dot(l.dir, centre - a.lastGood.pivot) >= 0.0 ? l.dir : -l.dir;
    else if (!a.bands.empty()) b.dir = Dot(l.dir, a.bands.back().dir) >= 0.0 ? l.dir : -l.dir;
    else b.dir = (std::fabs(l.dir.y) > 0.2 ? l.dir.y > 0.0 : l.dir.x > 0.0) ? l.dir : -l.dir;
    b.length = l.tMax - l.tMin;
    b.nearEnd = centre - b.dir * (0.5 * b.length);
    b.farEnd = centre + b.dir * (0.5 * b.length);
    b.nearInGlass = InGlass(b.nearEnd);
    b.farInGlass = InGlass(b.farEnd);
    b.merged = merged;
    a.bands.push_back(b);
    if (a.bands.size() > kMaxBands) a.bands.erase(a.bands.begin());
    a.lastCentre = centre;
    a.lastSeen = frames_;
    a.seen = a.gotBand = true;
}

void WiperCalibrator::AddFrame(const std::vector<Vec2>& movingPoints, bool fullView) {
    if (arms_.empty()) return;
    ++frames_;
    for (auto& a : arms_) a.fresh = a.gotBand = false;
    const auto lines = BladeBands(movingPoints);
    if (lines.empty()) return;
    std::vector<Vec2> centres;
    for (const auto& l : lines) centres.push_back(l.point + l.dir * (0.5 * (l.tMin + l.tMax)));
    const bool anyLocked = std::any_of(arms_.begin(), arms_.end(), [](const ArmFit& a) { return a.locked; });
    // Two blades lined up (near park) read as one band about twice as long as the bands of every arm usually are.
    std::vector<char> merged(lines.size(), 0);
    {
        const double typical = recentLengths_.size() >= 20 ? Quantile(std::vector<double>(recentLengths_.begin(), recentLengths_.end()), 0.5) : 1e9;
        for (size_t i = 0; i < lines.size(); ++i) {
            merged[i] = lines[i].tMax - lines[i].tMin > 1.6 * typical ? 1 : 0;
            recentLengths_.push_back(lines[i].tMax - lines[i].tMin);
            if (recentLengths_.size() > 400) recentLengths_.pop_front();
        }
    }

    // How many arms, until one is locked: the most bands seen together in a good share of the full-view frames (near park
    // the blades line up and merge, and one may be off the glass for part of the stroke). A different count starts the
    // arms over from this frame. Once an arm is locked the count only grows (a new arm) until Reset.
    if (!anyLocked && fullView) {
        ++bandCounts_[std::min<size_t>(lines.size(), kMaxArms)];
        ++framesWithBands_;
        int count = 1;
        for (int k = kMaxArms, atLeast = 0; k >= 1; --k) {
            atLeast += bandCounts_[k];
            if (atLeast >= std::max(8, framesWithBands_ / 6)) {
                count = k;
                break;
            }
        }
        if (framesWithBands_ >= 8 && count != static_cast<int>(arms_.size()) && static_cast<int>(lines.size()) == count) {
            std::vector<size_t> order(lines.size());
            for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](size_t l, size_t r) { return centres[l].x < centres[r].x; });
            arms_.clear();
            for (size_t k = 0; k < order.size(); ++k) {
                WiperArm prior = template_;
                prior.pivot = {centres[order[k]].x, template_.pivot.y};
                ArmFit f = NewArm(prior);
                f.lastCentre = centres[order[k]];
                f.seen = true;
                arms_.push_back(f);
            }
        }
    }

    // Which arm each band belongs to. A locked arm: the band whose line passes its pivot at its offset (within 3 cm, more
    // beyond the stroke seen so far when its slide is uncertain) and lies within its reach; the closest one, one per
    // arm. A band merged with another blade or with the arm fails the reach and is left out.
    std::vector<int> owner(lines.size(), -1);
    std::vector<double> explained(lines.size(), 1e9); // smallest line residual to a locked arm
    if (anyLocked) {
        struct Pair {
            double r;
            size_t band, arm;
        };
        std::vector<Pair> pairs;
        for (size_t k = 0; k < arms_.size(); ++k) {
            const ArmFit& a = arms_[k];
            if (!a.locked) continue;
            const WiperArm& w = a.lastGood;
            for (size_t i = 0; i < lines.size(); ++i) {
                const Vec2 u = Dot(lines[i].dir, centres[i] - w.pivot) >= 0.0 ? lines[i].dir : -lines[i].dir;
                const double r = std::fabs(Dot(Normal(u), w.pivot - centres[i]) + w.offset);
                explained[i] = std::min(explained[i], r);
                const double angle = a.centre + Wrap(std::atan2(u.y, u.x) - a.centre);
                const double beyond = std::min(std::max({a.lo - angle, angle - a.hi, 0.0}), 0.5 * kPi);
                const double gate = 0.03 + 3.0 * a.lastGoodQ.sigmaSMm * 0.001 * (1.0 - std::cos(beyond));
                // The reach seen so far may still be short (ends cut by the glass or the picture until then): what it
                // must keep out is a blade lined up with this one, or its arm, which reach far beyond either end.
                const double half = 0.5 * (lines[i].tMax - lines[i].tMin);
                const double rn = Length(centres[i] - u * half - w.pivot), rf = Length(centres[i] + u * half - w.pivot);
                if (r < gate && rn >= std::min(w.inner - 0.05, 0.5 * w.inner) && rf <= std::max(w.length + 0.05, 1.25 * w.length) &&
                    2.0 * half <= 1.3 * (w.length - w.inner) + 0.05)
                    pairs.push_back({r, i, k});
            }
        }
        std::sort(pairs.begin(), pairs.end(), [](const Pair& l, const Pair& r) { return l.r < r.r; });
        std::vector<char> taken(arms_.size(), 0);
        for (const auto& p : pairs) {
            if (owner[p.band] >= 0 || taken[p.arm]) continue;
            owner[p.band] = static_cast<int>(p.arm);
            taken[p.arm] = 1;
        }
    }
    // The arms not locked yet take what no locked arm explains: with one band per arm, left to right (the blades keep
    // their order across the glass); otherwise the arm whose blade was last seen nearest.
    std::vector<size_t> rest, open;
    for (size_t i = 0; i < lines.size(); ++i)
        if (owner[i] < 0 && explained[i] >= 0.04) rest.push_back(i);
    for (size_t k = 0; k < arms_.size(); ++k)
        if (!arms_[k].locked) open.push_back(k);
    if (!rest.empty() && !open.empty()) {
        if (rest.size() == open.size()) {
            std::sort(rest.begin(), rest.end(), [&](size_t l, size_t r) { return centres[l].x < centres[r].x; });
            for (size_t k = 0; k < rest.size(); ++k) owner[rest[k]] = static_cast<int>(open[k]);
        } else {
            for (size_t i : rest) {
                double best = 0.25; // m: farther than that from where a blade was, it is no blade of these arms
                for (size_t k : open)
                    if (arms_[k].seen && Length(centres[i] - arms_[k].lastCentre) < best) {
                        best = Length(centres[i] - arms_[k].lastCentre);
                        owner[i] = static_cast<int>(k);
                    }
            }
        }
    }
    // Bands no arm explains, in full view: when they keep coming (8 frames out of the last 120), an arm of their own.
    if (anyLocked) {
        if (fullView)
            for (size_t i : rest)
                if (owner[i] < 0) pool_.push_back({frames_, centres[i], lines[i], merged[i] != 0});
        std::erase_if(pool_, [&](const PoolBand& p) { return p.frame < frames_ - 120; });
        int distinct = 0;
        for (size_t i = 0; i < pool_.size(); ++i) distinct += i == 0 || pool_[i].frame != pool_[i - 1].frame ? 1 : 0;
        if (distinct >= 8 && arms_.size() < static_cast<size_t>(kMaxArms)) {
            WiperArm prior = template_;
            prior.pivot = {pool_.back().centre.x, template_.pivot.y};
            ArmFit f = NewArm(prior);
            // The newest band and those chained to it back in time (a blade's middle moves little between frames).
            std::vector<const PoolBand*> chain;
            Vec2 at = pool_.back().centre;
            for (auto it = pool_.rbegin(); it != pool_.rend(); ++it)
                if (Length(it->centre - at) < 0.25) {
                    chain.push_back(&*it);
                    at = it->centre;
                }
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) AddBand(f, (*it)->line, (*it)->centre, false, (*it)->merged);
            arms_.push_back(f);
            pool_.clear();
            LogInfo("Wiper calibration: a new arm (bands no measured arm explains, {} frames)", distinct);
        }
    }
    for (size_t i = 0; i < lines.size(); ++i)
        if (owner[i] >= 0) {
            ArmFit& a = arms_[static_cast<size_t>(owner[i])];
            AddBand(a, lines[i], centres[i], a.locked, merged[i] != 0);
        }
    // Arms in tandem: their blades parallel in the same frame.
    for (size_t i = 0; i < lines.size(); ++i)
        for (size_t j = i + 1; j < lines.size(); ++j) {
            if (owner[i] < 0 || owner[j] < 0 || owner[i] == owner[j]) continue;
            if (std::fabs(lines[i].dir.x * lines[j].dir.y - lines[i].dir.y * lines[j].dir.x) > std::sin(3.0 * kDeg)) continue;
            ArmFit& a = arms_[static_cast<size_t>(owner[i])];
            ArmFit& b = arms_[static_cast<size_t>(owner[j])];
            auto bump = [](ArmFit& x, int key) {
                for (auto& [k, n] : x.parallel)
                    if (k == key) {
                        ++n;
                        return;
                    }
                x.parallel.push_back({key, 1});
            };
            bump(a, b.key);
            bump(b, a.key);
        }

    // Stored arms: the first 20 full-view frames must show bands on their lines.
    if (store_ == StoreState::Confirming && fullView) {
        for (size_t i = 0; i < lines.size(); ++i) confirmResiduals_.push_back(explained[i]);
        if (++confirmFrames_ >= 20) {
            const double median = Quantile(confirmResiduals_, 0.5);
            confirmResiduals_.clear();
            if (median < 0.015) {
                store_ = StoreState::Confirmed;
                LogInfo("Wiper calibration: the stored arms match the blades seen (median line residual {:.1f} mm)", median * 1000.0);
            } else {
                LogInfo("Wiper calibration: the stored arms do not match the blades seen (median line residual {:.1f} mm): measuring from scratch",
                        median * 1000.0);
                Restart();
                store_ = StoreState::Rejected;
                return;
            }
        }
    }

    for (auto& a : arms_) {
        if (!a.gotBand) continue;
        Refit(a, Partner(a));
        a.fresh = a.fitted;
        Update(a, fullView);
    }
    // An arm still measuring that has not been seen for long beside locked ones is no arm (a band that came and went).
    if (anyLocked) std::erase_if(arms_, [&](const ArmFit& a) { return !a.locked && a.lastSeen < frames_ - 300; });
}

const WiperCalibrator::ArmFit* WiperCalibrator::Partner(const ArmFit& a) const {
    const ArmFit* best = nullptr;
    int most = 4; // frames: a few parallel by chance are no tandem
    for (const auto& [key, count] : a.parallel) {
        if (count <= most) continue;
        // A partner whose own slide is measured (or locked): two arms both left open must not settle each other.
        for (const auto& b : arms_)
            if (b.key == key && (b.locked || (b.fitted && !b.weakFixed))) {
                best = &b;
                most = count;
            }
    }
    return best;
}

// ------------------------------------------------------------------------------------------------ the fit

void WiperCalibrator::Refit(ArmFit& a, const ArmFit* partner) {
    a.fitted = a.tipFit = a.weakFixed = a.weakByPartner = false;
    const size_t n = a.bands.size();
    if (n < 8) return;
    // The bands' mean direction (angles are unwrapped about it: a stroke may cross +-180 deg) and its normal n0, along
    // which the lines leave the pivot weak.
    double th0 = 0.0;
    Vec2 n0;
    std::vector<Obs> obs(n);
    // The blade's whole band length: of its bands, the long end (most are cut by the picture on an arm at its edge, a
    // few near park are two blades lined up). Longer than that by 30%: two blades in one band, whose middle and ends are
    // no blade's. Its tip is the blade's own only when the band is seen whole, or cut at its inner end by the glass.
    std::vector<char> single(n, 1);
    double wholeLength = 0.0;
    {
        std::vector<double> lengths;
        for (const auto& b : a.bands)
            if (!b.merged) lengths.push_back(b.length);
        wholeLength = lengths.empty() ? 0.0 : Quantile(lengths, 0.85);
        for (size_t i = 0; i < n; ++i) single[i] = !a.bands[i].merged && a.bands[i].length <= 1.3 * wholeLength ? 1 : 0;
    }
    auto build = [&]() {
        Vec2 mean;
        for (const auto& b : a.bands) mean += b.dir;
        th0 = std::atan2(mean.y, mean.x);
        n0 = Normal(Direction(th0));
        for (size_t i = 0; i < n; ++i) {
            const Band& b = a.bands[i];
            obs[i].n = Normal(b.dir);
            obs[i].c = Dot(obs[i].n, (b.nearEnd + b.farEnd) * 0.5);
            obs[i].tip = b.farEnd;
            obs[i].tipUsable = b.farInGlass && single[i] && (b.length >= 0.85 * wholeLength || !b.nearInGlass);
            obs[i].angle = th0 + Wrap(std::atan2(b.dir.y, b.dir.x) - th0);
        }
        return Length(mean) >= 0.3 * static_cast<double>(n); // else directions all over: no one blade
    };
    if (!build()) return;

    // The reference along the weak direction: the arm itself once locked (stored or measured), the typical layout before.
    const Geo ref = a.locked ? Geo{a.good.pivot, a.good.offset, a.good.tip} : Geo{a.prior.pivot, a.prior.offset, a.prior.length};
    Terms t;
    t.pRef = ref.p;
    t.dRef = ref.d;
    t.refSigma = a.locked ? kLockedSigma : kPriorSigma;
    t.pull = ref;
    Geo partnerGeo;
    if (partner) {
        partnerGeo = partner->locked ? Geo{partner->good.pivot, partner->good.offset, partner->good.tip}
                                     : Geo{partner->cand.pivot, partner->cand.offset, partner->cand.tip};
        t.tandem = true;
        t.dPartner = partnerGeo.d;
        t.yPartner = partnerGeo.p.y;
        t.rPartner = partnerGeo.r;
    }

    std::vector<char> keepLine = single, noTips(n, 0), keepTip(n, 0);
    // Lines alone with the weak direction held at the reference: where the lines put the pivot, but for the slide.
    Geo g = ref;
    auto holdLines = [&]() {
        t.n0 = n0;
        Terms hold = t;
        hold.tandem = false;
        hold.refSigma = 0.001;
        g = ref;
        GaussNewton(obs, keepLine, noTips, hold, g, 2);
    };
    holdLines();
    if (!a.locked) {
        // Bands oriented the other way round all together (a first band taken pointing inward): the same pivot, the
        // offset of the other side. Turned outward.
        size_t inward = 0;
        for (const auto& b : a.bands) inward += Dot(b.dir, (b.nearEnd + b.farEnd) * 0.5 - g.p) < 0.0 ? 1 : 0;
        if (inward > n / 2) {
            for (auto& b : a.bands) {
                b.dir = -b.dir;
                std::swap(b.nearEnd, b.farEnd);
                std::swap(b.nearInGlass, b.farInGlass);
            }
            build();
            holdLines();
        }
    }
    a.n0 = n0;
    // The slide: the tips seen whole lie on one circle about the true pivot only. Searched over +-0.5 m: the slide that
    // puts the tips of the most different blade angles (2 deg bins: a blade lingering at a reversal counts once) on one
    // circle, within 1.2 cm.
    std::vector<size_t> tips;
    for (size_t i = 0; i < n; ++i)
        if (obs[i].tipUsable) tips.push_back(i);
    if (tips.size() > 160) { // every few: the angle bins counted are as many, the search a fraction of a millisecond
        const size_t stride = (tips.size() + 159) / 160;
        std::vector<size_t> some;
        for (size_t k = 0; k < tips.size(); k += stride) some.push_back(tips[k]);
        tips.swap(some);
    }
    double radius = a.prior.length;
    {
        std::vector<double> r;
        for (size_t i : tips) r.push_back(Length(obs[i].tip - g.p));
        if (!r.empty()) radius = Quantile(r, 0.9);
    }
    if (tips.size() >= 8) {
        constexpr int kBins = 180;
        int bestScore = 0;
        double bestSlide = 0.0, bestRadius = radius;
        std::vector<std::pair<double, int>> radii; // radius, angle bin
        auto score = [&](double s) {
            const Vec2 p = g.p + n0 * s;
            const double d = g.d - s;
            if (std::fabs(d) > kMaxOffset || p.y < kPivotYMin || p.y > kPivotYMax) return;
            radii.clear();
            for (size_t i : tips)
                radii.push_back({Length(obs[i].tip - p), std::clamp(static_cast<int>((obs[i].angle - th0 + kPi) / (2.0 * kDeg)), 0, kBins - 1)});
            std::sort(radii.begin(), radii.end());
            int counts[kBins] = {}, distinct = 0;
            for (size_t lo = 0, hi = 0; lo < radii.size(); ++lo) {
                while (hi < radii.size() && radii[hi].first <= radii[lo].first + 0.024) distinct += counts[radii[hi++].second]++ == 0 ? 1 : 0;
                if (distinct > bestScore || (distinct == bestScore && std::fabs(s) < std::fabs(bestSlide))) {
                    bestScore = distinct;
                    bestSlide = s;
                    bestRadius = radii[lo].first + 0.012;
                }
                distinct -= --counts[radii[lo].second] == 0 ? 1 : 0;
            }
        };
        // Every 2 cm (a slide 1 cm off the circle still keeps most tips within the window), then every 5 mm around the best.
        for (int step = -25; step <= 25; ++step) score(0.02 * step);
        const double coarse = bestSlide;
        for (int step = -3; step <= 3; ++step)
            if (step != 0) score(coarse + 0.005 * step);
        if (bestScore >= 5) {
            g.p += n0 * bestSlide;
            g.d -= bestSlide;
            radius = bestRadius;
        }
    }
    g.r = radius;

    // Gauss-Newton on lines and tips, trimmed twice. A tip shorter than the circle was cut (the picture, the glass), a
    // longer one is another blade lined up with this one (near park). Lines far off their family go, but the outer
    // fifth of the blade angles carries the weak direction: at most a tenth of those.
    std::vector<double> lineRes(n), tipRes(n);
    auto residuals = [&]() {
        for (size_t i = 0; i < n; ++i) {
            lineRes[i] = Dot(obs[i].n, g.p) + g.d - obs[i].c;
            tipRes[i] = Length(obs[i].tip - g.p) - g.r;
        }
    };
    auto selectTips = [&]() {
        size_t count = 0;
        for (size_t i = 0; i < n; ++i) {
            keepTip[i] = keepLine[i] && obs[i].tipUsable && tipRes[i] > -0.02 && tipRes[i] < 0.03;
            count += keepTip[i] ? 1 : 0;
        }
        if (count < 5) std::fill(keepTip.begin(), keepTip.end(), char{0});
    };
    std::vector<double> angles(n);
    for (size_t i = 0; i < n; ++i) angles[i] = obs[i].angle;
    const double outerLo = Quantile(angles, 0.1), outerHi = Quantile(angles, 0.9);
    for (int pass = 0; pass < 3; ++pass) {
        residuals();
        selectTips();
        GaussNewton(obs, keepLine, keepTip, t, g, 3);
        residuals();
        std::vector<double> absRes(n);
        for (size_t i = 0; i < n; ++i) absRes[i] = std::fabs(lineRes[i]);
        const double cut = std::max(3.0 * std::max(0.002, 1.4826 * Quantile(absRes, 0.5)), 0.008);
        std::vector<size_t> outer;
        for (size_t i = 0; i < n; ++i) {
            keepLine[i] = single[i] && absRes[i] <= cut;
            if (single[i] && (angles[i] < outerLo || angles[i] > outerHi)) outer.push_back(i);
        }
        const size_t allowed = outer.size() / 10;
        size_t dropped = 0;
        for (size_t i : outer) dropped += keepLine[i] ? 0 : 1;
        if (dropped > allowed) {
            std::sort(outer.begin(), outer.end(), [&](size_t l, size_t r) { return absRes[l] < absRes[r]; });
            for (size_t k = 0; k + allowed < outer.size(); ++k) keepLine[outer[k]] = absRes[outer[k]] < 0.03; // never a gross outlier
        }
    }
    residuals();
    selectTips();
    GaussNewton(obs, keepLine, keepTip, t, g, 3);
    residuals();
    selectTips();
    const double sigmaS = WeakSigma(obs, keepLine, keepTip, g);
    if (sigmaS > kWeakLimit) {
        // The data leaves the slide open (lines over a narrow stroke, tips seen over a few degrees only: a few millimetres
        // of bend there move it by centimetres): it stays where the reference has it - the locked arm, a tandem partner
        // (its offset and pivot height), or the typical layout.
        Terms hold = t;
        hold.refSigma = 0.001;
        if (!a.locked && partner) {
            const double s = ((g.d - partnerGeo.d) + n0.y * (partnerGeo.p.y - g.p.y)) / (1.0 + n0.y * n0.y);
            hold.pRef = g.p + n0 * s;
            hold.dRef = g.d - s;
            a.weakByPartner = true;
        }
        GaussNewton(obs, keepLine, keepTip, hold, g, 3);
        residuals();
        a.weakFixed = true;
    }

    // What the fit is worth.
    int lines = 0, tipCount = 0;
    double sum2 = 0.0, lo = 1e9, hi = -1e9;
    std::vector<double> kept;
    for (size_t i = 0; i < n; ++i) {
        tipCount += keepTip[i] ? 1 : 0;
        if (!keepLine[i]) continue;
        ++lines;
        sum2 += lineRes[i] * lineRes[i];
        kept.push_back(std::fabs(lineRes[i]));
        lo = std::min(lo, obs[i].angle);
        hi = std::max(hi, obs[i].angle);
    }
    if (lines < 8 || Quantile(kept, 0.5) > 0.02) return; // the lines do not share a pivot: not one rigid arm (yet)
    a.tipFit = tipCount >= 5;
    a.cand = {g.p, g.d, a.tipFit ? g.r : 0.0};
    const auto [inner, length] = ReachAbout(a, a.cand, a.tipFit);
    a.cand.tip = length;
    a.candLo = Quantile(angles, 0.02);
    a.candHi = Quantile(angles, 0.98);
    a.q.bands = lines;
    a.q.whole = tipCount;
    a.q.spreadDeg = (hi - lo) / kDeg;
    a.q.rmsMm = std::sqrt(sum2 / lines) * 1000.0;
    a.q.sigmaSMm = sigmaS * 1000.0;
    // No wiper of a truck: the blade's line far from the pivot, a pivot well off the glass's lower edge, no blade's length
    // between its ends.
    if (std::fabs(g.d) > kMaxOffset || g.p.y < kPivotYMin || g.p.y > kPivotYMax || length - inner < kMinBladeSpan || hi - lo < 10.0 * kDeg) return;
    WiperArm arm = a.prior;
    arm.pivot = g.p;
    arm.offset = g.d;
    arm.inner = inner;
    arm.length = length;
    // The stroke in blade angles (the direction of the blade), from the end nearest the park angle.
    const bool parkLow = a.locked ? a.parkLow
                                  : std::fabs(Wrap(a.candLo - a.prior.parkAngle)) <= std::fabs(Wrap(a.candHi - a.prior.parkAngle));
    arm.parkAngle = Wrap(parkLow ? a.candLo : a.candHi);
    arm.sweepAngle = parkLow ? a.candHi - a.candLo : a.candLo - a.candHi;
    a.fit = arm;
    a.fitted = a.everFitted = true;
}

// The blade's reach about a pivot: its tip circle (or, never seen to the tip, the outermost part seen) and the innermost
// part seen of the bands whose inner end is on the glass (the median over bands seen whole).
std::pair<double, double> WiperCalibrator::ReachAbout(const ArmFit& a, const Fit& f, bool tipFit) const {
    std::vector<double> nearWhole, nearAll, farAll;
    for (const auto& b : a.bands) {
        const Vec2 nrm = Normal(b.dir);
        if (std::fabs(Dot(nrm, f.pivot) + f.offset - Dot(nrm, (b.nearEnd + b.farEnd) * 0.5)) > 0.02) continue;
        const double rn = Length(b.nearEnd - f.pivot), rf = Length(b.farEnd - f.pivot);
        farAll.push_back(rf);
        if (!b.nearInGlass) continue;
        nearAll.push_back(rn);
        if (tipFit && b.farInGlass && std::fabs(rf - f.tip) < 0.02) nearWhole.push_back(rn);
    }
    const double length = tipFit ? f.tip : Quantile(farAll, 0.9);
    double inner = nearWhole.size() >= 5 ? Quantile(nearWhole, 0.5) : Quantile(nearAll, 0.1);
    if (nearAll.empty()) inner = length - kMinBladeSpan; // never seen inside the glass: no measure of it
    return {std::max(inner, std::fabs(f.offset) + 0.01), length};
}

// ------------------------------------------------------------------------------------------------ lock, hysteresis

std::pair<double, double> WiperCalibrator::Score(const ArmFit& a, const Fit& f, Vec2 n0) const {
    double cost = 0.0, sum2 = 0.0;
    for (const auto& b : a.bands) {
        const Vec2 nrm = Normal(b.dir);
        const double r = Dot(nrm, f.pivot) + f.offset - Dot(nrm, (b.nearEnd + b.farEnd) * 0.5);
        cost += std::min(r * r / (kLineSigma * kLineSigma), 9.0);
        sum2 += std::min(r * r, 0.03 * 0.03);
        if (b.farInGlass) {
            const double e = Length(b.farEnd - f.pivot) - f.tip;
            cost += std::min(e * e / (kTipSigma * kTipSigma), 9.0);
        }
    }
    const double slide = (Dot(n0, f.pivot - a.good.pivot) - (f.offset - a.good.offset)) / (2.0 * kLockedSigma);
    cost += slide * slide;
    return {cost, a.bands.empty() ? 0.0 : std::sqrt(sum2 / static_cast<double>(a.bands.size()))};
}

void WiperCalibrator::Lock(ArmFit& a) {
    a.locked = true;
    a.id = nextId_++;
    a.good = a.cand;
    a.goodTipFit = a.tipFit;
    a.lastGoodQ = a.q;
    a.lastGood = a.fit;
    a.lockX = a.cand.pivot.x;
    a.centre = 0.5 * (a.candLo + a.candHi);
    a.lo = a.candLo;
    a.hi = a.candHi;
    a.parkLow = a.fit.sweepAngle >= 0.0;
    a.stableRefits = a.changes = a.fullFrames = 0;
    a.history.clear();
    // Its bands outward from its pivot from now on.
    for (auto& b : a.bands)
        if (Dot(b.dir, (b.nearEnd + b.farEnd) * 0.5 - a.good.pivot) < 0.0) {
            b.dir = -b.dir;
            std::swap(b.nearEnd, b.farEnd);
            std::swap(b.nearInGlass, b.farInGlass);
        }
    LogInfo("Wiper calibration: arm {} locked, pivot ({:+.3f}, {:+.3f}) m, offset {:+.3f} m, blade {:.2f}..{:.2f} m, {} bands, {} tips, "
            "sigma {:.1f} mm{}",
            a.id, a.good.pivot.x, a.good.pivot.y, a.good.offset, a.lastGood.inner, a.lastGood.length, a.q.bands, a.q.whole, a.q.sigmaSMm,
            a.weakByPartner ? " (slide from its tandem partner)" : "");
}

void WiperCalibrator::Update(ArmFit& a, bool fullView) {
    if (!a.locked) {
        // Locked once seen over a wide enough range of angles, plausible, its lines tight (one rigid arm, not bands of two),
        // and its slide measured - or, never measured, settled by many bands (from the reference or a tandem partner).
        // What it locks with stays: its reach only grows from there.
        if (a.fitted && a.q.bands >= 12 && a.q.spreadDeg >= 25.0 && a.q.rmsMm <= 10.0 && (!a.weakFixed || a.q.bands >= 60)) Lock(a);
        return;
    }
    if (a.converged) return; // frozen: it keeps its bands for the statistics but proposes no change
    if (a.fitted) {
        // A refit that left the slide to the reference (this arm) adds nothing along it, and the bands that left it open
        // (a narrow stroke, nearly parallel) leave the pivot weak along the blade too: the arm holds its last good fit
        // and only its reach and stroke grow. Only a well-measured refit moves it.
        const double moved = Length(a.cand.pivot - a.good.pivot), offset = std::fabs(a.cand.offset - a.good.offset);
        if (a.weakFixed) {
            a.stableRefits = 0;
        } else if (moved < 0.01 && offset < 0.01) {
            // A small change: blended in.
            a.good.pivot = Lerp(a.good.pivot, a.cand.pivot, 0.3);
            a.good.offset = Lerp(a.good.offset, a.cand.offset, 0.3);
            a.good.tip = a.tipFit == a.goodTipFit ? Lerp(a.good.tip, a.cand.tip, 0.3) : std::max(a.good.tip, a.cand.tip);
            a.goodTipFit |= a.tipFit;
            a.lastGoodQ = a.q;
            a.stableRefits = 0;
        } else {
            // A clear change: only when clearly better on the same bands, five refits in a row.
            const auto [candCost, candRms] = Score(a, a.cand, a.n0);
            const auto [goodCost, goodRms] = Score(a, a.good, a.n0);
            if (candCost <= 0.85 * goodCost && candRms < goodRms - 0.001) {
                if (++a.stableRefits >= 5) {
                    LogInfo("Wiper calibration: arm {} moved from pivot ({:+.3f}, {:+.3f}) offset {:+.3f} to ({:+.3f}, {:+.3f}) offset {:+.3f} "
                            "(cost {:.0f} -> {:.0f}, rms {:.1f} -> {:.1f} mm)",
                            a.id, a.good.pivot.x, a.good.pivot.y, a.good.offset, a.cand.pivot.x, a.cand.pivot.y, a.cand.offset, goodCost, candCost,
                            goodRms * 1000.0, candRms * 1000.0);
                    a.good = a.cand;
                    a.goodTipFit = a.tipFit;
                    a.lastGoodQ = a.q;
                    a.stableRefits = 0;
                    ++a.changes;
                }
            } else {
                a.stableRefits = 0;
            }
        }
        // The reach only grows until Reset: inner end inward, tip outward, the stroke the union of what was seen.
        const auto [inner, length] = ReachAbout(a, a.good, a.goodTipFit);
        a.lastGood.inner = std::min(a.lastGood.inner, inner);
        a.lastGood.length = std::max(a.lastGood.length, length);
        a.lo = std::min(a.lo, a.centre + Wrap(a.candLo - a.centre));
        a.hi = std::max(a.hi, a.centre + Wrap(a.candHi - a.centre));
    } else {
        a.stableRefits = 0;
    }
    a.lastGood.pivot = a.good.pivot;
    a.lastGood.offset = a.good.offset;
    a.lastGood.inner = std::min(a.lastGood.inner, a.lastGood.length - kMinBladeSpan);
    a.lastGood.parkAngle = Wrap(a.parkLow ? a.lo : a.hi);
    a.lastGood.sweepAngle = a.parkLow ? a.hi - a.lo : a.lo - a.hi;
    if (!fullView) return;
    ++a.fullFrames;
    a.history.push_back(a.lastGood);
    if (a.history.size() > 10) a.history.pop_front();
    if (a.fullFrames < 150 || a.history.size() < 10) return;
    // Converged: the last ten refits within 1 cm and 2 degrees.
    double span[7] = {};
    for (const auto& h : a.history)
        for (const auto& k : a.history) {
            const double end = h.parkAngle + h.sweepAngle, kEnd = k.parkAngle + k.sweepAngle;
            const double d[7] = {h.pivot.x - k.pivot.x, h.pivot.y - k.pivot.y, h.offset - k.offset, h.inner - k.inner, h.length - k.length,
                                 Wrap(h.parkAngle - k.parkAngle) / kDeg * 0.005, Wrap(end - kEnd) / kDeg * 0.005}; // 2 deg ~ 1 cm
            for (int c = 0; c < 7; ++c) span[c] = std::max(span[c], std::fabs(d[c]));
        }
    if (*std::max_element(std::begin(span), std::end(span)) <= 0.01) {
        a.converged = true;
        LogInfo("Wiper calibration: arm {} converged after {} full-view frames: pivot ({:+.3f}, {:+.3f}) m, offset {:+.3f} m, blade {:.2f}..{:.2f} m, "
                "stroke {:.0f}..{:.0f} deg",
                a.id, a.fullFrames, a.lastGood.pivot.x, a.lastGood.pivot.y, a.lastGood.offset, a.lastGood.inner, a.lastGood.length,
                a.lastGood.parkAngle / kDeg, (a.lastGood.parkAngle + a.lastGood.sweepAngle) / kDeg);
    }
}

// ------------------------------------------------------------------------------------------------ results

std::vector<const WiperCalibrator::ArmFit*> WiperCalibrator::LockedInOrder() const {
    std::vector<const ArmFit*> out;
    for (const auto& a : arms_)
        if (a.locked) out.push_back(&a);
    std::sort(out.begin(), out.end(), [](const ArmFit* l, const ArmFit* r) { return l->lockX != r->lockX ? l->lockX < r->lockX : l->id < r->id; });
    return out;
}

double WiperCalibrator::HarmonisedLength() const {
    // An arm never seen to its tip (the edge of the picture cut it off) reaches at least as far as the arms seen whole:
    // the wipers of one truck have blades of about one length, and a blade wiping less than the real one would leave
    // water where it passes.
    std::vector<double> reach;
    for (const auto& a : arms_)
        if (a.locked && a.goodTipFit) reach.push_back(a.lastGood.length);
    return reach.empty() ? 0.0 : Quantile(reach, 0.5);
}

WiperArm WiperCalibrator::Output(const ArmFit& a, double harmonisedLength) const {
    WiperArm arm = a.lastGood;
    if (!a.goodTipFit) arm.length = std::max(arm.length, harmonisedLength);
    return arm;
}

bool WiperCalibrator::Ready() const {
    // Any arm locked: the plugin wipes with those at once and adds an arm found later (the measurement goes on).
    return std::any_of(arms_.begin(), arms_.end(), [](const ArmFit& a) { return a.locked; });
}

std::vector<WiperArm> WiperCalibrator::Arms() const {
    const double h = HarmonisedLength();
    std::vector<WiperArm> out;
    for (const ArmFit* a : LockedInOrder()) out.push_back(Output(*a, h));
    return out;
}

std::vector<WiperCalibrator::Result> WiperCalibrator::Results() const {
    const double h = HarmonisedLength();
    std::vector<Result> out;
    for (const ArmFit* a : LockedInOrder()) out.push_back({a->id, Output(*a, h), a->lastGoodQ, a->fresh, a->converged, a->stored, a->changes});
    return out;
}

std::vector<WiperArm> WiperCalibrator::Provisional() const {
    const double h = HarmonisedLength();
    std::vector<WiperArm> out;
    for (const auto& a : arms_) {
        if (a.locked) {
            out.push_back(Output(a, h));
        } else if (a.everFitted) {
            WiperArm arm = a.fit;
            if (!a.tipFit) arm.length = std::max(arm.length, h);
            out.push_back(arm);
        } else if (a.seen) {
            out.push_back(a.prior);
        }
    }
    if (out.empty()) out = prior_;
    std::sort(out.begin(), out.end(), [](const WiperArm& l, const WiperArm& r) { return l.pivot.x < r.pivot.x; });
    return out;
}

bool WiperCalibrator::Converged(std::size_t arm) const {
    const auto locked = LockedInOrder();
    return arm < locked.size() && locked[arm]->converged;
}

bool WiperCalibrator::AllConverged() const {
    const auto locked = LockedInOrder();
    return !locked.empty() && std::all_of(locked.begin(), locked.end(), [](const ArmFit* a) { return a->converged; });
}

int WiperCalibrator::Lines(std::size_t arm) const {
    const auto locked = LockedInOrder();
    return arm < locked.size() ? static_cast<int>(locked[arm]->bands.size()) : 0;
}

std::string WiperCalibrator::ChangeReason() const {
    const double h = HarmonisedLength();
    for (const ArmFit* a : LockedInOrder()) {
        const auto was = std::find_if(applied_.begin(), applied_.end(), [&](const auto& e) { return e.first == a->id; });
        if (was == applied_.end()) return applied_.empty() ? "first" : "new arm";
        const WiperArm now = Output(*a, h);
        const WiperArm& w = was->second;
        if (Length(now.pivot - w.pivot) > 0.01) return "pivot";
        if (std::fabs(now.offset - w.offset) > 0.01) return "offset";
        if (std::fabs(now.inner - w.inner) > 0.01 || std::fabs(now.length - w.length) > 0.01) return "reach";
        if (std::fabs(Wrap(now.parkAngle - w.parkAngle)) > 2.0 * kDeg ||
            std::fabs(Wrap(now.parkAngle + now.sweepAngle - w.parkAngle - w.sweepAngle)) > 2.0 * kDeg)
            return "stroke";
    }
    return "";
}

bool WiperCalibrator::ChangedSinceApply() const { return !ChangeReason().empty(); }

void WiperCalibrator::MarkApplied() {
    const double h = HarmonisedLength();
    applied_.clear();
    for (const ArmFit* a : LockedInOrder()) applied_.push_back({a->id, Output(*a, h)});
}

std::string WiperCalibrator::Diagnostics() const {
    std::string s;
    for (const auto& a : arms_) {
        s += std::format("arm {}: {} bands, {} used, {} tips, angles over {:.0f} deg, rms {:.1f} mm, sigma {:.1f} mm, {}{}{}{}; ",
                         a.id >= 0 ? std::to_string(a.id) : std::string("-"), a.bands.size(), a.q.bands, a.q.whole, a.q.spreadDeg, a.q.rmsMm,
                         a.q.sigmaSMm, a.locked ? "locked" : (a.fitted ? "fitted" : "not fitted"), a.stored ? ", stored" : "",
                         a.converged ? ", converged" : "", a.locked ? std::format(", {} changes", a.changes) : std::string());
    }
    return s;
}

} // namespace rr::sim
