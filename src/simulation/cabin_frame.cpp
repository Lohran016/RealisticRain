#include "simulation/cabin_frame.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

namespace {

Vec3 Row(const float* c, int r) { return {c[r * 4 + 0], c[r * 4 + 1], c[r * 4 + 2]}; }
double W(const float* c, int r) { return c[r * 4 + 3]; }

bool Finite(const float* c, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(c[i])) return false;
    return true;
}

Vec3 RotateBy(double w, double x, double y, double z, const Vec3& v) {
    // v' = q v q*, written out (q a unit quaternion)
    const Vec3 u{x, y, z};
    const Vec3 t = Cross(u, v) * 2.0;
    return v + t * w + Cross(u, t);
}

} // namespace

bool DecodeCabinDraw(const float* c, CabinDraw& out) {
    if (!c || !Finite(c, 32)) return false;
    const Vec3 r0 = Row(c, 0), r1 = Row(c, 1), r2 = Row(c, 2);
    // A rotation: unit rows, at right angles, right-handed.
    constexpr double kTol = 2e-3;
    if (std::fabs(Length(r0) - 1.0) > kTol || std::fabs(Length(r1) - 1.0) > kTol || std::fabs(Length(r2) - 1.0) > kTol) return false;
    if (std::fabs(Dot(r0, r1)) > kTol || std::fabs(Dot(r0, r2)) > kTol || std::fabs(Dot(r1, r2)) > kTol) return false;
    if (Dot(Cross(r0, r1), r2) < 0.99) return false;
    if (std::fabs(c[12]) > 1e-4 || std::fabs(c[13]) > 1e-4 || std::fabs(c[14]) > 1e-4 || std::fabs(c[15] - 1.0) > 1e-4) return false;
    const Vec3 t{W(c, 0), W(c, 1), W(c, 2)};
    if (Length(t) > 200.0) return false;
    // The clip rows: w is the depth along the view's forward axis (-z), x and y the view's x and y scaled by the projection,
    // each with a share of the depth row when the projection is off centre.
    const Vec3 w3 = Row(c, 7);
    if (Length(w3 + r2) > kTol || std::fabs(W(c, 7) + t.z) > kTol * (1.0 + std::fabs(t.z))) return false;
    const Vec3 x3 = Row(c, 4), y3 = Row(c, 5);
    const double bx = Dot(x3, w3), by = Dot(y3, w3);
    const Vec3 xr = x3 - w3 * bx, yr = y3 - w3 * by;
    const double ax = Length(xr), ay = Length(yr);
    if (ax < 0.05 || ax > 20.0 || ay < 0.05 || ay > 20.0) return false;
    if (Length(xr / ax - r0) > kTol || Length(yr / ay - r1) > kTol) return false;
    // (their translations follow the same rule: x_clip = ax * x_view + bx * depth)
    const double depthT = W(c, 7);
    if (std::fabs(W(c, 4) - (ax * t.x + bx * depthT)) > kTol * (1.0 + std::fabs(W(c, 4)))) return false;
    if (std::fabs(W(c, 5) - (ay * t.y + by * depthT)) > kTol * (1.0 + std::fabs(W(c, 5)))) return false;
    out.row[0] = r0;
    out.row[1] = r1;
    out.row[2] = r2;
    out.t = t;
    out.tanHalfFovX = 1.0 / ax;
    out.tanHalfFovY = 1.0 / ay;
    out.offCentreX = bx;
    out.offCentreY = by;
    return true;
}

Vec3 EyeInModel(const CabinDraw& d) {
    // view = R p + t  ->  the eye is where view = 0: p = -R^T t
    return -(d.row[0] * d.t.x + d.row[1] * d.t.y + d.row[2] * d.t.z);
}

CameraModel CameraOf(const CabinDraw& d, const Vec3& modelOrigin) {
    CameraModel cam;
    cam.eye = modelOrigin + EyeInModel(d);
    cam.right = d.row[0];
    cam.up = d.row[1];
    cam.forward = -d.row[2];
    cam.tanHalfFovX = d.tanHalfFovX;
    cam.tanHalfFovY = d.tanHalfFovY;
    return cam;
}

namespace {
// The angle between two unit vectors from their difference (the chord): exact for small angles, where the arc cosine of a dot
// product of single-precision numbers has a floor of some hundredths of a degree.
double AngleDeg(const Vec3& a, const Vec3& b) { return 2.0 * std::asin(std::min(1.0, 0.5 * Length(a - b))) * 180.0 / kPi; }
} // namespace

CameraGap GapBetween(const CameraModel& game, const CameraModel& modelled) {
    CameraGap g;
    g.mm = Length(game.eye - modelled.eye) * 1000.0;
    g.deg = std::max({AngleDeg(game.right, modelled.right), AngleDeg(game.up, modelled.up), AngleDeg(game.forward, modelled.forward)});
    return g;
}

void ModelOriginFit::Reset() {
    count_ = 0;
    restSince_ = -1.0;
}

bool ModelOriginFit::Add(const Vec3& gap, double speed, double time, const Vec3& current, Vec3& shift, double& spread) {
    if (!(std::fabs(speed) < kRestSpeed)) { // (in motion, or no number: nothing seen so far counts either)
        Reset();
        return false;
    }
    if (restSince_ < 0.0 || time < restSince_) restSince_ = time;
    if (time - restSince_ < kRestFor) return false;
    samples_[count_++] = gap;
    if (count_ < kSamples) return false;
    double med[3], widest = 0.0;
    for (int a = 0; a < 3; ++a) {
        double v[kSamples];
        for (int i = 0; i < kSamples; ++i) v[i] = a == 0 ? samples_[i].x : (a == 1 ? samples_[i].y : samples_[i].z);
        std::sort(v, v + kSamples);
        med[a] = v[kSamples / 2];
        widest = std::max(widest, v[kSamples * 9 / 10] - v[kSamples / 10]);
    }
    count_ = 0;
    const Vec3 measured{med[0], med[1], med[2]};
    const Vec3 taken = Length(measured) < kDeadZone ? Vec3{} : measured;
    if (!(widest < kMaxSpread) || !(Length(taken) < kMaxShift) || !(Length(taken - current) > kDeadZone)) return false;
    shift = taken;
    spread = widest;
    return true;
}

ViewMap GameToModelled(const CameraModel& game, const CameraModel& modelled) {
    // A cabin point P: g = Rg (P - eg), m = Rm (P - em), with the rows of R the camera's right, up and forward.
    // m = Rm Rg^T g + Rm (eg - em).
    const Vec3 mrow[3] = {modelled.right, modelled.up, modelled.forward};
    const Vec3 gax[3] = {game.right, game.up, game.forward};
    ViewMap map;
    const Vec3 d = game.eye - modelled.eye;
    for (int i = 0; i < 3; ++i) {
        map.r[i] = {Dot(mrow[i], gax[0]), Dot(mrow[i], gax[1]), Dot(mrow[i], gax[2])};
    }
    map.t = {Dot(mrow[0], d), Dot(mrow[1], d), Dot(mrow[2], d)};
    return map;
}

PaneFrame FrameInCabin(const EnginePane& p, const Vec3& modelOrigin) {
    PaneFrame f;
    f.origin = modelOrigin + p.pos;
    f.x = RotateBy(p.qw, p.qx, p.qy, p.qz, Vec3{1.0, 0.0, 0.0});
    f.y = RotateBy(p.qw, p.qx, p.qy, p.qz, Vec3{0.0, 1.0, 0.0});
    f.n = Cross(f.x, f.y);
    f.half = p.half;
    return f;
}

Vec3 PaneTravel(const EnginePane& p) {
    if (!p.openable) return {};
    const PaneFrame f = FrameInCabin(p, Vec3{});
    const Vec3 d = p.pos - p.closedPos;
    return {Dot(d, f.x), Dot(d, f.y), Dot(d, f.n)};
}

bool PlausiblePane(const EnginePane& p) {
    const double vals[] = {p.pos.x, p.pos.y, p.pos.z, p.qw, p.qx, p.qy, p.qz, p.half.x, p.half.y, p.edgeDeg};
    for (double v : vals)
        if (!std::isfinite(v)) return false;
    const double q = std::sqrt(p.qw * p.qw + p.qx * p.qx + p.qy * p.qy + p.qz * p.qz);
    if (std::fabs(q - 1.0) > 1e-3) return false;
    if (p.half.x < 0.02 || p.half.x > 8.0 || p.half.y < 0.02 || p.half.y > 4.0) return false;
    if (std::fabs(p.pos.x) > 6.0 || std::fabs(p.pos.y) > 6.0 || std::fabs(p.pos.z) > 30.0) return false;
    if (p.edgeDeg < -1.0 || p.edgeDeg > 90.0) return false;
    if (p.wiperCount < 0 || p.wiperCount > 4) return false;
    if (p.openable && (!std::isfinite(p.closedPos.x) || !std::isfinite(p.closedPos.y) || !std::isfinite(p.closedPos.z) || Length(p.pos - p.closedPos) > 2.5))
        return false;
    for (int i = 0; i < p.wiperCount; ++i) {
        const EngineWiper& w = p.wiper[i];
        const double vs[] = {w.p0.x, w.p0.y, w.p1.x, w.p1.y, w.length};
        for (double v : vs)
            if (!std::isfinite(v)) return false;
        if (w.length < 0.1 || w.length > 3.0) return false;
        if (!w.valid) continue; // (its ends are written once its bone has been read)
        // The blade's ends lie half its length either side of its bone, seen on the pane: never longer than the blade,
        // and little shorter (the blade lies nearly in the pane).
        const double seen = Length(w.p1 - w.p0);
        if (seen > w.length * 1.02 + 0.01 || seen < w.length * 0.5) return false;
        if (std::fabs(w.p0.x) > p.half.x + 1.5 || std::fabs(w.p0.y) > p.half.y + 1.5) return false;
    }
    return true;
}

PaneMismatch MismatchToDropDraw(const CabinDraw& d, const EnginePane& p, const float* c) {
    PaneMismatch out;
    if (!c || !Finite(c, 12)) return out;
    const PaneFrame f = FrameInCabin(p, Vec3{}); // in the interior model
    auto toView = [&d](const Vec3& v) { return Vec3{Dot(d.row[0], v), Dot(d.row[1], v), Dot(d.row[2], v)}; };
    const Vec3 origin = toView(f.origin) + d.t, x = toView(f.x), y = toView(f.y);
    const Vec3 gotOrigin{W(c, 0), W(c, 1), W(c, 2)}, gotX{c[0], c[4], c[8]}, gotY{c[1], c[5], c[9]};
    if (Length(gotX) < 0.5 || Length(gotY) < 0.5) return out;
    out.m = Length(origin - gotOrigin);
    out.deg = std::max(AngleDeg(x, Normalize(gotX)), AngleDeg(y, Normalize(gotY)));
    return out;
}

int WindshieldPanes(const EnginePane* panes, int count, int out[2]) {
    // Ahead of the driver (the model's origin is the default eye, -z forward) and facing the cabin (normal toward +z).
    auto ahead = [&](int i) {
        const PaneFrame f = FrameInCabin(panes[i], Vec3{});
        return panes[i].pos.z < -0.2 && f.n.z > 0.5;
    };
    int withWipers[2] = {-1, -1}, n = 0;
    for (int i = 0; i < count; ++i) {
        if (panes[i].wiperCount <= 0 || !ahead(i)) continue;
        if (n < 2) withWipers[n] = i;
        ++n;
    }
    if (n == 1) {
        out[0] = withWipers[0];
        return 1;
    }
    if (n == 2) {
        // Two halves, each with its wiper: the left one first.
        const bool swap = panes[withWipers[0]].pos.x > panes[withWipers[1]].pos.x;
        out[0] = withWipers[swap ? 1 : 0];
        out[1] = withWipers[swap ? 0 : 1];
        return 2;
    }
    // No wipers declared (or more panes with wipers than a windshield has): the largest pane ahead.
    int best = -1;
    double area = 0.0;
    for (int i = 0; i < count; ++i) {
        if (!ahead(i)) continue;
        const double a = panes[i].half.x * panes[i].half.y;
        if (a > area) area = a, best = i;
    }
    if (best < 0) return 0;
    out[0] = best;
    return 1;
}

bool SoundWiper(const EngineWiper& w, Vec2 paneHalf) {
    const double vs[] = {w.p0.x, w.p0.y, w.p1.x, w.p1.y, w.length};
    for (double v : vs)
        if (!std::isfinite(v)) return false;
    if (w.length < 0.1 || w.length > 3.0) return false;
    const double seen = Length(w.p1 - w.p0);
    if (seen > w.length * 1.02 + 0.01 || seen < w.length * 0.8) return false;
    for (const Vec2& p : {w.p0, w.p1})
        if (std::fabs(p.x) > paneHalf.x + 1.0 || std::fabs(p.y) > paneHalf.y + 1.0) return false;
    return true;
}

bool LaneOfBlade(const EngineWiper& now, const EngineWiper& before, Vec2& start, Vec2& dir, double lead) {
    const Vec2 travel = (now.p0 - before.p0) + (now.p1 - before.p1);
    const double moved = Length(travel);
    if (!(moved > 0.0)) return false; // (the game: both ends where they were - no lane)
    start = now.p0 + travel * (lead / moved);
    dir = now.p1 - now.p0;
    return true;
}

double LaneLeadOf(const EnginePane& p) { return p.dropsMovingOffset >= 0.0 ? p.dropsMovingOffset : kLaneLead; }

} // namespace rr::sim
