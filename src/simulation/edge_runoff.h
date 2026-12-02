#pragma once
// The water that runs off the windshield's sides, and where it goes. The windshield's water sheet (shaders/sheet.hlsl) counts what
// leaves it over each edge in its ledger (common/sim_shared.hlsli kLedgerOut*): the left and right edge's water comes around the
// A-pillar onto the door window on that side, as the drops' runoff does (RainSystem::Impl, "runoff"); the top edge's is lost over the
// roof, the bottom edge's goes onto the cowl. The host reads the ledger two or more frames late, so the water reaches the window
// that much later. It lays on the window's sheet as a strip along the window's front edge (the pane's test deposit path, one rectangle
// of cells at one depth), at the height the water left the windshield at - mapped through the cabin, so it follows the truck's
// geometry: the windshield's rake, the cabin's height of the window's plane - and clipped to the glass that is there: a lowered
// window takes nothing above its glass's top edge, a missing window or one with no sheet takes nothing at all.
// Every nanolitre is booked: read = laid on a window + lost + cleared + waiting (tests/test_edge_runoff.cpp).
// No graphics: pure bookkeeping and geometry.

namespace rr::sim {

enum class GlassEdge : int { Left = 0, Right, Top, Bottom, Count };

// The PaneSlot (glass_calibration.h) of the door window an edge's water goes to: the left edge (the windshield's x < 0, as the drops'
// runoff counts it) to the left window, the right edge to the right one; -1 for the top (over the roof) and the bottom (onto the cowl).
int EdgeWindowSlot(GlassEdge edge);

// Water that waits for a window is laid once it holds this much (nL): a trickle would keep the window's solver running for nothing.
constexpr double kEdgeMinNl = 1.0e4; // 10 uL
// The strip it is laid on: this wide along the window (m) and this high up it (m), widened while it would be deeper than kEdgeMaxMm.
constexpr double kEdgeStripWidthM = 0.05;
constexpr double kEdgeStripHeightM = 0.16;
constexpr double kEdgeMaxMm = 0.5;

// How a height on the windshield maps to the window's glass: the windshield's bottom edge in the cabin (head height + the glass's
// bottom), its rake's cosine (a height along the glass rises by its cosine), the window plane's origin height and the vertical part of
// its up axis (the same mapping as the drops' runoff: cabinY = bottom + h cos(rake), v = (cabinY - origin) / max(0.5, up.y)).
struct EdgeGeometry {
    double windshieldBottomCabinY = 0.0;
    double windshieldCosRake = 1.0;
    double windowOriginY = 0.0;
    double windowUpY = 1.0;
};

// The door window as the host knows it.
struct EdgeWindow {
    bool active = false;  // the pane runs (its geometry is known and the setting allows it)
    bool sheetOk = false; // it has a water sheet
    int cellsW = 0, cellsH = 0;
    double width = 0.0, height = 0.0; // the pane (m)
    double drop = 0.0;                // how far the glass's top edge lies below the pane's top less its margin (m): the edge is at height -
                                      // kPaneMargin (window_reading.h) - drop; 0: closed, no cut
};

// One delivery: the rectangle of the window's glass (m, from its centre line and its bottom edge) that holds exactly the cells it
// lays on, and the depth it lays on each (mm). The rectangle's edges lie a quarter cell off the centres of its outermost cells, so
// the kernel (cell centre inside the rectangle) and the host count the same cells.
struct EdgeStrip {
    bool lays = false;
    double u0 = 0.0, v0 = 0.0, u1 = 0.0, v1 = 0.0;
    double depthMm = 0.0;
    int cellsX = 0, cellsY = 0;
    double layNl = 0.0;  // what the strip holds (cellsX x cellsY cells x depth)
    double lostNl = 0.0; // what was asked for and does not fit on the glass
};

// The strip for `volumeNl` of water that left the windshield over `edge` at the mean height `meanHeightM` (m up the windshield).
EdgeStrip PlanEdgeStrip(GlassEdge edge, double volumeNl, double meanHeightM, const EdgeGeometry& geo, const EdgeWindow& window);

// The host's book of the windshield's edge outflow, per edge: what was read, what waits for a window, what was laid and what was lost.
class EdgeRunoff {
public:
    // A reading of the windshield's ledger: the water over an edge (nL) and, for the left and right edge, its height moment (nL cm).
    void Add(GlassEdge edge, double nl, double momentNlCm = 0.0);
    double Waiting(GlassEdge edge) const { return waitNl_[static_cast<int>(edge)]; }
    // Mean height (m up the windshield) of the water that waits on an edge, clamped to the glass; `fallback` without a moment.
    double MeanHeightM(GlassEdge edge, double glassHeightM, double fallback) const;
    // Lay what waits on the edge's window, if it holds kEdgeMinNl: returns the strip (lays = false when nothing is laid this frame,
    // which includes water that waits for more). A window that cannot take water takes none: it is booked as lost. The top and
    // bottom edges' water is booked as lost at once (over the roof, onto the cowl).
    EdgeStrip Deliver(GlassEdge edge, const EdgeGeometry& geo, const EdgeWindow& window, double glassHeightM, double fallbackHeightM);
    // The water was cleared (a truck switch, a teleport): what waits is gone.
    void Clear();

    double Read(GlassEdge e) const { return inNl_[static_cast<int>(e)]; } // since the start (nL)
    double Laid(GlassEdge e) const { return laidNl_[static_cast<int>(e)]; }
    double Lost(GlassEdge e) const { return lostNl_[static_cast<int>(e)]; }
    double Cleared() const { return clearedNl_; }
    // Read - laid - lost - cleared - waiting, over every edge: 0 up to rounding.
    double Balance() const;

private:
    double inNl_[4] = {}, waitNl_[4] = {}, laidNl_[4] = {}, lostNl_[4] = {};
    double waitMomentNlCm_[2] = {};
    double clearedNl_ = 0.0;
};

} // namespace rr::sim
