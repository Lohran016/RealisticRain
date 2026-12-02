#include "simulation/game_blades.h"

#include <algorithm>
#include <utility>
#include <cmath>
#include <cstdint>
#include <format>
#include <span>

namespace rr::sim {

namespace {

double Wrap(double a) { return a - 2.0 * kPi * std::floor((a + kPi) / (2.0 * kPi)); }

double Cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }

// Least-squares circle through the points (algebraic fit on centred data): centre and radius, rms of the distances off it.
bool FitCircle(const std::vector<Vec2>& p, Vec2& centre, double& radius, double& rms) {
    const std::size_t n = p.size();
    if (n < 3) return false;
    Vec2 mean;
    for (const Vec2& q : p) mean += q;
    mean = mean / static_cast<double>(n);
    // x^2 + y^2 = a x + b y + c on the centred points: normal equations of the 3 unknowns.
    double s[3][4] = {};
    for (const Vec2& q : p) {
        const double x = q.x - mean.x, y = q.y - mean.y, z = x * x + y * y;
        const double row[3] = {x, y, 1.0};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) s[i][j] += row[i] * row[j];
            s[i][3] += row[i] * z;
        }
    }
    for (int col = 0; col < 3; ++col) { // Gauss-Jordan with partial pivoting
        int best = col;
        for (int r = col + 1; r < 3; ++r)
            if (std::fabs(s[r][col]) > std::fabs(s[best][col])) best = r;
        if (std::fabs(s[best][col]) < 1e-12) return false;
        for (int k = 0; k < 4; ++k) std::swap(s[col][k], s[best][k]);
        for (int r = 0; r < 3; ++r) {
            if (r == col) continue;
            const double f = s[r][col] / s[col][col];
            for (int k = col; k < 4; ++k) s[r][k] -= f * s[col][k];
        }
    }
    const double a = s[0][3] / s[0][0], b = s[1][3] / s[1][1], c = s[2][3] / s[2][2];
    const Vec2 cc{0.5 * a, 0.5 * b};
    const double r2 = c + Dot(cc, cc);
    if (r2 <= 0.0) return false;
    centre = cc + mean;
    radius = std::sqrt(r2);
    double sum = 0.0;
    for (const Vec2& q : p) {
        const double d = Length(q - centre) - radius;
        sum += d * d;
    }
    rms = std::sqrt(sum / static_cast<double>(n));
    return true;
}

// The circle most points lie on, within `tol`: RANSAC over triples of points, from a fixed sequence (the same points give
// the same circle). Marks the points on it in `in`; the count of them (0: none found).
std::size_t InlierCircle(const std::vector<Vec2>& p, double tol, std::vector<char>& in) {
    const std::size_t n = p.size();
    in.assign(n, 0);
    if (n < 3) return 0;
    std::uint32_t state = 0x9E3779B9u;
    auto next = [&state, n]() {
        state = state * 1664525u + 1013904223u;
        return static_cast<std::size_t>((state >> 8) % n);
    };
    // Scored on at most 300 of the points (a lane keeps up to 4000, and this runs on the render thread twice a second).
    const std::size_t stride = std::max<std::size_t>(1, n / 300);
    std::size_t best = 0;
    Vec2 bestC;
    double bestR = 0.0;
    for (int it = 0; it < 300; ++it) {
        const std::size_t i = next(), j = next(), k = next();
        if (i == j || j == k || i == k) continue;
        // The centre: where the perpendicular bisectors of ij and ik meet.
        const Vec2 a = p[i], b = p[j], c = p[k];
        const double d = 2.0 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
        if (std::fabs(d) < 1e-9) continue;
        const double a2 = Dot(a, a), b2 = Dot(b, b), c2 = Dot(c, c);
        const Vec2 centre{(a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d, (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d};
        const double r = Length(a - centre);
        if (r > 3.0) continue;
        std::size_t count = 0;
        for (std::size_t q = 0; q < n; q += stride)
            if (std::fabs(Length(p[q] - centre) - r) <= tol) ++count;
        if (count > best) best = count, bestC = centre, bestR = r;
    }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < n && best > 0; ++i) {
        in[i] = std::fabs(Length(p[i] - bestC) - bestR) <= tol ? 1 : 0;
        kept += in[i];
    }
    return kept;
}

// Solves the 3x3 system s (augmented, column 3) in place: false when singular.
bool Solve3(double s[3][4], double x[3]) {
    for (int col = 0; col < 3; ++col) { // Gauss-Jordan with partial pivoting
        int best = col;
        for (int r = col + 1; r < 3; ++r)
            if (std::fabs(s[r][col]) > std::fabs(s[best][col])) best = r;
        if (std::fabs(s[best][col]) < 1e-9) return false;
        for (int k = 0; k < 4; ++k) std::swap(s[col][k], s[best][k]);
        for (int r = 0; r < 3; ++r) {
            if (r == col) continue;
            const double f = s[r][col] / s[col][col];
            for (int k = col; k < 4; ++k) s[r][k] -= f * s[col][k];
        }
    }
    for (int i = 0; i < 3; ++i) x[i] = s[i][3] / s[i][i];
    return true;
}

// The point a blade's line turns about: every sample's line (through a[i], direction u[i]) lies the same signed distance
// c from it - n.q - c = n.a with n the line's left normal, linear least squares over the samples. A blade on a plain arm
// turns about the arm's pivot, c its offset beside the arm; a blade on a linkage turns about a point of its own. Lines all
// of one direction (a blade that only slides) have no such point: false. The rms of the lines' distances off the model.
bool FitLineCentre(const std::vector<Vec2>& a, const std::vector<Vec2>& u, Vec2& q, double& c, double& rms) {
    const std::size_t n = a.size();
    if (n < 3) return false;
    Vec2 mean;
    for (const Vec2& p : a) mean += p;
    mean = mean / static_cast<double>(n);
    double s[3][4] = {};
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 nn{-u[i].y, u[i].x};
        const double row[3] = {nn.x, nn.y, -1.0};
        const double rhs = Dot(nn, a[i] - mean);
        for (int r = 0; r < 3; ++r) {
            for (int k = 0; k < 3; ++k) s[r][k] += row[r] * row[k];
            s[r][3] += row[r] * rhs;
        }
    }
    double x[3];
    if (!Solve3(s, x)) return false;
    q = Vec2{x[0], x[1]} + mean;
    c = x[2];
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 nn{-u[i].y, u[i].x};
        const double d = Dot(nn, q - a[i]) - c;
        sum += d * d;
    }
    rms = std::sqrt(sum / static_cast<double>(n));
    return std::isfinite(rms);
}

double Cross2(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }

// How far the ends of the real blades (a[i] inner, b[i] outer) lie from the modelled blade's line through their middle -
// the arm's line at the angle that puts the blade `offset` beside it through that middle: the 95th percentile (m).
double EndGap(const std::vector<Vec2>& a, const std::vector<Vec2>& b, Vec2 pivot, double offset) {
    std::vector<double> gaps;
    gaps.reserve(a.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        const Vec2 mid = (a[i] + b[i]) * 0.5;
        const Vec2 rel = mid - pivot;
        const double r = std::max(Length(rel), std::fabs(offset) + 1e-6);
        const double angle = std::atan2(rel.y, rel.x) - std::asin(std::clamp(offset / r, -1.0, 1.0));
        const Vec2 dm{std::cos(angle), std::sin(angle)};
        gaps.push_back(std::max(std::fabs(Cross2(dm, a[i] - mid)), std::fabs(Cross2(dm, b[i] - mid))));
    }
    if (gaps.empty()) return 1e9;
    std::sort(gaps.begin(), gaps.end());
    return gaps[std::min(gaps.size() - 1, static_cast<std::size_t>(0.95 * static_cast<double>(gaps.size())))];
}

} // namespace

PaneToGlass MapPaneToGlass(const Vec3& paneOrigin, const Vec3& paneX, const Vec3& paneY, const GlassPlane& glass) {
    PaneToGlass t;
    t.m[0] = Dot(glass.basis.u, paneX);
    t.m[1] = Dot(glass.basis.u, paneY);
    t.m[2] = Dot(glass.basis.v, paneX);
    t.m[3] = Dot(glass.basis.v, paneY);
    t.b = {Dot(glass.basis.u, paneOrigin - glass.origin), Dot(glass.basis.v, paneOrigin - glass.origin)};
    return t;
}

int WindshieldHalfSide(Vec2 half, const Vec3& origin, const Vec3& normal, const Vec3& eye) {
    if (half.x < 0.25 || half.x >= 0.9 || half.y < 0.2 || half.y > 1.5) return -1; // (0.9 and over: a windshield in one piece)
    if (std::fabs(normal.z) < 0.75) return -1;                                      // a door window faces across the cab, a roof pane up
    if (origin.z > eye.z - 0.3) return -1;                                          // beside or behind the driver
    const double off = std::fabs(origin.x);
    if (off < 0.4 * half.x || off > 1.8 * half.x) return -1;
    return origin.x < 0.0 ? 0 : 1;
}

bool NarrowWindshield(Vec2 half, const Vec3& origin, const Vec3& normal, const Vec3& eye) {
    if (half.x < 0.5 || half.x >= 0.9 || half.y < 0.2 || half.y > 1.5) return false;
    if (std::fabs(normal.x) > 0.45 || std::fabs(normal.z) < 0.3) return false; // (the Mustang's leans far back: its normal is mostly up)
    if (origin.z > eye.z - 0.3) return false;
    return std::fabs(origin.x) < 0.4 * half.x;
}

double PaneTurnDeg(const Vec3& ax, const Vec3& ay, const Vec3& kx, const Vec3& ky) {
    auto angle = [](const Vec3& a, const Vec3& b) {
        const double la = Length(a), lb = Length(b);
        if (la < 1e-9 || lb < 1e-9) return 180.0;
        return std::acos(std::clamp(Dot(a, b) / (la * lb), -1.0, 1.0)) * 180.0 / kPi;
    };
    return std::max(angle(ax, kx), angle(ay, ky));
}

double AcrossYawDeg(const Vec3& ax) {
    return std::atan2(std::fabs(ax.z), std::max(std::fabs(ax.x), 1e-9)) * 180.0 / kPi;
}

bool RearWindowPane(Vec2 half, const Vec3& origin, const Vec3& normal, const Vec3& eye) {
    if (half.x < 0.3 || half.x >= 0.9 || half.y < 0.1 || half.y > 1.0) return false;
    if (std::fabs(normal.x) > 0.45 || std::fabs(normal.z) < 0.3) return false;
    if (origin.z < eye.z + 0.4) return false; // ahead of the driver or beside them
    return std::fabs(origin.x) < 0.4 * half.x;
}

GameBlade BladeInPane(const GameBlade& blade, const PaneToGlass& from, const PaneToGlass& to) {
    const double det = to.m[0] * to.m[3] - to.m[1] * to.m[2];
    if (std::fabs(det) < 1e-9) return blade;
    auto back = [&](Vec2 g) {
        const Vec2 d = g - to.b;
        return Vec2{(to.m[3] * d.x - to.m[1] * d.y) / det, (to.m[0] * d.y - to.m[2] * d.x) / det};
    };
    const Vec2 a = back(from.Apply(blade.start)), b = back(from.Apply(blade.start + blade.dir));
    return {a, b - a};
}

double ArmAngleThrough(Vec2 middle, Vec2 pivot, double offset) {
    const Vec2 rel = middle - pivot;
    const double r = std::max(Length(rel), std::fabs(offset) + 1e-6);
    return Wrap(std::atan2(rel.y, rel.x) - std::asin(std::clamp(offset / r, -1.0, 1.0)));
}

bool SeenOnNeighbourBlade(const WiperArm& a, double seen, const WiperArm& b, double bAngle, double tolerance) {
    if (a.Pantograph() || b.Pantograph() || !std::isfinite(seen) || !std::isfinite(bAngle)) return false;
    if (!(b.length > b.inner) || !(a.length > a.inner)) return false;
    constexpr int kPoints = 17;          // along the neighbour's blade, end to end
    constexpr double kReachMargin = 0.05; // m: the tracker's band about the arm's blade is that much longer than the blade
    constexpr double kCrossing = 0.5;     // rad: two points either side of the reading count as the blade crossing it this near only
    // The neighbour's blade: on its line beside its arm, between its ends' radii.
    const double c = std::cos(bAngle), s = std::sin(bAngle);
    const double along0 = std::sqrt(std::max(b.inner * b.inner - b.offset * b.offset, 0.0));
    const double along1 = std::sqrt(std::max(b.length * b.length - b.offset * b.offset, 0.0));
    bool hasPrev = false;
    double prev = 0.0;
    for (int i = 0; i < kPoints; ++i) {
        const double t = along0 + (along1 - along0) * i / (kPoints - 1);
        const Vec2 p{b.pivot.x + t * c - b.offset * s, b.pivot.y + t * s + b.offset * c};
        const Vec2 rel{p.x - a.pivot.x, p.y - a.pivot.y};
        const double r = Length(rel);
        if (r < a.inner - kReachMargin || r > a.length + kReachMargin || r <= std::fabs(a.offset) + 1e-3) {
            hasPrev = false; // out of this arm's reach: the blade is not followed across the gap
            continue;
        }
        const double off = Wrap(std::atan2(rel.y, rel.x) - std::asin(a.offset / r) - seen);
        if (std::fabs(off) <= tolerance) return true;
        if (hasPrev && (prev < 0.0) != (off < 0.0) && std::fabs(prev) < kCrossing && std::fabs(off) < kCrossing) return true;
        prev = off;
        hasPrev = true;
    }
    return false;
}

namespace {

// A blade's ends told from a pivot: the nearer one its inner end. False when the blade does not lie ahead of the pivot's foot on
// its line (by 2 cm: a plain arm's space holds only points farther from the pivot than the blade's offset).
bool EndsFromPivot(const BladePose& blade, Vec2 pivot, Vec2& inner, Vec2& tip, Vec2& along) {
    inner = blade.a;
    tip = blade.b;
    if (Length(inner - pivot) > Length(tip - pivot)) std::swap(inner, tip);
    const double length = Length(tip - inner);
    if (length < 0.05) return false;
    along = (tip - inner) / length;
    return Dot(inner - pivot, along) > 0.02;
}

} // namespace

bool ArmFromPoses(const BladePose& from, const BladePose& to, double minTurn, WiperArm& arm) {
    const Vec2 d0 = from.b - from.a, d1 = to.b - to.a;
    const double l0 = Length(d0), l1 = Length(d1);
    if (l0 < 0.05 || l1 < 0.05 || std::fabs(l1 - l0) > 0.002) return false;
    const double turn = Wrap(std::atan2(d1.y, d1.x) - std::atan2(d0.y, d0.x));
    if (std::fabs(turn) < minTurn || std::fabs(turn) > 0.5 * kPi) return false;
    // The pole C of the turn R: R (m0 - C) = m1 - C for the blade's middle, so (I - R) C = m1 - R m0.
    const double c = std::cos(turn), s = std::sin(turn);
    const Vec2 m0 = (from.a + from.b) * 0.5, m1 = (to.a + to.b) * 0.5;
    const Vec2 w{m1.x - (c * m0.x - s * m0.y), m1.y - (s * m0.x + c * m0.y)};
    const double det = 2.0 - 2.0 * c;
    const Vec2 pole{((1.0 - c) * w.x - s * w.y) / det, (s * w.x + (1.0 - c) * w.y) / det};
    if (Length(m1 - pole) > 3.0) return false; // (a blade that slides more than it turns: no arm round a pivot)
    Vec2 inner, tip, along;
    if (!EndsFromPivot(to, pole, inner, tip, along)) return false;
    arm = WiperArm{};
    arm.pivot = pole;
    arm.offset = Dot(inner - pole, Vec2{-along.y, along.x});
    arm.inner = Length(inner - pole);
    arm.length = Length(tip - pole);
    arm.parkAngle = ArmAngleThrough(m0, pole, arm.offset);
    arm.sweepAngle = Wrap(ArmAngleThrough(m1, pole, arm.offset) - arm.parkAngle);
    return arm.length > arm.inner + 0.05;
}

double BladeOffArm(const BladePose& blade, const WiperArm& arm, bool* laid, double* offset, double* innerRadius, double* tipRadius) {
    if (laid) *laid = false;
    if (arm.Pantograph()) return 0.0;
    Vec2 inner = blade.a, tip = blade.b;
    if (Length(inner - arm.pivot) > Length(tip - arm.pivot)) std::swap(inner, tip);
    const double length = Length(tip - inner);
    if (length < 0.05) return 0.0; // (no blade to judge)
    const Vec2 along = (tip - inner) / length;
    const double off = Dot(inner - arm.pivot, Vec2{-along.y, along.x}), rIn = Length(inner - arm.pivot), rTip = Length(tip - arm.pivot);
    // The arm's radii are the nearest and the farthest its blade's ends came to the pivot over the stroke (GameBladeFit): a
    // blade that slides along its line as it turns (a linkage - the Volvo FH16's by 12 cm) keeps within them, a rigid one on them.
    const auto outside = [&arm](double r) { return std::max({0.0, arm.inner - r, r - arm.length}); };
    // The pivot's foot on the blade's line lies within the blade (an arm round the point its line turns about may have it so):
    // the arm's space has no such line - nothing to lay on it - and the blade is judged by its line's distance and its far end.
    if (Dot(inner - arm.pivot, along) <= 0.0) return std::max(std::fabs(std::fabs(off) - std::fabs(arm.offset)), outside(rTip));
    if (laid) *laid = true;
    if (offset) *offset = off;
    if (innerRadius) *innerRadius = rIn;
    if (tipRadius) *tipRadius = rTip;
    return std::max({std::fabs(off - arm.offset), outside(rIn), outside(rTip)});
}

void GameBladeFit::Reset() {
    for (auto& l : lanes_) l.clear();
}

void GameBladeFit::Add(int lane, const GameBlade& blade) {
    if (lane < 0 || lane >= kLanes || Length(blade.dir) < 0.05) return;
    auto& l = lanes_[lane];
    if (!l.empty()) {
        const GameBlade& last = l.back();
        const double turn = std::fabs(Wrap(std::atan2(blade.dir.y, blade.dir.x) - std::atan2(last.dir.y, last.dir.x)));
        if (Length(blade.start - last.start) < 0.002 && turn < 0.3 * kPi / 180.0) return;
    }
    l.push_back(blade);
    if (l.size() > 4000) { // a long session: every other sample (the stroke stays covered)
        std::vector<GameBlade> kept;
        kept.reserve(l.size() / 2 + 1);
        for (std::size_t i = 0; i < l.size(); i += 2) kept.push_back(l[i]);
        l.swap(kept);
    }
}

int GameBladeFit::Lanes() const {
    int n = 0;
    for (int k = 0; k < kLanes; ++k)
        if (!lanes_[k].empty()) n = k + 1;
    return n;
}

std::size_t GameBladeFit::Samples(int lane) const { return lane >= 0 && lane < kLanes ? lanes_[lane].size() : 0; }

bool GameBladeFit::Fit(const PaneToGlass& map, std::vector<WiperArm>& arms, std::string* report, double minSpan, std::size_t minSamples,
                       bool lastRun) const {
    arms.clear();
    const int lanes = Lanes();
    bool ready = lanes > 0;
    std::string text;
    if (lanes == 0) text = "no blade seen yet";
    for (int k = 0; k < lanes; ++k) {
        const auto& all = lanes_[k];
        // (the last unbroken run: see kRunStep)
        std::size_t runStart = 0;
        if (lastRun) {
            runStart = all.empty() ? 0 : all.size() - 1;
            while (runStart > 0) {
                const GameBlade& p = all[runStart - 1];
                const GameBlade& q = all[runStart];
                const double turn = std::fabs(Wrap(std::atan2(q.dir.y, q.dir.x) - std::atan2(p.dir.y, p.dir.x)));
                if (Length(q.start - p.start) > kRunStep || turn > kRunTurn) break;
                --runStart;
            }
        }
        const std::span<const GameBlade> l(all.data() + runStart, all.size() - runStart);
        if (k) text += " | ";
        text += std::format("lane {}: {} samples", k, l.size());
        if (lastRun) text += " in its last run";
        if (l.size() < minSamples) {
            text += ", too few";
            ready = false;
            continue;
        }
        std::vector<Vec2> a(l.size()), b(l.size()), mid(l.size());
        for (std::size_t i = 0; i < l.size(); ++i) {
            a[i] = map.Apply(l[i].start);
            b[i] = map.Apply(l[i].start + l[i].dir);
            mid[i] = (a[i] + b[i]) * 0.5;
        }
        Vec2 pivot;
        double radius = 0.0, rms = 0.0;
        bool circle = FitCircle(mid, pivot, radius, rms);
        // Samples off the circle most of the lane's middles run on (InlierCircle, by more than 1 cm) are not this blade:
        // another truck's, read in the second after a switch while the game still drew the truck before (the FH16 2012's
        // right blade in the FH16's lane 0, 2026-11-04: the least-squares circle then ran between the two, 7.8 mm rms, and the
        // lane was refused). Left out when they are a fifth of the lane or fewer, and the circle fitted again on the rest.
        std::size_t dropped = 0;
        if (circle) {
            std::vector<char> in;
            const std::size_t kept = InlierCircle(mid, 0.01, in);
            if (kept < mid.size() && kept >= minSamples && (mid.size() - kept) * 5 <= mid.size()) {
                std::vector<Vec2> ka, kb, km;
                for (std::size_t i = 0; i < mid.size(); ++i) {
                    if (!in[i]) continue;
                    ka.push_back(a[i]);
                    kb.push_back(b[i]);
                    km.push_back(mid[i]);
                }
                dropped = mid.size() - km.size();
                a.swap(ka);
                b.swap(kb);
                mid.swap(km);
                circle = FitCircle(mid, pivot, radius, rms);
            }
        }
        if (dropped > 0) text += std::format(", {} samples off its circle left out", dropped);
        const std::size_t n = mid.size();
        // A pantograph (2026-11-12): the blade's direction holds while its middle runs on the circle (kPantoTurn) - a parallel
        // linkage, the blades of some coaches (the user: "ficando reta enquanto o corpo se move"). Taken for a plain arm, its blade
        // turned with the arm and wiped a fan of the glass instead of the band the upright blade sweeps.
        if (circle && rms <= kMaxRms && radius <= 1.5 && n >= 3) {
            const Vec2 u0 = Normalize(b[0] - a[0]);
            Vec2 sum;
            std::vector<Vec2> u(n);
            for (std::size_t i = 0; i < n; ++i) {
                u[i] = Normalize(b[i] - a[i]);
                if (Dot(u[i], u0) < 0.0) u[i] = -u[i];
                sum += u[i];
            }
            Vec2 d = Normalize(sum);
            double turn = 0.0;
            for (const Vec2& ui : u) turn = std::max(turn, std::acos(std::clamp(Dot(ui, d), -1.0, 1.0)));
            // The middles' angles about the pivot, and their stroke: the whole turn less the widest gap (as for a plain arm below).
            std::vector<std::pair<double, std::size_t>> mang(n);
            for (std::size_t i = 0; i < n; ++i) mang[i] = {std::atan2(mid[i].y - pivot.y, mid[i].x - pivot.x), i};
            std::sort(mang.begin(), mang.end());
            std::size_t after = 0;
            double gap = mang[0].first + 2.0 * kPi - mang[n - 1].first;
            for (std::size_t i = 1; i < n; ++i)
                if (mang[i].first - mang[i - 1].first > gap) {
                    gap = mang[i].first - mang[i - 1].first;
                    after = i;
                }
            const double span = 2.0 * kPi - gap, first = mang[after].first;
            if (span > 0.0 && turn <= std::min(kPantoTurn, span / 6.0)) {
                // The blade's direction taken the way that puts the stroke's middle within a quarter turn of it (the asin branch).
                double b0 = std::atan2(d.y, d.x);
                if (std::fabs(Wrap(first + 0.5 * span - b0)) > 0.5 * kPi) {
                    d = -d;
                    b0 = std::atan2(d.y, d.x);
                }
                const bool branchOk = std::fabs(Wrap(first - b0)) <= kPantoArm && std::fabs(Wrap(first + span - b0)) <= kPantoArm;
                double sIn = 1e9, sOut = -1e9;
                std::vector<double> across;
                across.reserve(2 * n);
                for (std::size_t i = 0; i < n; ++i)
                    for (const Vec2& e : {a[i], b[i]}) {
                        sIn = std::min(sIn, Dot(e - mid[i], d));
                        sOut = std::max(sOut, Dot(e - mid[i], d));
                        across.push_back(std::fabs(Cross2(e - mid[i], d)));
                    }
                std::sort(across.begin(), across.end());
                const double ends = across[std::min(across.size() - 1, static_cast<std::size_t>(0.95 * static_cast<double>(across.size())))];
                text += std::format(", its blade's direction holds within {:.1f} deg over {:.0f} deg of its middle's stroke: a pantograph, pivot ({:+.3f}, "
                                    "{:+.3f}) m, the blade's middle {:.3f} m from it ({:.1f} mm rms), the blade at {:.0f} deg, {:+.3f}..{:+.3f} m along it from "
                                    "its middle, ends {:.1f} mm off the model",
                                    turn * 180.0 / kPi, span * 180.0 / kPi, pivot.x, pivot.y, radius, rms * 1000.0, b0 * 180.0 / kPi, sIn, sOut,
                                    ends * 1000.0);
                if (!branchOk) {
                    text += std::format(" - its stroke comes within {:.0f} deg of where the blade slides along itself: not taken",
                                        90.0 - kPantoArm * 180.0 / kPi);
                } else if (ends > kMaxEnds) {
                    text += " - not taken";
                } else {
                    if (span < minSpan) {
                        ready = false;
                        continue;
                    }
                    const bool parkLo = mid[mang[after].second].y <= mid[mang[(after + n - 1) % n].second].y;
                    WiperArm arm;
                    arm.pivot = pivot;
                    arm.offset = 0.0;
                    arm.pantoRadius = radius;
                    arm.bladeDir = b0;
                    arm.pantoShift = std::max(radius, -sIn + kPantoShiftMargin);
                    arm.inner = arm.pantoShift + sIn;
                    arm.length = arm.pantoShift + sOut;
                    arm.parkAngle = Wrap(first + (parkLo ? 0.0 : span));
                    arm.sweepAngle = parkLo ? span : -span;
                    arms.push_back(arm);
                    continue;
                }
            }
        }
        // The blade's direction away from a pivot (the arm points outward), its mean offset beside the arm.
        auto offsetAbout = [&](Vec2 p, std::vector<Vec2>& in, std::vector<Vec2>& out) {
            in = a;
            out = b;
            double sum = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                Vec2 u = Normalize(out[i] - in[i]);
                if (Dot(mid[i] - p, u) < 0.0) {
                    std::swap(in[i], out[i]);
                    u = -u;
                }
                sum += Cross(u, in[i] - p);
            }
            return sum / static_cast<double>(n);
        };
        std::vector<Vec2> ca, cb;
        double offset = circle ? offsetAbout(pivot, ca, cb) : 0.0;
        const bool circleAccepted = circle && rms <= kMaxRms && radius <= 1.5;
        double ends = circleAccepted ? EndGap(ca, cb, pivot, offset) : 1e9;
        // A blade whose middle runs on no circle round a pivot, or whose ends that arm leaves past kKeepEnds (a linkage can
        // run its middle on a circle and still turn less than its arm): the point its line turns about, when that model
        // keeps the ends within kMaxEnds and, against an accepted circle, at least twice as near (no switching back and
        // forth between two models alike: the FH16's blades, ends 7 to 11 mm off either).
        bool lineModel = false;
        if (!circleAccepted || ends > kKeepEnds) {
            std::vector<Vec2> u(n);
            for (std::size_t i = 0; i < n; ++i) u[i] = Normalize(b[i] - a[i]);
            Vec2 q;
            double c = 0.0, lineRms = 0.0;
            if (FitLineCentre(a, u, q, c, lineRms) && Length(q - mid[0]) <= 3.0) {
                std::vector<Vec2> la, lb;
                const double lo = offsetAbout(q, la, lb);
                const double lineEnds = EndGap(la, lb, q, lo);
                text += std::format(", the point its line turns about ({:+.3f}, {:+.3f}) m: line {:.1f} mm rms off it, ends {:.1f} mm off that arm", q.x,
                                    q.y, lineRms * 1000.0, lineEnds * 1000.0);
                if (lineEnds <= kMaxEnds && (!circleAccepted || lineEnds < 0.5 * ends)) {
                    lineModel = true;
                    pivot = q;
                    offset = lo;
                    ends = lineEnds;
                    ca = la;
                    cb = lb;
                }
            }
        }
        if (!circle && !lineModel) {
            text += ", no circle";
            ready = false;
            continue;
        }
        a = ca;
        b = cb;
        double inner = 1e9, outer = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            inner = std::min(inner, Length(a[i] - pivot));
            outer = std::max(outer, Length(b[i] - pivot));
        }
        // The stroke: the arm angles through the blades' middles lie on an arc of the circle, and the stroke is that arc - the
        // whole turn less the widest gap between neighbouring angles. (Unwrapped from the first sample, as it was, a stroke of
        // more than half a turn whose first sample lay at one of its ends came out as nearly a whole turn: the Ford Bronco's
        // rear blade, 187 deg, fitted from blades kept in the order of their angle - session 146q, "stroke 359.5 deg".)
        std::vector<std::pair<double, std::size_t>> ang(n);
        for (std::size_t i = 0; i < n; ++i) ang[i] = {Wrap(ArmAngleThrough(mid[i], pivot, offset)), i};
        std::sort(ang.begin(), ang.end());
        std::size_t after = 0; // the sample that follows the widest gap: the stroke's low end
        double gap = ang[0].first + 2.0 * kPi - ang[n - 1].first;
        for (std::size_t i = 1; i < n; ++i)
            if (ang[i].first - ang[i - 1].first > gap) {
                gap = ang[i].first - ang[i - 1].first;
                after = i;
            }
        const double first = ang[after].first;
        const double lo = 0.0, hi = 2.0 * kPi - gap;
        const std::size_t iLo = ang[after].second, iHi = ang[(after + n - 1) % n].second;
        text += std::format(", {} ({:+.3f}, {:+.3f}) m, middle off its circle {:.1f} mm rms, blade {:+.3f} m beside the arm, {:.3f}..{:.3f} m from "
                            "the pivot, ends {:.1f} mm off the model, stroke seen {:.0f} deg",
                            lineModel ? "pivot (the point the blade turns about)" : "pivot", pivot.x, pivot.y, rms * 1000.0, offset, inner, outer,
                            ends < 1e8 ? ends * 1000.0 : -1.0, (hi - lo) * 180.0 / kPi);
        if (!lineModel && !circleAccepted) { // neither model keeps the blade: a sliding or straight-moving blade
            text += " - not a turning blade";
            ready = false;
            continue;
        }
        if (hi - lo < minSpan) {
            ready = false;
            continue;
        }
        // Parked at the end where the blade lies lower on the glass.
        const bool parkLo = mid[iLo].y <= mid[iHi].y;
        WiperArm arm;
        arm.pivot = pivot;
        arm.offset = offset;
        arm.inner = inner;
        arm.length = outer;
        arm.parkAngle = Wrap(first + (parkLo ? lo : hi));
        arm.sweepAngle = parkLo ? hi - lo : lo - hi;
        arms.push_back(arm);
    }
    if (report) *report = text;
    if (!ready) arms.clear();
    return ready;
}

void DrawnBladeOffset::Add(int arm, double stroke, double turn, double seenAhead) {
    const double x = std::fabs(turn);
    if (arm < 0 || arm >= kArms || !std::isfinite(seenAhead) || std::fabs(seenAhead) > kAccept || x < 1e-5) return;
    Arm& a = arms_[arm];
    // Robust: once the offset is known, a peak far off it (a neighbour's blade picked up, a blade half hidden) counts as if
    // it lay at the clamp - before, a clamp round 0 would pull the first estimate toward 0. The cycle's spread is judged
    // on the raw peaks.
    const double centre = Target(), reach = Known() ? kClamp : kAccept;
    a.w += x;
    a.wy += x * std::clamp(seenAhead, centre - reach, centre + reach);
    a.wyRaw += x * seenAhead;
    a.wyyRaw += x * seenAhead * seenAhead;
    // A whole wipe cycle turns the blade through its stroke twice (a stroke not known yet: a typical 100 deg).
    const double cycle = 2.0 * (std::fabs(stroke) > 0.3 ? std::fabs(stroke) : 100.0 * kPi / 180.0);
    if (a.w < cycle) return;
    const double mean = a.wyRaw / a.w;
    const double sd = std::sqrt(std::max(0.0, a.wyyRaw / a.w - mean * mean));
    if (sd <= kMaxSd) {
        a.means[a.next] = a.wy / a.w;
        a.next = (a.next + 1) % kCycles;
        a.count = std::min(a.count + 1, kCycles);
    }
    a.w = a.wy = a.wyRaw = a.wyyRaw = 0.0;
}

int DrawnBladeOffset::Cycles() const {
    int n = 0;
    for (const Arm& a : arms_) n += a.count;
    return n;
}

double DrawnBladeOffset::Target() const {
    std::vector<double> all;
    for (const Arm& a : arms_)
        for (int k = 0; k < a.count; ++k) all.push_back(a.means[k]);
    if (static_cast<int>(all.size()) < kMinCycles) return 0.0;
    std::sort(all.begin(), all.end());
    const std::size_t n = all.size();
    const double median = n % 2 ? all[n / 2] : 0.5 * (all[n / 2 - 1] + all[n / 2]);
    return std::clamp(median, -kMaxOffset, kMaxOffset);
}

double DrawnBladeOffset::Step(double dt) {
    const double step = kSlew * std::max(dt, 0.0);
    applied_ += std::clamp(Target() - applied_, -step, step);
    return applied_;
}

bool DrawnBladeMap::Ring::Median(double& m) const {
    if (count <= 0) return false;
    double s[kKeep];
    for (int k = 0; k < count; ++k) s[k] = v[k];
    std::sort(s, s + count);
    m = count % 2 ? s[count / 2] : 0.5 * (s[count / 2 - 1] + s[count / 2]);
    return true;
}

void DrawnBladeMap::SetStroke(int arm, double lo, double hi) {
    if (arm < 0 || arm >= kArms || !(hi > lo + 0.1)) return;
    Arm& a = arms_[arm];
    if (std::fabs(lo - a.lo) > kStrokeMoved || std::fabs(hi - a.hi) > kStrokeMoved) a = Arm{};
    a.lo = lo;
    a.hi = hi;
}

int DrawnBladeMap::BinOf(int arm, double angle) const {
    const Arm& a = arms_[arm];
    if (!(a.hi > a.lo + 0.1)) return -1;
    // (on the stroke's branch: a stroke may run across +-pi)
    const double mid = 0.5 * (a.lo + a.hi);
    double d = angle - mid;
    d -= 2.0 * kPi * std::floor((d + kPi) / (2.0 * kPi));
    const double t = (mid + d - a.lo) / (a.hi - a.lo);
    if (t < -0.05 || t > 1.05) return -1;
    return std::clamp(static_cast<int>(t * kBins), 0, kBins - 1);
}

void DrawnBladeMap::Add(int arm, double gameAngle, double turn, double seenAhead) {
    if (arm < 0 || arm >= kArms || !std::isfinite(seenAhead) || !std::isfinite(gameAngle) || std::fabs(seenAhead) > kAccept || std::fabs(turn) < 1e-5)
        return;
    const int k = BinOf(arm, gameAngle);
    if (k < 0) return;
    const int dir = turn > 0.0 ? 0 : 1;
    const double drawnMinusGame = dir == 0 ? seenAhead : -seenAhead;
    Ring& r = arms_[arm].bins[k][dir];
    double m;
    if (r.count >= kMinSamples && r.Median(m) && std::fabs(drawnMinusGame - m) > kNear) return; // a neighbour's blade, a blade half hidden
    r.Push(drawnMinusGame);
}

bool DrawnBladeMap::Spatial(int arm, int k, double& offset) const {
    if (arm < 0 || arm >= kArms || k < 0 || k >= kBins) return false;
    const Ring& up = arms_[arm].bins[k][0];
    const Ring& down = arms_[arm].bins[k][1];
    double u, d;
    if (up.count < kMinSamples || down.count < kMinSamples || !up.Median(u) || !down.Median(d)) return false;
    offset = std::clamp(0.5 * (u + d), -kMaxSpatial, kMaxSpatial);
    return true;
}

void DrawnBladeMap::Seed(int arm, double lo, double hi, double along, const float spatial[kBins]) {
    if (arm < 0 || arm >= kArms || !(hi > lo + 0.1)) return;
    Arm& a = arms_[arm];
    a = Arm{};
    a.lo = lo;
    a.hi = hi;
    const double lag = std::clamp(along, -kMaxAlong, kMaxAlong);
    for (int k = 0; k < kBins; ++k) {
        const double s = std::clamp(static_cast<double>(spatial[k]), -kMaxSpatial, kMaxSpatial);
        for (int n = 0; n < kMinSamples; ++n) {
            a.bins[k][0].Push(s + lag);
            a.bins[k][1].Push(s - lag);
        }
    }
}

bool DrawnBladeMap::Expected(int arm, double gameAngle, double turn, double& drawnMinusGame) const {
    if (arm < 0 || arm >= kArms || std::fabs(turn) < 1e-5 || !std::isfinite(gameAngle)) return false;
    const int k = BinOf(arm, gameAngle);
    if (k < 0) return false;
    const int dir = turn > 0.0 ? 0 : 1;
    auto known = [&](int j, double& m) {
        return j >= 0 && j < kBins && arms_[arm].bins[j][dir].count >= kMinSamples && arms_[arm].bins[j][dir].Median(m);
    };
    if (known(k, drawnMinusGame)) return true;
    int nearest = kExpectReach + 1;
    for (int side : {1, -1}) {
        int j1 = 0, j2 = 0;
        double v1 = 0.0, v2 = 0.0;
        for (int j = 1; j <= kExpectReach + 1 && j2 == 0; ++j) {
            double m;
            if (!known(k + side * j, m)) continue;
            if (j1 == 0) {
                j1 = j;
                v1 = m;
            } else {
                j2 = j;
                v2 = m;
            }
        }
        if (j1 == 0 || j1 > kExpectReach || j1 >= nearest) continue;
        nearest = j1;
        drawnMinusGame = j2 != 0 ? v1 + std::clamp((v1 - v2) / (j2 - j1), -kExpectSlope, kExpectSlope) * j1 : v1;
    }
    return nearest <= kExpectReach;
}

int DrawnBladeMap::KnownBins(int arm) const {
    int n = 0;
    double o;
    for (int k = 0; k < kBins; ++k) n += Spatial(arm, k, o) ? 1 : 0;
    return n;
}

bool DrawnBladeMap::Table(int arm, float spatial[kBins], double& along, double priorLag) const {
    along = priorLag;
    for (int k = 0; k < kBins; ++k) spatial[k] = 0.0f;
    if (arm < 0 || arm >= kArms) return false;
    // Each bin's medians, each way (read at least kMinOne times).
    double u[kBins], d[kBins];
    bool hasU[kBins], hasD[kBins];
    std::vector<double> lags;
    for (int k = 0; k < kBins; ++k) {
        const Ring& up = arms_[arm].bins[k][0];
        const Ring& down = arms_[arm].bins[k][1];
        hasU[k] = up.count >= kMinOne && up.Median(u[k]);
        hasD[k] = down.count >= kMinOne && down.Median(d[k]);
        if (hasU[k] && hasD[k]) lags.push_back(0.5 * (u[k] - d[k])); // ahead along the stroke: up, drawn minus game; down, game minus drawn
    }
    if (lags.size() >= 3) {
        std::sort(lags.begin(), lags.end());
        const std::size_t n = lags.size();
        along = n % 2 ? lags[n / 2] : 0.5 * (lags[n / 2 - 1] + lags[n / 2]);
    }
    along = std::clamp(along, -kMaxAlong, kMaxAlong);
    // The offset fixed in space: both ways, their mean; one way, that way less the lag (up = offset + lag, down = offset - lag).
    double known[kBins];
    bool has[kBins];
    int count = 0, first = -1, last = -1;
    for (int k = 0; k < kBins; ++k) {
        has[k] = hasU[k] || hasD[k];
        if (!has[k]) continue;
        known[k] = hasU[k] && hasD[k] ? 0.5 * (u[k] + d[k]) : (hasU[k] ? u[k] - along : d[k] + along);
        ++count;
        if (first < 0) first = k;
        last = k;
    }
    if (count < 2) return false;
    // The line through the bins read (least squares), to carry on past them when they span enough of the stroke.
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (int k = 0; k < kBins; ++k) {
        if (!has[k]) continue;
        sx += k;
        sy += known[k];
        sxx += static_cast<double>(k) * k;
        sxy += k * known[k];
    }
    const double den = count * sxx - sx * sx;
    const bool line = last - first + 1 >= kMinLineBins && count >= 3 && std::fabs(den) > 1e-9;
    const double slope = line ? (count * sxy - sx * sy) / den : 0.0, at0 = line ? (sy - slope * sx) / count : 0.0;
    for (int k = 0; k < kBins; ++k) {
        double v;
        if (has[k]) {
            v = known[k];
        } else if (k > first && k < last) {
            // between bins read: the line between the nearest either side
            int lo = k - 1, hi = k + 1;
            while (!has[lo]) --lo;
            while (!has[hi]) ++hi;
            v = known[lo] + (known[hi] - known[lo]) * (k - lo) / static_cast<double>(hi - lo);
        } else {
            v = line ? at0 + slope * k : known[k < first ? first : last];
        }
        spatial[k] = static_cast<float>(std::clamp(v, -kMaxSpatial, kMaxSpatial));
    }
    return true;
}

} // namespace rr::sim
