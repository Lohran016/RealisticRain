#include "simulation/glass_calibration.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "simulation/environment.h"

namespace rr::sim {
namespace {

double Percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    const size_t k = static_cast<size_t>(std::clamp(p, 0.0, 1.0) * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

Vec3 RayDirection(const CameraModel& c, double xNdc, double yNdc) {
    return c.right * (xNdc * c.tanHalfFovX) + c.up * (yNdc * c.tanHalfFovY) + c.forward;
}

} // namespace

CalibrationResult CalibrateWindshield(const CalibrationInput& in) {
    CalibrationResult r;
    const int w = in.width, h = in.height;
    if (!in.depth || w < 8 || h < 8) {
        r.reason = "no depth";
        return r;
    }
    const double cabin = std::max(0.5, in.cabinDepth);
    auto depthAt = [&](int x, int y) { return static_cast<double>(in.depth[static_cast<size_t>(y) * w + x]); };
    auto ndcX = [&](int x) { return (x + 0.5) / w * 2.0 - 1.0; };
    auto ndcY = [&](int y) { return 1.0 - (y + 0.5) / h * 2.0; };
    std::vector<unsigned char> outside(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) outside[static_cast<size_t>(y) * w + x] = depthAt(x, y) > cabin ? 1 : 0;

    // Seed: the cell looking 10 m straight ahead of the default eye, or the nearest outside cell around it.
    int seedX = -1, seedY = -1;
    auto seedNear = [&](int cx, int cy, int maxRadius) {
        for (int rad = 0; rad <= maxRadius && seedX < 0; ++rad) {
            for (int dy = -rad; dy <= rad && seedX < 0; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    const int x = cx + dx, y = cy + dy;
                    if (x < 0 || y < 0 || x >= w || y >= h || !outside[static_cast<size_t>(y) * w + x]) continue;
                    seedX = x;
                    seedY = y;
                    break;
                }
            }
        }
    };
    // Where a cabin-space point falls in the picture (NDC), false behind the camera.
    auto inPicture = [&](const Vec3& point, double& sx, double& sy) {
        const Vec3 q = point - in.camera.eye;
        const double fz = Dot(q, in.camera.forward);
        if (fz <= 0.1) return false;
        sx = Dot(q, in.camera.right) / (fz * in.camera.tanHalfFovX);
        sy = Dot(q, in.camera.up) / (fz * in.camera.tanHalfFovY);
        return true;
    };
    auto cellX = [&](double sx) { return std::clamp(static_cast<int>((sx + 1.0) * 0.5 * w), 0, w - 1); };
    auto cellY = [&](double sy) { return std::clamp(static_cast<int>((1.0 - sy) * 0.5 * h), 0, h - 1); };
    double sx = 0.0, sy = 0.0;
    const bool facing = inPicture(in.defaultEye + Vec3{0.0, 0.0, -10.0}, sx, sy);
    // The way ahead off the picture (the head turned to a side): the nearest opening to it is a side window's, and taken
    // for the windshield's it widened the Volvo FH 2021's from 2.17 to 2.54 m over the right door window (the user's
    // reports, 2026-11-04).
    // Nor with the way ahead toward the picture's sides: the opening's side then touches the edge and its edge is averaged
    // in from a part view (the Volvo FH 2021's grew to 2.45 m in a session with the head turned 20-40 deg, 2026-11-04).
    const bool ahead = facing && std::fabs(sx) <= 0.5 && std::fabs(sy) <= 0.6;
    if (ahead) seedNear(cellX(sx), cellY(sy), std::max(w, h) / 6);
    // Otherwise a point of the windshield already known, the one nearest the picture's middle whose cell is outside (the
    // glass there, not something in front of it): the opening around it is the windshield's even with the head turned. Its
    // curved end toward the pillar is then seen - the Volvo FH 2021's right end, never seen looking ahead, stayed dry
    // between the water and the pillar (the user's report, 2026-11-04, 21:32).
    if (seedX < 0 && !ahead) {
        std::vector<std::pair<double, Vec3>> known;
        for (const Vec3& s : in.seeds) {
            double kx = 0.0, ky = 0.0;
            if (inPicture(s, kx, ky) && std::fabs(kx) <= 0.85 && std::fabs(ky) <= 0.85) known.push_back({std::fabs(kx) + std::fabs(ky), s});
        }
        std::sort(known.begin(), known.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& k : known) {
            double kx = 0.0, ky = 0.0;
            inPicture(k.second, kx, ky);
            seedNear(cellX(kx), cellY(ky), 1);
            if (seedX >= 0) break;
        }
    }
    if (seedX < 0) {
        r.reason = !facing ? "camera not facing forward" : (ahead ? "no opening ahead" : "windshield not ahead in view");
        return r;
    }

    // Flood fill of the opening (4-connected).
    std::vector<unsigned char> region(static_cast<size_t>(w) * h, 0);
    std::vector<int> stack{seedY * w + seedX};
    region[static_cast<size_t>(seedY) * w + seedX] = 1;
    bool touchLeft = false, touchRight = false, touchTop = false, touchBottom = false;
    while (!stack.empty()) {
        const int idx = stack.back();
        stack.pop_back();
        ++r.openingCells;
        const int x = idx % w, y = idx / w;
        touchLeft |= x == 0;
        touchRight |= x == w - 1;
        touchTop |= y == 0;
        touchBottom |= y == h - 1;
        const int nx[4] = {x - 1, x + 1, x, x};
        const int ny[4] = {y, y, y - 1, y + 1};
        for (int k = 0; k < 4; ++k) {
            if (nx[k] < 0 || ny[k] < 0 || nx[k] >= w || ny[k] >= h) continue;
            const size_t n = static_cast<size_t>(ny[k]) * w + nx[k];
            if (!outside[n] || region[n]) continue;
            region[n] = 1;
            stack.push_back(static_cast<int>(n));
        }
    }
    if (r.openingCells < w * h / 50) {
        r.reason = "opening too small";
        return r;
    }

    // Frame: cabin cells next to the opening, as 3D points.
    std::vector<Vec3> frame;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * w + x;
            if (outside[i]) continue;
            const bool nextToOpening = (x > 0 && region[i - 1]) || (x + 1 < w && region[i + 1]) || (y > 0 && region[i - w]) || (y + 1 < h && region[i + w]);
            if (!nextToOpening) continue;
            const double z = depthAt(x, y);
            if (z < 0.1) continue; // invalid / near-plane samples
            frame.push_back(in.camera.eye + RayDirection(in.camera, ndcX(x), ndcY(y)) * z);
        }
    }
    r.frameCells = static_cast<int>(frame.size());
    if (frame.size() < 40) {
        r.reason = "frame not visible";
        return r;
    }

    // Rake: the angle that makes the frame most coplanar; distance (at eye height) from the upper quartile, since the
    // glass sits just outside the frame's inner edge.
    std::vector<double> dist(frame.size());
    double bestRake = 12.0, bestSpread = 1e9;
    for (double rake = 0.0; rake <= 40.0; rake += 0.5) {
        const GlassBasis b = MakeWindshieldBasis(rake);
        const double c = b.v.y; // cos(rake)
        for (size_t i = 0; i < frame.size(); ++i) dist[i] = Dot(frame[i] - in.defaultEye, b.n) / c;
        const double median = Percentile(dist, 0.5);
        std::vector<double> dev(dist.size());
        for (size_t i = 0; i < dist.size(); ++i) dev[i] = std::fabs(dist[i] - median);
        const double spread = Percentile(dev, 0.5);
        if (spread < bestSpread - 1e-6) {
            bestSpread = spread;
            bestRake = rake;
        }
    }
    double rakeDeg = bestRake;
    GlassBasis basis = MakeWindshieldBasis(rakeDeg);
    for (size_t i = 0; i < frame.size(); ++i) dist[i] = Dot(frame[i] - in.defaultEye, basis.n) / basis.v.y;
    double distance = Percentile(dist, 0.75) + 0.02;
    r.spread = bestSpread;
    // A frame nearer than any real windshield means the cabin depth is not metric (compressed depth range): keep the
    // assumed plane and measure only the extents.
    r.measuredPlane = Percentile(dist, 0.5) >= 0.4;
    if (!r.measuredPlane) {
        rakeDeg = in.assumedRakeDeg;
        distance = in.assumedDistance;
        basis = MakeWindshieldBasis(rakeDeg);
    }
    const double cosRake = basis.v.y;
    r.rakeDeg = rakeDeg;
    r.distance = distance;

    // Extents: where the opening's view rays cross the fitted plane.
    const double planeOffset = distance * cosRake - Dot(in.camera.eye - in.defaultEye, basis.n);
    std::vector<double> xs, ys;
    xs.reserve(static_cast<size_t>(r.openingCells));
    ys.reserve(static_cast<size_t>(r.openingCells));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (!region[static_cast<size_t>(y) * w + x]) continue;
            const Vec3 dir = RayDirection(in.camera, ndcX(x), ndcY(y));
            const double denom = Dot(dir, basis.n);
            if (denom <= 1e-6) continue;
            const double t = planeOffset / denom;
            if (t <= 0.0) continue;
            const Vec3 p = in.camera.eye + dir * t;
            xs.push_back(p.x - in.defaultEye.x);
            ys.push_back(p.y - in.defaultEye.y);
        }
    }
    if (xs.size() < 16) {
        r.reason = "opening not on the plane";
        return r;
    }
    const double left = Percentile(xs, 0.005), right = Percentile(xs, 0.995);
    const double bottom = Percentile(ys, 0.005), top = Percentile(ys, 0.995);
    r.centreX = 0.5 * (left + right);
    r.width = right - left;
    r.bottomRelEye = bottom;
    r.height = (top - bottom) / cosRake;
    r.seenLeft = !touchLeft;
    r.seenRight = !touchRight;
    r.seenTop = !touchTop;
    r.seenBottom = !touchBottom;

    if (distance < 0.4 || distance > 2.5) r.reason = "implausible distance";
    else if (r.width < 0.6 || r.width > 3.6 || r.height < 0.3 || r.height > 2.2) r.reason = "implausible size";
    else if (r.measuredPlane && bestSpread > 0.2) r.reason = "frame not planar";
    else r.valid = true;
    return r;
}

namespace {

// Eigenvector of the smallest eigenvalue of a symmetric 3x3 matrix (cyclic Jacobi rotations; `a` is destroyed): the
// normal of the least-squares plane through the points whose scatter matrix it is.
Vec3 SmallestEigenvector(double a[3][3]) {
    double v[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int sweep = 0; sweep < 24; ++sweep) {
        if (a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2] < 1e-24) break;
        for (int p = 0; p < 2; ++p) {
            for (int q = p + 1; q < 3; ++q) {
                if (std::fabs(a[p][q]) < 1e-20) continue;
                const double theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
                const double t = (theta >= 0.0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
                const double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
                for (int k = 0; k < 3; ++k) { // A J
                    const double akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - s * akq;
                    a[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 3; ++k) { // J^T (A J)
                    const double apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - s * aqk;
                    a[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 3; ++k) { // V J
                    const double vkp = v[k][p], vkq = v[k][q];
                    v[k][p] = c * vkp - s * vkq;
                    v[k][q] = s * vkp + c * vkq;
                }
            }
        }
    }
    int m = 0;
    for (int i = 1; i < 3; ++i)
        if (a[i][i] < a[m][m]) m = i;
    return {v[0][m], v[1][m], v[2][m]};
}

// Cabin-space point of grid cell i (false when the cell holds no usable glass).
bool GlassPoint(const GlassFitInput& in, int i, Vec3& p, Vec3* ray = nullptr) {
    const double z = in.depth[i];
    if (in.coverage[i] < 0.5f || !(z > 0.05) || z > in.maxDistance) return false;
    const int x = i % in.width, y = i / in.width;
    const double nx = in.ndcX ? in.ndcX[i] : (x + 0.5) / in.width * 2.0 - 1.0;
    const double ny = in.ndcY ? in.ndcY[i] : 1.0 - (y + 0.5) / in.height * 2.0;
    const Vec3 dir = RayDirection(in.camera, nx, ny);
    p = in.camera.eye + dir * z;
    if (ray) *ray = dir;
    return true;
}

// The cabin's panes in view, by slot (PaneSlot): the windshield (the largest forward-facing pane), roof glass (the largest
// upward-facing one) and on each side the door window and a lower window by the feet. The door window reaches up near
// the eye - even lowered, its glass ends above the door's sill - while a lower window lies wholly below the door window's
// glass (deep below the eye when that is out of view). Size on screen cannot tell them apart: looking down, the lower
// window fills more of the view. A lower window in the same plane as the door window is part of that pane.
struct MainPanes {
    const GlassPane* pane[kCalibSlots] = {};
    // Per side (0 left, 1 right): where along the cab (z, backward) the door window's glass ends and a sleeper window's begins
    // when both lie on one pane (the middle of the stretch without glass between them); 1e9: that pane is the door's alone.
    double splitZ[2] = {1e9, 1e9};
};
constexpr double kDoorReach = 0.6; // m: a side pane whose top lies farther below the eye is no door window
double PaneHeight(const GlassPane& p, double q) { // q-quantile of the cabin height of the pane's points
    std::vector<double> ys;
    ys.reserve(p.points.size());
    for (const auto& x : p.points) ys.push_back(x.y);
    return Percentile(std::move(ys), q);
}
// How far back along the cab a pane's glass begins (its foremost tenth; cabin space: -z forward).
double PaneFront(const GlassPane& p) {
    std::vector<double> zs;
    zs.reserve(p.points.size());
    for (const auto& x : p.points) zs.push_back(x.z);
    return Percentile(std::move(zs), 0.1);
}
// How far from the cab's centre line a pane's glass lies (the mean x of its points).
double PaneAcross(const GlassPane& p) {
    double x = 0.0;
    for (const auto& q : p.points) x += q.x;
    return p.points.empty() ? 0.0 : x / static_cast<double>(p.points.size());
}
MainPanes SelectMainPanes(const std::vector<GlassPane>& panes, const Vec3& eye) {
    MainPanes m;
    // (the cabin's own glass - with the cabin behind it, kCabinGlassShare - is no window; the windshield always is one)
    auto window = [](const GlassPane& p) { return !CabinOwnGlass(p); };
    for (const auto& p : panes) { // largest first
        if (!window(p)) continue;
        const int k = p.kind == GlassPane::Kind::Windshield ? kWindshield
                                                           : (p.kind == GlassPane::Kind::Roof ? kRoofWindow : (p.kind == GlassPane::Kind::Rear ? kRearWindow : -1));
        if (k >= 0 && !m.pane[k]) m.pane[k] = &p;
    }
    for (const bool left : {true, false}) {
        const GlassPane::Kind kind = left ? GlassPane::Kind::LeftWindow : GlassPane::Kind::RightWindow;
        const GlassPane*& door = m.pane[left ? kLeftWindow : kRightWindow];
        const GlassPane*& lower = m.pane[left ? kLowerLeftWindow : kLowerRightWindow];
        // The door window begins beside the driver; glass of the side that begins behind the driver is a sleeper window's, on a
        // pane of its own (a sleeper wider than the cab) or - further down - the rear part of the door's pane.
        const GlassPane*& sleeper = m.pane[left ? kLeftSleeperWindow : kRightSleeperWindow];
        for (const auto& p : panes) {
            if (p.kind != kind || !window(p) || PaneHeight(p, 0.9) <= eye.y - kDoorReach) continue;
            const bool behind = PaneFront(p) >= eye.z + kBehindDriver;
            if (!behind && !door) door = &p;
            // (in the cab's side: the Volvo VNL 2025 has glass facing sideways 0.57 m from its centre line, inside the sleeper)
            if (behind && !sleeper && std::fabs(PaneAcross(p)) >= 0.6) sleeper = &p;
        }
        if (door) {
            // The door's pane may run on along the cab's side: the first stretch without glass behind the driver ends the door
            // window, whatever lies beyond. That glass is the sleeper window's when it is more than a pane of its own holds
            // (a sleeper with windows on its side's plane and a small one elsewhere: the T680's).
            std::vector<double> zs;
            zs.reserve(door->points.size());
            for (const auto& x : door->points) zs.push_back(x.z);
            std::sort(zs.begin(), zs.end());
            for (size_t i = 0; i + 1 < zs.size(); ++i) {
                // (the door's glass ends about beside the driver - 2 to 17 cm ahead of the eye on the T680, W900 and VNL - and the
                // sleeper's begins 1.3 to 1.6 m behind that)
                if (zs[i + 1] < eye.z + kBehindDriver || zs[i + 1] - zs[i] < kSleeperGap) continue;
                const size_t beyond = zs.size() - (i + 1);
                if (beyond >= 12) {
                    m.splitZ[left ? 0 : 1] = 0.5 * (zs[i] + zs[i + 1]);
                    if (!sleeper || beyond > sleeper->points.size()) sleeper = door;
                }
                break;
            }
        }
        // Below the door window: wholly below its glass, or - a lower window right under it, the DAF XF Electric's, 10 cm
        // inside the door glass's plane and touching its bottom edge (session s132) - with most of it below the door glass's
        // lowest tenth. That cab's window behind the door lies in the lower window's plane and joins its pane: the lower
        // window's own glass is told from it by height (MeasurePane). The door glass's own curved edge strip may pass this
        // test too: MeasurePane tells it by its distance from the door's plane.
        const double below = door ? PaneHeight(*door, 0.1) + 0.05 : eye.y - kDoorReach;
        for (const auto& p : panes) {
            if (lower || p.kind != kind || &p == door || &p == sleeper || !window(p)) continue;
            const bool wholly = PaneHeight(p, 0.9) < below;
            const bool underIt = door && PaneHeight(p, 0.5) < PaneHeight(*door, 0.1);
            if (wholly || underIt) lower = &p;
        }
    }
    return m;
}

// The composite's rule: game glass belongs to the main pane whose plane is nearest, within reach (gauge covers, screens
// and mirrors' glass are farther from every plane), among the panes whose plane the pixel's view ray meets near that
// glass. A pane seen edge-on cannot carry a pixel its ray only grazes: the curved glass at a pillar goes to the
// windshield, which the ray crosses right there, rather than to the side window it is nearest to.
constexpr double kPaneReach = 0.25; // m, the composite's kPaneReach
constexpr double kHitReach = 0.3;   // m, the composite's kHitReach
constexpr double kEndBand = 0.3;    // m, the composite's kBendBand: the outer part of the windshield's half-width that curves back
int NearestMainPane(const MainPanes& m, const Vec3& p, const Vec3& eye, const Vec3& dir) {
    int best = -1;
    double bestDist = kPaneReach;
    for (int k = 0; k < kCalibSlots; ++k) {
        if (!m.pane[k]) continue;
        const double d = std::fabs(Dot(m.pane[k]->normal, p) - m.pane[k]->offset);
        // Windshield glass leaves its plane by its bend at most: glass farther from it (a display cover under it) is not
        // windshield. A flat window's glass lies on its plane: a screen cover on the pillar beside it is not that window.
        // (a rear window curves like a windshield)
        if (d >= bestDist || d > (k == kWindshield || k == kRearWindow ? kWindshieldBend : kFlatPaneReach)) continue;
        const double dn = Dot(m.pane[k]->normal, dir);
        if (std::fabs(dn) < 1e-6) continue;
        const Vec3 hit = eye + dir * ((m.pane[k]->offset - Dot(m.pane[k]->normal, eye)) / dn);
        if (Length(hit - p) > kHitReach) continue;
        bestDist = d;
        best = k;
    }
    // A door window and a sleeper window on one pane: the glass behind the gap is the sleeper window's.
    for (int side = 0; side < 2; ++side) {
        const int doorSlot = side == 0 ? kLeftWindow : kRightWindow, sleeperSlot = side == 0 ? kLeftSleeperWindow : kRightSleeperWindow;
        if (best == doorSlot && p.z > m.splitZ[side]) best = m.pane[sleeperSlot] == m.pane[doorSlot] ? sleeperSlot : -1;
    }
    return best;
}

// Where the view ray of a cell meets a pane's plane: the composite maps the pixel there, so the pane's extents are taken
// from these points (identical to the glass on the plane, beyond it where the real glass curves away).
bool RayPlaneHit(const Vec3& eye, const Vec3& dir, const GlassPane& pane, Vec3& hit) {
    const double dn = Dot(pane.normal, dir);
    if (std::fabs(dn) < 1e-6) return false;
    const double t = (pane.offset - Dot(pane.normal, eye)) / dn;
    if (t <= 0.0) return false;
    hit = eye + dir * t;
    return true;
}

} // namespace

std::vector<GlassPane> FindGlassPanes(const GlassFitInput& in) {
    std::vector<GlassPane> panes;
    const int w = in.width, h = in.height;
    if (!in.depth || !in.coverage || w < 8 || h < 8) return panes;
    std::vector<Vec3> pts;
    std::vector<int> cellOf;                                  // grid cell of each point
    std::vector<int> pointAt(static_cast<size_t>(w) * h, -1); // point of each grid cell
    for (int i = 0; i < w * h; ++i) {
        Vec3 p;
        if (!GlassPoint(in, i, p)) continue;
        pointAt[static_cast<size_t>(i)] = static_cast<int>(pts.size());
        pts.push_back(p);
        cellOf.push_back(i);
    }
    const size_t minPoints = std::max<size_t>(24, static_cast<size_t>(w) * h / 120);
    const size_t kSmallPane = 30; // cells: the least a small window of the cab's side needs (see below)
    constexpr double kInlier = 0.03; // m
    // Door, lower and roof windows are flat (the DAF XF's door glass within 1 mm): a plane facing sideways or up takes only
    // the glass this close to it. With the windshield's band (it curves), the largest plane seen 68 deg right on the DAF XF
    // Electric ran through the door window, the lower window 10 cm inside it and a window behind the door (1.07 m from the
    // cabin's centre, spread 10.8 mm, against 1.21 m for the door glass) and became the right window (session s132).
    constexpr double kFlatInlier = 0.012; // m
    // (Glass facing up and back is a car's rear window, curved like a windshield: the windshield's band.)
    auto band = [](const Vec3& n) { return std::fabs(n.x) > 0.85 || (n.y > 0.7 && n.z <= 0.2) ? kFlatInlier : kInlier; };
    std::vector<char> used(pts.size(), 0);
    std::uint32_t state = 0x2545F491u; // fixed seed: the same grid always gives the same panes
    auto rnd = [&state](size_t n) {
        state = state * 1664525u + 1013904223u;
        return static_cast<size_t>(state >> 8) % n;
    };
    // As many passes as a cab may show panes in one view, and a few more: a windshield's curved ends and a split windshield's
    // second half are panes of their own and came first (the largest first), so with six passes the small windows behind them -
    // a sleeper's, the rear one, a door's lower window - were left unsearched on the views that showed the most glass.
    for (int pass = 0; pass < kCalibSlots + 3; ++pass) {
        std::vector<int> remaining;
        for (size_t k = 0; k < pts.size(); ++k)
            if (!used[k]) remaining.push_back(static_cast<int>(k));
        if (remaining.size() < kSmallPane) break;
        // RANSAC: planes through three nearby points (a pane is a coherent region of the image), scored on a subsample.
        const size_t step = std::max<size_t>(1, remaining.size() / 600);
        Vec3 n;
        double d = 0.0;
        size_t bestScore = 0;
        for (int it = 0; it < 120; ++it) {
            const int a = remaining[rnd(remaining.size())];
            const int ax = cellOf[a] % w, ay = cellOf[a] / w;
            int bc[2] = {-1, -1};
            for (int j = 0, tries = 0; j < 2 && tries < 40; ++tries) {
                const int x = ax + static_cast<int>(rnd(17)) - 8, y = ay + static_cast<int>(rnd(17)) - 8;
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                const int k = pointAt[static_cast<size_t>(y) * w + x];
                if (k < 0 || k == a || used[k] || (j == 1 && k == bc[0])) continue;
                bc[j++] = k;
            }
            if (bc[1] < 0) continue;
            const Vec3 c = Cross(pts[bc[0]] - pts[a], pts[bc[1]] - pts[a]);
            const double len = Length(c);
            if (len < 1e-5) continue;
            const Vec3 cn = c / len;
            const double cd = Dot(cn, pts[a]);
            const double cb = band(cn);
            size_t score = 0;
            // (performance, 2026-11-17: a candidate stops being scored once even all the samples left could not lift it past the best -
            // only a strictly higher score replaces it, and scoring draws nothing from rnd: the same planes, in a fraction of the time)
            const size_t samples = (remaining.size() + step - 1) / step;
            for (size_t k = 0, left = samples; k < remaining.size(); k += step, --left) {
                if (score + left <= bestScore) break;
                score += std::fabs(Dot(cn, pts[remaining[k]]) - cd) < cb ? 1 : 0;
            }
            if (score > bestScore) {
                bestScore = score;
                n = cn;
                d = cd;
            }
        }
        if (bestScore == 0) break;
        // Least-squares plane through the inliers, re-selecting them with each refined plane.
        std::vector<int> inliers;
        Vec3 centroid;
        for (int refine = 0; refine < 4; ++refine) {
            inliers.clear();
            const double nb = band(n);
            for (int k : remaining)
                if (std::fabs(Dot(n, pts[k]) - d) < nb) inliers.push_back(k);
            if (inliers.size() < 3 || refine == 3) break;
            centroid = {};
            for (int k : inliers) centroid += pts[k];
            centroid = centroid / static_cast<double>(inliers.size());
            double scatter[3][3] = {};
            for (int k : inliers) {
                const Vec3 e = pts[k] - centroid;
                const double v[3] = {e.x, e.y, e.z};
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) scatter[r][c] += v[r] * v[c];
            }
            n = Normalize(SmallestEigenvector(scatter), n);
            d = Dot(n, centroid);
        }
        // What is left is scattered, not a pane - but for a small window in the cab's side: flat glass facing straight out, well
        // out from the centre line (a sleeper's window seen from the driver's seat: the Mack Anthem's covers 44 cells; the low
        // window of its passenger door some 60). Gauge covers and screens face the driver or lie near the centre line.
        if (Dot(n, centroid - in.camera.eye) < 0.0) {
            n = -n;
            d = -d;
        }
        if (inliers.size() < minPoints) {
            // (the side glass of the kinds below: a truck's upright door glass, or a car's, which leans in toward the roof - a
            // rear door's window seen from the driver's seat is a small pane of that lean)
            const bool upright = std::fabs(n.x) > 0.85 && std::fabs(n.y) < 0.35;
            const bool leaning = std::fabs(n.x) > 0.75 && n.y > 0.0 && n.y < 0.66 && std::fabs(n.z) < 0.25;
            const bool sideGlass = (upright || leaning) && std::fabs(centroid.x) >= 0.6;
            if (inliers.size() < kSmallPane || !sideGlass) break;
        }
        GlassPane pane;
        pane.normal = n;
        pane.offset = d;
        std::vector<double> dev;
        int x0 = w, x1 = -1, y0 = h, y1 = -1;
        double cabinSum = 0.0;
        for (int k : inliers) {
            used[k] = 1;
            pane.cells.push_back(cellOf[k]);
            pane.points.push_back(pts[k]);
            if (in.cabinBehind) cabinSum += static_cast<double>(in.cabinBehind[cellOf[k]]);
            dev.push_back(std::fabs(Dot(n, pts[k]) - d));
            x0 = std::min(x0, cellOf[k] % w), x1 = std::max(x1, cellOf[k] % w), y0 = std::min(y0, cellOf[k] / w), y1 = std::max(y1, cellOf[k] / w);
        }
        // How flat the glass about it is, measured in the windshield's band whatever the pane's own: a flat pane's narrow band
        // would leave out what curves away and call a curved glass flat. The Volvo FH 2021's tinted windshield top (spread 8 mm)
        // passed for roof glass with kFlatInlier (session s133) - its roof, measured by its opening in the depth, then never was.
        if (band(n) < kInlier) {
            dev.clear();
            for (int k : remaining) {
                const int cx = cellOf[k] % w, cy = cellOf[k] / w;
                const double e = std::fabs(Dot(n, pts[k]) - d);
                if (e < kInlier && cx >= x0 && cx <= x1 && cy >= y0 && cy <= y1) dev.push_back(e);
            }
        }
        pane.spread = Percentile(dev, 0.5);
        pane.cabinBehind = in.cabinBehind && !inliers.empty() ? cabinSum / static_cast<double>(inliers.size()) : 0.0;
        // On a pane the game rains on: facing the same way, its centre within 15 cm of that pane's plane and inside its rectangle
        // with 0.5 m to spare (the game's pane is a flat rectangle by a locator, not the glass itself).
        if (!in.rainPanes.empty() && !pane.points.empty()) {
            Vec3 c{};
            for (const Vec3& q : pane.points) c += q;
            c = c / static_cast<double>(pane.points.size());
            for (const auto& rp : in.rainPanes) {
                const Vec3 rn = Normalize(Cross(rp.x, rp.y), n);
                const Vec3 dc = c - rp.origin;
                if (std::fabs(Dot(rn, n)) > 0.9 && std::fabs(Dot(rn, dc)) < 0.15 && std::fabs(Dot(rp.x, dc)) < rp.half.x + 0.5 &&
                    std::fabs(Dot(rp.y, dc)) < rp.half.y + 0.5)
                    pane.onRainPane = true;
            }
        }
        // Cabin space: x right, y up, -z forward. The windshield faces forward, the side windows sideways, roof glass up.
        // A windshield leans back (normal y = sin(rake), +0.21 on a DAF XF); the cover of the instrument display faces
        // forward too but tilts the other way, up toward the driver (y -0.26..-0.32): it is not windshield glass.
        // Door windows stand nearly upright and face straight out (|n.x| 0.99 on DAF XF and 2021); the screens and gauge
        // covers on the dashboard are tilted toward the driver (a navigation screen measured (+0.65, -0.45, -0.62) had
        // been taken for the right window) and stay unclassified, as does anything else that is no cabin window.
        // Flat glass above the driver that faces more up than forward is a skylight over the windshield (the Volvo VNL 2018's:
        // normal (0.00, +0.81, -0.58), spread 0.2 mm, in no pane and dry in the user's report of 2026-11-10), not a windshield:
        // a truck's windshield leans back 35 deg at most (y 0.57), and a car's, which may lean farther, is curved and lies at
        // the eye's height.
        if (n.z < -0.5 && n.y > 0.7 && pane.spread < kRoofFlat && centroid.y > in.defaultEye.y + 0.3) pane.kind = GlassPane::Kind::Roof;
        else if (n.z < -0.5 && n.y > -0.15) pane.kind = GlassPane::Kind::Windshield;
        else if (n.x < -0.85 && std::fabs(n.y) < 0.35) pane.kind = GlassPane::Kind::LeftWindow;
        else if (n.x > 0.85 && std::fabs(n.y) < 0.35) pane.kind = GlassPane::Kind::RightWindow;
        // A car's door glass leans in toward the roof far more than a truck's (the Crown Victoria's in American Truck Simulator by
        // 29 deg: normal (-0.873, +0.487, -0.017) on its left door; refused above, its door windows stayed without a pane and without
        // water, session 146b): glass facing out sideways and up, with no part of it forward or back. The screens on a dashboard
        // face down and back toward the driver (y and z negative) and stay out.
        else if (std::fabs(n.x) > 0.75 && n.y > 0.0 && n.y < 0.66 && std::fabs(n.z) < 0.25)
            pane.kind = n.x < 0.0 ? GlassPane::Kind::LeftWindow : GlassPane::Kind::RightWindow;
        // Facing back (the normal points out of the cabin, away from the eye: such glass is seen looking back): a rear window.
        // Before the roof's test - a car's rear glass may lean so far that its normal is more up than back.
        else if (n.z > 0.5 && n.y > -0.15) pane.kind = GlassPane::Kind::Rear;
        // A fastback's rear glass leans farther still (the Mustang's 1967: it was taken for roof glass and refused as "not above
        // the eye", the car's rear window left without a pane): glass facing up and back that lies behind the driver. Roof glass
        // is above the driver or ahead of that.
        else if (n.y > 0.7 && n.z > 0.2 && centroid.z > in.camera.eye.z + 0.4) pane.kind = GlassPane::Kind::Rear;
        else if (n.y > 0.7) pane.kind = GlassPane::Kind::Roof;
        panes.push_back(std::move(pane));
    }
    std::stable_sort(panes.begin(), panes.end(), [](const GlassPane& a, const GlassPane& b) { return a.cells.size() > b.cells.size(); });
    return panes;
}

CalibrationResult FitGlassPlane(const GlassFitInput& in) { return FitWindshield(in, FindGlassPanes(in)); }

// How far door and roof glass may leave its pane's plane and still count for its extents (the windshield's allowance,
// kWindshieldBend, is in the header: the composite's scissor uses it too).
constexpr double kWindowFlat = 0.015;    // m (the DAF XF door glass is flat within 1 mm)
// A door window's glass may curve away from its flat part toward its bottom: the Scania R 2016's lies 1-2.8 cm off the plane
// over its lowest 10 cm, and the plane search made that strip a "lower window" of its own, too small to be one - the strip
// went without water (probe_depth, session s127). Its height counts glass this far off the plane, next to the flat part.
constexpr double kWindowEdgeBend = 0.03; // m
constexpr double kEdgeBendReach = 0.15;  // m: that glass lies within this of the flat part's bottom or top
constexpr double kPillarGap = 0.06;      // m: along a window, the glass of the view has no gap this wide but the pillar
constexpr double kWindshieldEnd = 0.3;   // m: glass this close to the windshield's plane, past that gap, is the end of the windshield

struct WindowCell {
    double u = 0.0, v = 0.0;
    bool nearWindshield = false; // within kWindshieldEnd of its plane
};

// A cab that narrows toward the front (the Scania S door glass turns 8 deg inward) points its window's plane at the
// windshield, and the windshield's curved end runs through it ahead of the pillar. That glass lies on the plane, past a gap
// as wide as the pillar: counted, it stretches the window over the windshield's end, which then goes without its water. A
// fixed pane well behind the windshield, ahead of the door's glass, stays.
void DropWindshieldEnd(std::vector<WindowCell>& cells) {
    std::sort(cells.begin(), cells.end(), [](const WindowCell& a, const WindowCell& b) { return a.u < b.u; });
    size_t mainFirst = 0, mainLast = 0, first = 0;
    for (size_t i = 1; i <= cells.size(); ++i) {
        if (i < cells.size() && cells[i].u - cells[i - 1].u <= kPillarGap) continue;
        if (i - first > mainLast - mainFirst) {
            mainFirst = first;
            mainLast = i;
        }
        first = i;
    }
    std::vector<WindowCell> kept;
    kept.reserve(cells.size());
    first = 0;
    for (size_t i = 1; i <= cells.size(); ++i) {
        if (i < cells.size() && cells[i].u - cells[i - 1].u <= kPillarGap) continue;
        const bool windshield = first != mainFirst && std::all_of(cells.begin() + first, cells.begin() + i, [](const WindowCell& c) { return c.nearWindshield; });
        if (!windshield) kept.insert(kept.end(), cells.begin() + first, cells.begin() + i);
        first = i;
    }
    cells.swap(kept);
}

CalibrationResult FitWindshield(const GlassFitInput& in, const std::vector<GlassPane>& panes) {
    CalibrationResult r;
    const int w = in.width, h = in.height;
    if (!in.depth || !in.coverage || w < 8 || h < 8) {
        r.reason = "no glass grid";
        return r;
    }
    const MainPanes main = SelectMainPanes(panes, in.defaultEye);
    const GlassPane* ws = main.pane[0];
    // The windshield's extents from its own glass: every glass point near its plane - its curved ends included, which
    // bend a few centimetres back toward the pillars - projected straight onto the plane. (The point where a view ray
    // meets the plane lands far beyond glass that leaves the plane: at the curved ends that stretched the pane by tens
    // of centimetres, more the more obliquely they were seen.)
    std::vector<double> xs, ys;
    bool touchLeft = false, touchRight = false, touchTop = false, touchBottom = false;
    for (int i = 0; i < w * h; ++i) {
        Vec3 p, dir;
        if (!GlassPoint(in, i, p, &dir)) continue;
        ++r.openingCells;
        if (!ws) continue;
        const double off = Dot(ws->normal, p) - ws->offset;
        if (std::fabs(off) > kWindshieldBend) continue;
        const Vec3 hit = p - ws->normal * off;
        xs.push_back(hit.x - in.defaultEye.x);
        ys.push_back(hit.y - in.defaultEye.y);
        touchLeft |= i % w == 0;
        touchRight |= i % w == w - 1;
        touchTop |= i / w == 0;
        touchBottom |= i / w == h - 1;
    }
    if (!ws) {
        r.reason = panes.empty() ? "too little cabin glass" : "no windshield pane in view";
        return r;
    }
    r.frameCells = static_cast<int>(xs.size());
    // Windshields lean back about the cabin's lateral axis: the rake follows from the normal's vertical and forward
    // parts; a slight yaw of the measured plane is absorbed by taking the distance at the pane's lateral centre.
    const Vec3 n = ws->normal;
    r.rakeDeg = std::atan2(n.y, -n.z) * 180.0 / kPi;
    double left = Percentile(xs, 0.005), right = Percentile(xs, 0.995);
    const double bottom = Percentile(ys, 0.005), top = Percentile(ys, 0.995);
    // The curved ends, as the composite takes them (NearestPane): glass up to kPaneReach off the plane within kEndBand of an
    // end. The Renault T's right end wraps back 15-25 cm off the plane past the end measured above, and looking 35 deg right
    // that glass stayed dry (sessions s131, s132). Only the ends move, and only outward: the water is cut to the game's glass.
    std::vector<double> pastLeft, pastRight;
    for (int i = 0; i < w * h; ++i) {
        Vec3 p;
        if (!GlassPoint(in, i, p)) continue;
        const double off = std::fabs(Dot(ws->normal, p) - ws->offset);
        if (off <= kWindshieldBend || off > kPaneReach) continue;
        const Vec3 hit = p - ws->normal * (Dot(ws->normal, p) - ws->offset);
        const double x = hit.x - in.defaultEye.x, y = hit.y - in.defaultEye.y;
        if (y < bottom || y > top) continue;
        if (x < left && x >= left - kEndBand) pastLeft.push_back(x);
        if (x > right && x <= right + kEndBand) pastRight.push_back(x);
    }
    if (pastLeft.size() >= 8) left = Percentile(pastLeft, 0.02);
    if (pastRight.size() >= 8) right = Percentile(pastRight, 0.98);
    r.centreX = 0.5 * (left + right);
    r.width = right - left;
    r.bottomRelEye = bottom;
    r.height = (top - bottom) / std::max(0.05, std::cos(r.rakeDeg * kPi / 180.0));
    // Plane dot(n, X) = offset at X = default eye + (centreX, 0, -distance).
    r.distance = (ws->offset - Dot(n, in.defaultEye) - n.x * r.centreX) / -n.z;
    r.spread = ws->spread;
    r.measuredPlane = true;
    r.seenLeft = !touchLeft;
    r.seenRight = !touchRight;
    r.seenTop = !touchTop;
    r.seenBottom = !touchBottom;
    if (r.distance < 0.6 || r.distance > in.maxDistance) r.reason = "implausible distance"; // a truck's windshield is ~1 m away
    else if (r.rakeDeg < -10.0 || r.rakeDeg > 60.0) r.reason = "implausible rake";
    else if (r.width < 0.4 || r.width > 3.6 || r.height < 0.2 || r.height > 2.4) r.reason = "implausible size";
    else r.valid = true;
    return r;
}

GlassBasis SideWindowBasis(const Vec3& n) {
    GlassBasis b;
    b.n = Normalize(n, {-1.0, 0.0, 0.0});
    // v: up along the glass; on glass that faces up (a roof window) there is no "up the glass", so v points forward.
    const Vec3 ref = std::fabs(b.n.y) > 0.7 ? Vec3{0.0, 0.0, -1.0} : Vec3{0.0, 1.0, 0.0};
    b.v = Normalize(ref - b.n * Dot(ref, b.n), ref);
    b.u = Cross(b.n, b.v);
    return b;
}

GlassPlane SideWindowPlane(const Vec3& normal, double offset, double uMin, double uMax, double vMin, double vMax) {
    GlassPlane g;
    g.basis = SideWindowBasis(normal);
    g.origin = g.basis.n * offset + g.basis.u * (0.5 * (uMin + uMax)) + g.basis.v * vMin;
    g.width = uMax - uMin;
    g.height = vMax - vMin;
    return g;
}

void CarryExtents(const Vec3& fromNormal, double fromOffset, const Vec3& toNormal, double toOffset, double& uMin, double& uMax, double& vMin, double& vMax) {
    const GlassBasis from = SideWindowBasis(fromNormal), to = SideWindowBasis(toNormal);
    const Vec3 p0 = from.n * fromOffset, q0 = to.n * toOffset;
    double us[2] = {1e9, -1e9}, vs[2] = {1e9, -1e9};
    for (const double u : {uMin, uMax}) {
        for (const double v : {vMin, vMax}) {
            const Vec3 q = p0 + from.u * u + from.v * v - q0;
            us[0] = std::min(us[0], Dot(q, to.u));
            us[1] = std::max(us[1], Dot(q, to.u));
            vs[0] = std::min(vs[0], Dot(q, to.v));
            vs[1] = std::max(vs[1], Dot(q, to.v));
        }
    }
    uMin = us[0];
    uMax = us[1];
    vMin = vs[0];
    vMax = vs[1];
}

SidePaneResult MeasureSidePane(const GlassFitInput& in, const std::vector<GlassPane>& panes, bool left) {
    return MeasurePane(in, panes, left ? kLeftWindow : kRightWindow);
}

SidePaneResult MeasurePane(const GlassFitInput& in, const std::vector<GlassPane>& panes, int slot) {
    SidePaneResult r;
    r.slot = slot;
    r.left = slot == kLeftWindow || slot == kLowerLeftWindow;
    if (slot <= kWindshield || slot >= kCalibSlots) {
        r.reason = "not a window slot";
        return r;
    }
    const MainPanes main = SelectMainPanes(panes, in.defaultEye);
    const int me = slot;
    const GlassPane* pane = main.pane[me];
    if (!pane) {
        r.reason = "no pane of that window in view";
        return r;
    }
    r.normal = pane->normal;
    r.offset = pane->offset;
    r.spread = pane->spread;
    // The window's cells by the composite's rule, and of those only the glass on its plane: the extents of the window's
    // own points, projected straight onto it. (Ray hits of the windshield's curved end next to the pillar, a few
    // centimetres off this plane, landed up to 0.3 m beyond the window and stretched it.)
    const GlassBasis b = SideWindowBasis(pane->normal);
    const Vec3 p0 = b.n * pane->offset;
    const GlassPane* ws = main.pane[kWindshield];
    // A door window's curved edge strip may have been taken for the lower window below it (see kWindowEdgeBend).
    const int lowerSlot = slot == kLeftWindow ? kLowerLeftWindow : (slot == kRightWindow ? kLowerRightWindow : -1);
    // A lower window: only glass below the door window's (its plane may hold another window at the door's height, behind it).
    const GlassPane* doorAbove = slot == kLowerLeftWindow ? main.pane[kLeftWindow] : (slot == kLowerRightWindow ? main.pane[kRightWindow] : nullptr);
    const double lowerTop = doorAbove ? PaneHeight(*doorAbove, 0.02) + 0.02 : 1e9;
    std::vector<WindowCell> cells;
    std::vector<std::pair<double, double>> bent; // (u, v) of the window's glass within kWindowEdgeBend of its plane, not flat
    for (int i = 0; i < in.width * in.height; ++i) {
        Vec3 p, dir;
        if (!GlassPoint(in, i, p, &dir)) continue;
        const int nearest = NearestMainPane(main, p, in.camera.eye, dir);
        if (nearest != me && (lowerSlot < 0 || nearest != lowerSlot)) continue;
        if (nearest == me && p.y > lowerTop) continue;
        const double off = std::fabs(Dot(pane->normal, p) - pane->offset);
        // A rear window curves like a windshield, its ends coming round toward the doors: its rectangle is that of all its glass
        // (within the windshield's bend of the plane, as NearestMainPane gives it). Measured on its flat middle alone, the Crown
        // Victoria's rear window ended short of the glass, and the end piece took no water (the user, 2026-11-10: "o pedacinho que
        // tá faltando na traseira"; in the GameGlass view a corner of the glass with no pane).
        if (off > (slot == kRearWindow ? kWindshieldBend : kWindowFlat) || nearest != me) {
            if (off <= kWindowEdgeBend && lowerSlot >= 0) bent.emplace_back(Dot(p - p0, b.u), Dot(p - p0, b.v));
            continue;
        }
        // Near the windshield's plane: its pane's, or the windshield measured from the depth when the game draws little of it
        // as glass. The Volvo FH 2021's right door window took the end of the windshield's tinted band, past the pillar, and
        // grew 0.2 m forward over the pillar (from 0.90 to 1.31 m, the user's log, 2026-11-04, 22:04).
        const bool nearWs = ws ? std::fabs(Dot(ws->normal, p) - ws->offset) <= kWindshieldEnd
                               : in.windshieldKnown && std::fabs(Dot(in.windshieldNormal, p) - in.windshieldOffset) <= kWindshieldEnd;
        cells.push_back({Dot(p - p0, b.u), Dot(p - p0, b.v), nearWs});
    }
    DropWindshieldEnd(cells);
    std::vector<double> us, vs;
    for (const WindowCell& c : cells) {
        us.push_back(c.u);
        vs.push_back(c.v);
    }
    r.cells = static_cast<int>(us.size());
    if (us.size() < 24) {
        r.reason = "too little glass of that window";
        return r;
    }
    r.uMin = Percentile(us, 0.005);
    r.uMax = Percentile(us, 0.995);
    r.vMin = Percentile(vs, 0.005);
    r.vMax = Percentile(vs, 0.995);
    // The curved strip by the flat part's bottom or top, within its length: the window's height reaches over it. (Its length
    // stays the flat part's: past the pillar, the windshield's curved end lies just as near the plane.)
    std::vector<double> below, above;
    for (const auto& [u, v] : bent) {
        if (u < r.uMin || u > r.uMax) continue;
        if (v < r.vMin && v >= r.vMin - kEdgeBendReach) below.push_back(v);
        if (v > r.vMax && v <= r.vMax + kEdgeBendReach) above.push_back(v);
    }
    // A handful of cells is not a strip (the edge of a lower window's top, a fleck of another glass).
    if (below.size() >= 8) r.vMin = std::min(r.vMin, Percentile(below, 0.02));
    if (above.size() >= 8) r.vMax = std::max(r.vMax, Percentile(above, 0.98));
    // An edge is cut by the view when the glass just beyond it would lie outside the image along a good part of the edge:
    // the pane ran off the picture there. A frame edge projects inside the image, with no glass beyond it. (Testing the
    // cells on the image border instead calls an edge cut whenever a corner of the pane touches the border.)
    const CameraModel& cam = in.camera;
    const double mx = 1.0 - 2.0 / in.width, my = 1.0 - 2.0 / in.height;
    auto outsideImage = [&](double u, double v) {
        const Vec3 q = p0 + b.u * u + b.v * v - cam.eye;
        const double z = Dot(q, cam.forward);
        if (z <= 0.02) return true;
        return std::fabs(Dot(q, cam.right) / (z * cam.tanHalfFovX)) > mx || std::fabs(Dot(q, cam.up) / (z * cam.tanHalfFovY)) > my;
    };
    constexpr double kBeyond = 0.03; // m
    auto edgeCut = [&](bool alongV, double at) {
        int out = 0;
        for (int k = 1; k <= 9; ++k) {
            const double t = k / 10.0;
            out += (alongV ? outsideImage(at, r.vMin + t * (r.vMax - r.vMin)) : outsideImage(r.uMin + t * (r.uMax - r.uMin), at)) ? 1 : 0;
        }
        return out >= 3;
    };
    r.cutUMin = edgeCut(true, r.uMin - kBeyond);
    r.cutUMax = edgeCut(true, r.uMax + kBeyond);
    r.cutVMin = edgeCut(false, r.vMin - kBeyond);
    r.cutVMax = edgeCut(false, r.vMax + kBeyond);
    r.complete = !(r.cutUMin || r.cutUMax || r.cutVMin || r.cutVMax);
    // Plausibility: a cabin window at a sensible distance from the eye and of a sensible size; a lower window near the
    // plane of its door window (the sides of a cab stand nearly upright), roof glass not far above the eye.
    const double distance = std::fabs(pane->offset - Dot(pane->normal, in.defaultEye));
    const double length = r.uMax - r.uMin, height = r.vMax - r.vMin;
    const GlassPane* door = slot == kLowerLeftWindow ? main.pane[kLeftWindow] : (slot == kLowerRightWindow ? main.pane[kRightWindow] : nullptr);
    double doorGap = 0.0;
    if (door) {
        Vec3 c{};
        for (const auto& q : pane->points) c += q;
        c = c / static_cast<double>(pane->points.size());
        doorGap = std::fabs(Dot(door->normal, c) - door->offset);
    }
    // A door or lower window lies in the cabin's side, well out from its centre line (1.2 m on a DAF; screens and covers
    // on the dashboard lie within half a metre of it).
    Vec3 centroid{};
    for (const auto& q : pane->points) centroid += q;
    centroid = centroid / static_cast<double>(std::max<size_t>(pane->points.size(), 1));
    const bool sideSlot = slot == kLeftWindow || slot == kRightWindow || slot == kLowerLeftWindow || slot == kLowerRightWindow ||
                          slot == kLeftSleeperWindow || slot == kRightSleeperWindow;
    const bool sleeperSlot = slot == kLeftSleeperWindow || slot == kRightSleeperWindow;
    // (a day cab's back wall stands right behind the seat: the International 9900i's rear glass, 0.12 m behind the default eye)
    if (distance < (slot == kRearWindow ? 0.05 : 0.15) || distance > 2.8) r.reason = "implausible distance";
    else if (sideSlot && std::fabs(centroid.x) < 0.6) r.reason = "not in the cabin's side";
    else if (slot == kRoofWindow && centroid.y < in.defaultEye.y + 0.15) r.reason = "roof glass not above the eye";
    // A roof window cut by the picture's edge may show only a strip of its glass: not too small on the cut side (the
    // window grows to its full size from later views, ApplySideCalibration). The Actros's hatch, looked up at 42 deg, was
    // refused as "implausible size" from such a strip (s101).
    // (a sleeper's window is seen along its wall: the W900's, 0.12 to 0.20 m long as measured from the driver's seat)
    // (and a low window in a door from across the cab: the Mack Anthem's passenger door, 0.15 m as measured)
    else if ((length < (sleeperSlot ? 0.08 : (door ? 0.10 : 0.15)) && !(slot == kRoofWindow && (r.cutUMin || r.cutUMax))) || (height < 0.1 && !(slot == kRoofWindow && (r.cutVMin || r.cutVMax))) ||
             length > 3.0 || height > 2.0)
        r.reason = "implausible size";
    else if (doorGap > 0.3) r.reason = "too far from its door window";
    else if (door && doorGap <= kWindowEdgeBend) r.reason = "the door window's own curved edge";
    else if (slot == kRoofWindow && distance > 1.5) r.reason = "roof glass too high above the eye";
    // A roof window is flat. The top of a windshield curving into the roof faces up as well: on the Volvo FH 2021 its
    // tinted band was taken for roof glass (spread 7.9-8.8 mm, 1.85-1.88 m up, seen looking ahead; the real hatch of the
    // l2h3: 0.2-1.1 mm, 2.14-2.16 m), and the roof's pass drew on that band its water projected onto a plane lying almost
    // flat: drops stretched on screen (the user's report, 2026-11-04).
    // A hatch lying level may be slightly domed (the Actros MegaSpace's, 4.1 mm, refused until 2026-11-04): up to kRoofCurved
    // when its normal stands within kRoofLevelDeg of upright.
    else if (slot == kRoofWindow &&
             (r.spread > kRoofCurved ||
              (r.spread > kRoofFlat && std::acos(std::clamp(std::fabs(pane->normal.y), 0.0, 1.0)) * 180.0 / kPi > kRoofLevelDeg)))
        r.reason = "roof glass not flat (the windshield's top)";
    else r.valid = true;
    return r;
}

SidePaneResult MeasureRoofOpening(const RoofOpeningInput& in) {
    SidePaneResult r;
    r.slot = kRoofWindow;
    r.left = false;
    r.reason = "no opening above the eye";
    const int w = in.width, h = in.height;
    if (!in.depth || w < 8 || h < 8) {
        r.reason = "no depth";
        return r;
    }
    const CameraModel& cam = in.camera;
    const size_t n = static_cast<size_t>(w) * h;
    auto ray = [&](int i) { return RayDirection(cam, (i % w + 0.5) / w * 2.0 - 1.0, 1.0 - (i / w + 0.5) / h * 2.0); }; // view depth 1
    std::vector<unsigned char> outside(n);
    for (size_t i = 0; i < n; ++i) outside[i] = in.depth[i] > in.outsideDepth ? 1 : 0;
    std::vector<unsigned char> seen(n, 0);
    std::vector<size_t> rimOf(n, n); // the opening a cabin cell was last taken into the rim of
    const double minRise = std::sin(25.0 * kPi / 180.0);
    SidePaneResult best = r;
    for (size_t start = 0; start < n; ++start) {
        if (!outside[start] || seen[start]) continue;
        // One opening: its cells (4-connected) and the cabin cells next to it, its rim.
        std::vector<int> region, rim, stack{static_cast<int>(start)};
        seen[start] = 1;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            region.push_back(i);
            const int x = i % w, y = i / w;
            const int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
            for (int k = 0; k < 4; ++k) {
                if (nx[k] < 0 || ny[k] < 0 || nx[k] >= w || ny[k] >= h) continue;
                const size_t j = static_cast<size_t>(ny[k]) * w + nx[k];
                if (outside[j]) {
                    if (!seen[j]) {
                        seen[j] = 1;
                        stack.push_back(static_cast<int>(j));
                    }
                } else if (rimOf[j] != start && in.depth[j] > 0.05f) {
                    rimOf[j] = start;
                    rim.push_back(static_cast<int>(j));
                }
            }
        }
        if (region.size() < 40) continue;
        // Seen rising steeply: not the windshield's or a door window's opening.
        std::vector<double> rise;
        rise.reserve(region.size());
        for (int i : region) rise.push_back(Normalize(ray(i)).y);
        if (Percentile(rise, 0.5) < minRise) continue;
        SidePaneResult c;
        c.slot = kRoofWindow;
        c.left = false;
        c.cells = static_cast<int>(region.size());
        if (in.coverage) {
            int covered = 0;
            for (int i : region) covered += in.coverage[i] >= 0.5f ? 1 : 0;
            if (covered > 0.3 * static_cast<double>(region.size())) {
                c.reason = "the game draws that opening as glass";
                if (c.cells > best.cells && !best.valid) best = c;
                continue;
            }
        }
        std::vector<Vec3> pts;
        for (int i : rim) pts.push_back(cam.eye + ray(i) * static_cast<double>(in.depth[i]));
        if (pts.size() < 24) {
            c.reason = "rim of the opening not visible";
            if (c.cells > best.cells && !best.valid) best = c;
            continue;
        }
        // The rim's plane: least squares, then again without the points far off it (things hanging at the rim).
        Vec3 normal{0.0, 1.0, 0.0};
        double offset = 0.0, spread = 0.0;
        std::vector<Vec3> fit = pts;
        for (int pass = 0; pass < 3; ++pass) {
            Vec3 m{};
            for (const Vec3& p : fit) m += p;
            m = m / static_cast<double>(fit.size());
            double a[3][3] = {};
            for (const Vec3& p : fit) {
                const double d[3] = {p.x - m.x, p.y - m.y, p.z - m.z};
                for (int u = 0; u < 3; ++u)
                    for (int v = 0; v < 3; ++v) a[u][v] += d[u] * d[v];
            }
            normal = Normalize(SmallestEigenvector(a));
            if (normal.y < 0.0) normal = normal * -1.0;
            offset = Dot(normal, m);
            std::vector<double> dev;
            for (const Vec3& p : fit) dev.push_back(std::fabs(Dot(normal, p) - offset));
            spread = Percentile(dev, 0.5);
            if (pass == 2) break;
            const double keep = std::max(3.0 * spread, 0.01);
            std::vector<Vec3> kept;
            for (const Vec3& p : fit)
                if (std::fabs(Dot(normal, p) - offset) <= keep) kept.push_back(p);
            if (kept.size() < 24) break;
            fit = std::move(kept);
        }
        c.normal = normal;
        c.spread = spread;
        // The glass lies in the roof's skin, just above the lining's edge.
        std::vector<double> along;
        for (const Vec3& p : fit) along.push_back(Dot(normal, p));
        c.offset = Percentile(along, 0.75) + 0.02;
        const double above = c.offset - Dot(normal, in.defaultEye);
        if (normal.y < std::cos(35.0 * kPi / 180.0)) {
            c.reason = "rim of the opening not level";
        } else if (spread > 0.03) {
            c.reason = "rim of the opening not flat";
        } else if (above < 0.15 || above > 1.5) {
            c.reason = "opening not at a roof's height";
        } else {
            // Extents: where the opening's view rays meet that plane.
            const GlassBasis b = SideWindowBasis(normal);
            const Vec3 p0 = b.n * c.offset;
            std::vector<double> us, vs;
            for (int i : region) {
                const Vec3 dir = ray(i);
                const double dn = Dot(normal, dir);
                if (dn <= 1e-6) continue;
                const double t = (c.offset - Dot(normal, cam.eye)) / dn;
                if (t <= 0.0) continue;
                const Vec3 p = cam.eye + dir * t;
                us.push_back(Dot(p - p0, b.u));
                vs.push_back(Dot(p - p0, b.v));
            }
            if (us.size() < 24) {
                c.reason = "opening not on its plane";
            } else {
                c.uMin = Percentile(us, 0.01);
                c.uMax = Percentile(us, 0.99);
                c.vMin = Percentile(vs, 0.01);
                c.vMax = Percentile(vs, 0.99);
                // Cut by the view as in MeasurePane: the glass just beyond an edge falls outside the picture along it.
                const double mx = 1.0 - 2.0 / w, my = 1.0 - 2.0 / h;
                auto outsideImage = [&](double u, double v) {
                    const Vec3 q = p0 + b.u * u + b.v * v - cam.eye;
                    const double z = Dot(q, cam.forward);
                    if (z <= 0.02) return true;
                    return std::fabs(Dot(q, cam.right) / (z * cam.tanHalfFovX)) > mx || std::fabs(Dot(q, cam.up) / (z * cam.tanHalfFovY)) > my;
                };
                auto edgeCut = [&](bool alongV, double at) {
                    int out = 0;
                    for (int k = 1; k <= 9; ++k) {
                        const double t = k / 10.0;
                        out += (alongV ? outsideImage(at, c.vMin + t * (c.vMax - c.vMin)) : outsideImage(c.uMin + t * (c.uMax - c.uMin), at)) ? 1 : 0;
                    }
                    return out >= 3;
                };
                c.cutUMin = edgeCut(true, c.uMin - 0.03);
                c.cutUMax = edgeCut(true, c.uMax + 0.03);
                c.cutVMin = edgeCut(false, c.vMin - 0.03);
                c.cutVMax = edgeCut(false, c.vMax + 0.03);
                c.complete = !(c.cutUMin || c.cutUMax || c.cutVMin || c.cutVMax);
                const double length = c.uMax - c.uMin, height = c.vMax - c.vMin;
                if ((length < 0.15 && !(c.cutUMin || c.cutUMax)) || (height < 0.1 && !(c.cutVMin || c.cutVMax)) || length > 3.0 || height > 2.0)
                    c.reason = "implausible size";
                else
                    c.valid = true;
            }
        }
        if (c.valid ? (!best.valid || c.cells > best.cells) : (!best.valid && c.cells > best.cells)) best = c;
    }
    return best;
}

double DoorWindowAboveWindshield(const Vec3& eye, double bottomRelEye, double height, double rakeDeg, const Vec3& normal, double offset, double uMin,
                                 double uMax, double vMin, double vMax) {
    const double windshieldTop = eye.y + bottomRelEye + height * std::cos(rakeDeg * kPi / 180.0);
    const GlassPlane w = SideWindowPlane(normal, offset, uMin, uMax, vMin, vMax);
    return (w.origin + w.basis.v * w.height).y - windshieldTop;
}

SidePaneResult MirrorSidePane(const SidePaneResult& r) {
    // Reflection M: x -> -x. The mirrored window's basis is (M v, -M u, M n) (a reflection flips the cross product), so
    // a mirrored point keeps its v and negates its u: the u extents swap and change sign, the cut flags with them.
    SidePaneResult m = r;
    m.left = !r.left;
    m.slot = MirrorSlot(r.slot) >= 0 ? MirrorSlot(r.slot) : r.slot;
    m.normal = {-r.normal.x, r.normal.y, r.normal.z};
    m.offset = r.offset;
    m.uMin = -r.uMax;
    m.uMax = -r.uMin;
    m.cutUMin = r.cutUMax;
    m.cutUMax = r.cutUMin;
    return m;
}

} // namespace rr::sim
