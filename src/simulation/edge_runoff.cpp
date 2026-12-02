#include "simulation/edge_runoff.h"

#include <algorithm>
#include <cmath>

#include "simulation/glass_calibration.h"
#include "simulation/window_reading.h"

namespace rr::sim {

int EdgeWindowSlot(GlassEdge edge) {
    switch (edge) {
    case GlassEdge::Left: return kLeftWindow;
    case GlassEdge::Right: return kRightWindow;
    default: return -1;
    }
}

EdgeStrip PlanEdgeStrip(GlassEdge edge, double volumeNl, double meanHeightM, const EdgeGeometry& geo, const EdgeWindow& window) {
    EdgeStrip s;
    if (EdgeWindowSlot(edge) < 0 || volumeNl <= 0.0) return s;
    s.lostNl = volumeNl;
    if (!window.active || !window.sheetOk || window.cellsW < 1 || window.cellsH < 1 || window.width <= 0.0 || window.height <= 0.0) return s;
    const double dx = window.width / window.cellsW, dy = window.height / window.cellsH;
    const double area = dx * dy; // m^2
    // The strip's size in cells: the wanted width and height, grown while it would be deeper than the cap (rows first, then columns
    // up to half the window).
    int nx = std::clamp(static_cast<int>(std::lround(kEdgeStripWidthM / dx)), 1, window.cellsW);
    int ny = std::clamp(static_cast<int>(std::lround(kEdgeStripHeightM / dy)), 1, window.cellsH);
    const double volumeM3 = volumeNl * 1e-12;
    auto depthMm = [&] { return volumeM3 / (static_cast<double>(nx) * ny * area) * 1000.0; };
    while (depthMm() > kEdgeMaxMm && ny < window.cellsH) ++ny;
    while (depthMm() > kEdgeMaxMm && nx < std::max(1, window.cellsW / 2)) ++nx;
    // Along the window: against the front edge. The left window's front is at +x (the glass's u points forward there), the right's at -x.
    const bool front = edge == GlassEdge::Left; // front edge at +x
    const int i0 = front ? window.cellsW - nx : 0, i1 = front ? window.cellsW - 1 : nx - 1;
    // Up the window: centred on the height the water left at, through the cabin; rows from the bottom.
    const double cabinY = geo.windshieldBottomCabinY + meanHeightM * geo.windshieldCosRake;
    const double y = (cabinY - geo.windowOriginY) / std::max(0.5, geo.windowUpY);
    const int rowCentre = static_cast<int>(std::floor(y / dy));
    const int wantLo = rowCentre - ny / 2, wantHi = wantLo + ny - 1;
    // The rows of glass there is: a lowered window's top edge is height - kPaneMargin - drop (the kernel lays nothing above it).
    int rowMax = window.cellsH - 1;
    if (window.drop > 0.0) {
        const double top = window.height - kPaneMargin - window.drop;
        rowMax = std::min(rowMax, static_cast<int>(std::floor((top - 0.25 * dy) / dy - 0.5 + 1e-9)));
    }
    const int lo = std::max(wantLo, 0), hi = std::min(wantHi, rowMax);
    if (hi < lo) return s; // none of the strip is on glass: all lost
    const int rows = hi - lo + 1;
    s.cellsX = nx;
    s.cellsY = rows;
    s.depthMm = depthMm(); // the depth the whole strip would have: the rows that are not on glass take their share with them
    s.layNl = s.depthMm * 1e-3 * static_cast<double>(nx) * rows * area * 1e12;
    s.lostNl = volumeNl - s.layNl;
    auto xc = [&](int i) { return ((i + 0.5) / window.cellsW - 0.5) * window.width; };
    auto yc = [&](int j) { return (j + 0.5) * dy; };
    s.u0 = xc(i0) - 0.25 * dx;
    s.u1 = xc(i1) + 0.25 * dx;
    s.v0 = yc(lo) - 0.25 * dy;
    s.v1 = yc(hi) + 0.25 * dy;
    s.lays = true;
    return s;
}

void EdgeRunoff::Add(GlassEdge edge, double nl, double momentNlCm) {
    const int e = static_cast<int>(edge);
    if (e < 0 || e >= 4 || nl <= 0.0) return;
    inNl_[e] += nl;
    waitNl_[e] += nl;
    if (e < 2) waitMomentNlCm_[e] += std::max(momentNlCm, 0.0);
}

double EdgeRunoff::MeanHeightM(GlassEdge edge, double glassHeightM, double fallback) const {
    const int e = static_cast<int>(edge);
    if (e >= 2 || waitNl_[e] <= 0.0 || waitMomentNlCm_[e] <= 0.0) return fallback;
    return std::clamp(waitMomentNlCm_[e] / waitNl_[e] * 0.01, 0.0, glassHeightM);
}

EdgeStrip EdgeRunoff::Deliver(GlassEdge edge, const EdgeGeometry& geo, const EdgeWindow& window, double glassHeightM, double fallbackHeightM) {
    const int e = static_cast<int>(edge);
    EdgeStrip none;
    if (e < 0 || e >= 4 || waitNl_[e] <= 0.0) return none;
    if (EdgeWindowSlot(edge) < 0) { // over the roof, onto the cowl
        lostNl_[e] += waitNl_[e];
        waitNl_[e] = 0.0;
        return none;
    }
    if (!window.active || !window.sheetOk) { // no window to take it
        lostNl_[e] += waitNl_[e];
        waitNl_[e] = 0.0;
        waitMomentNlCm_[e] = 0.0;
        return none;
    }
    if (waitNl_[e] < kEdgeMinNl) return none; // waits for more
    const double height = MeanHeightM(edge, glassHeightM, fallbackHeightM);
    const EdgeStrip s = PlanEdgeStrip(edge, waitNl_[e], height, geo, window);
    if (!s.lays) { // the strip is not on glass at all (or the window has no cells): lost
        lostNl_[e] += waitNl_[e];
    } else {
        laidNl_[e] += s.layNl;
        lostNl_[e] += s.lostNl;
    }
    waitNl_[e] = 0.0;
    waitMomentNlCm_[e] = 0.0;
    return s;
}

void EdgeRunoff::Clear() {
    for (int e = 0; e < 4; ++e) {
        clearedNl_ += waitNl_[e];
        waitNl_[e] = 0.0;
    }
    waitMomentNlCm_[0] = waitMomentNlCm_[1] = 0.0;
}

double EdgeRunoff::Balance() const {
    double b = -clearedNl_;
    for (int e = 0; e < 4; ++e) b += inNl_[e] - laidNl_[e] - lostNl_[e] - waitNl_[e];
    return b;
}

} // namespace rr::sim
