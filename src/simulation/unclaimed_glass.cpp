#include "simulation/unclaimed_glass.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {
namespace {

double Percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    const size_t k = static_cast<size_t>(std::clamp(p, 0.0, 1.0) * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

} // namespace

bool PaneHolds(const HoldingPane& h, const Vec3& p) {
    const Vec3 d = p - h.plane.origin;
    if (std::fabs(Dot(d, h.plane.basis.n)) > h.reach) return false;
    const double u = Dot(d, h.plane.basis.u), v = Dot(d, h.plane.basis.v);
    return std::fabs(u) <= 0.5 * h.plane.width + h.margin && v >= -h.margin && v <= h.plane.height + h.top;
}

bool CellGlassPoint(const GlassFitInput& in, int i, Vec3& p) {
    if (!in.depth || !in.coverage) return false;
    const double z = in.depth[i];
    if (in.coverage[i] < 0.5f || !(z > 0.05) || z > in.maxDistance) return false;
    const int x = i % in.width, y = i / in.width;
    const double nx = in.ndcX ? in.ndcX[i] : (x + 0.5) / in.width * 2.0 - 1.0;
    const double ny = in.ndcY ? in.ndcY[i] : 1.0 - (y + 0.5) / in.height * 2.0;
    const CameraModel& c = in.camera;
    p = c.eye + (c.right * (nx * c.tanHalfFovX) + c.up * (ny * c.tanHalfFovY) + c.forward) * z;
    return true;
}

int UnclaimedCoverage(const GlassFitInput& in, const float* sceneDepth, const std::vector<HoldingPane>& panes, std::vector<float>& coverageOut) {
    const int cells = in.width * in.height;
    coverageOut.assign(static_cast<size_t>(std::max(cells, 0)), 0.0f);
    if (!sceneDepth || cells <= 0) return 0;
    int n = 0;
    for (int i = 0; i < cells; ++i) {
        Vec3 p;
        if (!CellGlassPoint(in, i, p)) continue;
        if (!(static_cast<double>(sceneDepth[i]) - static_cast<double>(in.depth[i]) > kUnclaimedBehind)) continue; // (the cabin, a dial behind it)
        bool held = false;
        for (const HoldingPane& h : panes)
            if (PaneHolds(h, p)) {
                held = true;
                break;
            }
        if (held) continue;
        coverageOut[static_cast<size_t>(i)] = in.coverage[i];
        ++n;
    }
    return n;
}

std::vector<UnclaimedCandidate> UnclaimedCandidates(const std::vector<GlassPane>& panes) {
    std::vector<UnclaimedCandidate> out;
    for (const GlassPane& p : panes) {
        if (p.kind == GlassPane::Kind::Windshield || p.normal.z < -0.5 || CabinOwnGlass(p)) continue;
        if (static_cast<int>(p.points.size()) < kUnclaimedMinCells) continue;
        const GlassBasis b = SideWindowBasis(p.normal);
        const Vec3 o = p.normal * p.offset;
        std::vector<double> us, vs;
        us.reserve(p.points.size());
        vs.reserve(p.points.size());
        for (const Vec3& q : p.points) {
            us.push_back(Dot(q - o, b.u));
            vs.push_back(Dot(q - o, b.v));
        }
        UnclaimedCandidate c;
        c.kind = p.kind;
        c.normal = p.normal;
        c.offset = p.offset;
        c.uMin = Percentile(us, 0.02);
        c.uMax = Percentile(us, 0.98);
        c.vMin = Percentile(vs, 0.02);
        c.vMax = Percentile(vs, 0.98);
        c.cells = static_cast<int>(p.points.size());
        c.spread = p.spread;
        const double w = c.uMax - c.uMin, h = c.vMax - c.vMin;
        if (std::min(w, h) < kUnclaimedMinSize || std::max(w, h) > kUnclaimedMaxSize) continue;
        out.push_back(c);
    }
    return out;
}

bool SamePlane(const UnclaimedCandidate& a, const UnclaimedCandidate& b) {
    return Dot(a.normal, b.normal) >= std::cos(kUnclaimedDeg * 3.14159265358979323846 / 180.0) && std::fabs(a.offset - b.offset) <= kUnclaimedOff;
}

bool RectsOverlap(const UnclaimedCandidate& a, const UnclaimedCandidate& b) {
    constexpr double kTouch = 0.05; // m: rectangles this close count as one glass seen in parts
    return a.uMin <= b.uMax + kTouch && b.uMin <= a.uMax + kTouch && a.vMin <= b.vMax + kTouch && b.vMin <= a.vMax + kTouch;
}

void UnclaimedTracker::Add(const std::vector<UnclaimedCandidate>& cs, double time, int view) {
    for (const UnclaimedCandidate& c : cs) {
        Track* hit = nullptr;
        for (Track& t : tracks_)
            if (SamePlane(t.c, c) && RectsOverlap(t.c, c)) {
                hit = &t;
                break;
            }
        if (!hit) {
            Track t;
            t.c = c;
            t.views = 1;
            t.firstAt = t.lastAt = time;
            t.lastView = view;
            tracks_.push_back(t);
            continue;
        }
        hit->c.uMin = std::min(hit->c.uMin, c.uMin);
        hit->c.uMax = std::max(hit->c.uMax, c.uMax);
        hit->c.vMin = std::min(hit->c.vMin, c.vMin);
        hit->c.vMax = std::max(hit->c.vMax, c.vMax);
        hit->c.cells = std::max(hit->c.cells, c.cells);
        if (view != hit->lastView) ++hit->views;
        hit->lastView = view;
        hit->lastAt = time;
    }
}

std::vector<UnclaimedTracker::Track*> UnclaimedTracker::Ready(double time) {
    std::vector<Track*> out;
    for (Track& t : tracks_)
        if (!t.taken && t.views >= kUnclaimedViews && t.lastAt - t.firstAt >= kUnclaimedSpan && time - t.lastAt < 5.0) out.push_back(&t);
    return out;
}

void UnclaimedTracker::Forget(double time, double after) {
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(), [&](const Track& t) { return !t.taken && time - t.lastAt > after; }), tracks_.end());
}

Vec3 CandidateMiddle(const UnclaimedCandidate& c) {
    const GlassBasis b = SideWindowBasis(c.normal);
    return c.normal * c.offset + b.u * (0.5 * (c.uMin + c.uMax)) + b.v * (0.5 * (c.vMin + c.vMax));
}

int FreeSlotFor(const UnclaimedCandidate& c, const Vec3& eye, const bool known[kPaneSlots]) {
    const Vec3& n = c.normal;
    if (n.z < -0.5) return -1; // (facing forward: the windshield's)
    if (n.y > 0.75) {
        // (up and back, behind the driver: a fastback's rear window, as FindGlassPanes tells it - the Mustang 1967's)
        if (n.z > 0.2 && CandidateMiddle(c).z - eye.z > 0.4) return known[kRearWindow] ? -1 : kRearWindow;
        return known[kRoofWindow] ? -1 : kRoofWindow;
    }
    if (std::fabs(n.x) >= 0.6 && std::fabs(n.z) < 0.6) {
        const bool left = n.x < 0.0;
        const int cab = left ? kLeftSleeperWindow : kRightSleeperWindow, lower = left ? kLowerLeftWindow : kLowerRightWindow;
        const bool behind = CandidateMiddle(c).z - eye.z > kBehindDriver;
        const int first = behind ? cab : lower, second = behind ? lower : cab;
        if (!known[first]) return first;
        if (!known[second]) return second;
        return -1;
    }
    if (n.z > 0.5) return known[kRearWindow] ? -1 : kRearWindow;
    return -1;
}

} // namespace rr::sim
