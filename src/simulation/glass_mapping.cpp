#include "simulation/glass_mapping.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

CameraModel MakeCamera(const Vec3& eye, const Euler& o, double tanX, double tanY) {
    CameraModel c;
    c.eye = eye;
    c.right = Rotate(o, {1.0, 0.0, 0.0});
    c.up = Rotate(o, {0.0, 1.0, 0.0});
    c.forward = Rotate(o, {0.0, 0.0, -1.0});
    c.tanHalfFovX = tanX;
    c.tanHalfFovY = tanY;
    return c;
}

GlassPlane MakeWindshield(const Vec3& eye, double distance, double rakeDeg, double bottomRelEye, double centreX, double width, double height) {
    GlassPlane g;
    g.basis = MakeWindshieldBasis(rakeDeg);
    g.width = width;
    g.height = height;
    // The plane crosses the eye height `distance` metres in front of the eye; walk down the glass to the bottom edge.
    const Vec3 atEyeHeight = eye + Vec3{centreX, 0.0, -distance};
    const double s = bottomRelEye / std::max(0.05, g.basis.v.y);
    g.origin = atEyeHeight + g.basis.v * s;
    return g;
}

Homography ScreenToGlass(const CameraModel& c, const GlassPlane& g) {
    Homography h;
    // View ray for X = (x, y, 1): r = A X with columns tanX*right, tanY*up, forward (eye-relative, cabin space).
    const Vec3 cols[3] = {c.right * c.tanHalfFovX, c.up * c.tanHalfFovY, c.forward};
    const Vec3 p0 = g.origin - c.eye;
    const Vec3& n = g.basis.n;
    const double nP0 = Dot(n, p0);
    const double p0u = Dot(p0, g.basis.u);
    const double p0v = Dot(p0, g.basis.v);
    for (int k = 0; k < 3; ++k) {
        const double ru = Dot(g.basis.u, cols[k]);
        const double rv = Dot(g.basis.v, cols[k]);
        const double rn = Dot(n, cols[k]);
        // u = s (r.u) - P0.u with s = (n.P0)/(n.r)  ->  u = [nP0 (u.r) - (P0.u)(n.r)] / (n.r)
        h.row[0][k] = nP0 * ru - p0u * rn;
        h.row[1][k] = nP0 * rv - p0v * rn;
        h.row[2][k] = rn;
    }
    h.nDotP0 = nP0;
    // The eye must be on the inner side of the glass (n points outward, so n.P0 > 0 means the plane is in front).
    h.valid = nP0 > 1e-4;
    return h;
}

bool MapNdcToGlass(const Homography& h, double x, double y, Vec2& uv, double& depth) {
    const double hx = h.row[0][0] * x + h.row[0][1] * y + h.row[0][2];
    const double hy = h.row[1][0] * x + h.row[1][1] * y + h.row[1][2];
    const double hz = h.row[2][0] * x + h.row[2][1] * y + h.row[2][2];
    if (!h.valid || hz <= 1e-9) return false;
    uv = {hx / hz, hy / hz};
    depth = h.nDotP0 / hz;
    return true;
}

bool ProjectGlassToNdc(const CameraModel& c, const GlassPlane& g, Vec2 uv, Vec2& ndc) {
    const Vec3 p = g.origin + g.basis.u * uv.x + g.basis.v * uv.y - c.eye;
    const double z = Dot(p, c.forward);
    if (z <= 1e-4) return false;
    ndc = {Dot(p, c.right) / (z * c.tanHalfFovX), Dot(p, c.up) / (z * c.tanHalfFovY)};
    return true;
}

} // namespace rr::sim
