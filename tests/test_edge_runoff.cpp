#include "test_framework.h"

// The water that runs off the windshield's edges (src/simulation/edge_runoff.*): which edge feeds which window, the strip it is laid
// as, the rows a lowered window leaves, the book of every nanolitre, and the solver's own split of the outflow by edge (the CPU
// reference, which the GPU's ledger words 22-27 mirror). The two panes' ledgers close if the windshield's out = laid + lost + waiting
// here and the window's deposit is what the strip laid (the GPU side is checked by rain_lab, tools/rain_lab/scripts/sheet_mass.py).

#include "simulation/edge_runoff.h"
#include "simulation/glass_calibration.h"
#include "simulation/sheet_reference.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

using namespace rr;
using namespace rr::sim;

namespace {

// A door window of the High preset: 1.0 x 0.78 m on a 220 x 172 sheet.
EdgeWindow DoorWindow() {
    EdgeWindow w;
    w.active = true;
    w.sheetOk = true;
    w.cellsW = 220;
    w.cellsH = 172;
    w.width = 1.0;
    w.height = 0.78;
    return w;
}

// The windshield's bottom 1.05 m up the cabin at 20 deg of rake; the window's plane starts 0.95 m up, upright.
EdgeGeometry Geometry() {
    EdgeGeometry g;
    g.windshieldBottomCabinY = 1.05;
    g.windshieldCosRake = std::cos(20.0 * 3.14159265358979 / 180.0);
    g.windowOriginY = 0.95;
    g.windowUpY = 1.0;
    return g;
}

// The kernel's test: cells whose centre (float, as sheet.hlsl CellToGlass computes it) lies in the rectangle (DepositAt), and those
// among them at or below the lowered window's top edge (S.control.y; none cut when the window is closed).
int CellsTheKernelLays(const EdgeStrip& s, const EdgeWindow& w) {
    const float top = w.drop > 0.0 ? static_cast<float>(w.height - 0.03 - w.drop) : 1000.0f;
    int n = 0;
    for (int ty = 0; ty < w.cellsH; ++ty)
        for (int tx = 0; tx < w.cellsW; ++tx) {
            const float gx = ((static_cast<float>(tx) + 0.5f) / static_cast<float>(w.cellsW) - 0.5f) * static_cast<float>(w.width);
            const float gy = (1.0f - (static_cast<float>(ty) + 0.5f) / static_cast<float>(w.cellsH)) * static_cast<float>(w.height);
            if (gy > top) continue;
            if (gx >= static_cast<float>(s.u0) && gx <= static_cast<float>(s.u1) && gy >= static_cast<float>(s.v0) && gy <= static_cast<float>(s.v1)) ++n;
        }
    return n;
}

} // namespace

RR_TEST(EdgeRunoff_EachEdgeHasItsWindow) {
    RR_CHECK_EQ(EdgeWindowSlot(GlassEdge::Left), static_cast<int>(kLeftWindow));
    RR_CHECK_EQ(EdgeWindowSlot(GlassEdge::Right), static_cast<int>(kRightWindow));
    RR_CHECK_EQ(EdgeWindowSlot(GlassEdge::Top), -1);    // over the roof
    RR_CHECK_EQ(EdgeWindowSlot(GlassEdge::Bottom), -1); // onto the cowl
    // The left edge's water makes a strip on the left window's front (+x) edge, the right edge's on the right window's (-x) edge.
    const EdgeWindow w = DoorWindow();
    const EdgeStrip left = PlanEdgeStrip(GlassEdge::Left, 2.0e5, 0.5, Geometry(), w);
    const EdgeStrip right = PlanEdgeStrip(GlassEdge::Right, 2.0e5, 0.5, Geometry(), w);
    RR_CHECK(left.lays && right.lays);
    RR_CHECK(left.u1 > 0.49 && left.u0 > 0.3);   // at the +x end
    RR_CHECK(right.u0 < -0.49 && right.u1 < -0.3); // at the -x end
    RR_CHECK_NEAR(left.u1, -right.u0, 1e-9);       // mirror images
    // Top and bottom edges feed no window, whatever is asked.
    RR_CHECK(!PlanEdgeStrip(GlassEdge::Top, 2.0e5, 0.5, Geometry(), w).lays);
    RR_CHECK(!PlanEdgeStrip(GlassEdge::Bottom, 2.0e5, 0.5, Geometry(), w).lays);
    // The book: the top and bottom edges' water is lost at once, and the left's reaches a window.
    EdgeRunoff book;
    book.Add(GlassEdge::Left, 5.0e4, 5.0e4 * 60.0);
    book.Add(GlassEdge::Top, 3.0e4);
    book.Add(GlassEdge::Bottom, 7.0e4);
    RR_CHECK(!book.Deliver(GlassEdge::Top, Geometry(), w, 1.0, 0.5).lays);
    RR_CHECK(!book.Deliver(GlassEdge::Bottom, Geometry(), w, 1.0, 0.5).lays);
    RR_CHECK_NEAR(book.Lost(GlassEdge::Top), 3.0e4, 1e-9);
    RR_CHECK_NEAR(book.Lost(GlassEdge::Bottom), 7.0e4, 1e-9);
    const EdgeStrip s = book.Deliver(GlassEdge::Left, Geometry(), w, 1.0, 0.5);
    RR_CHECK(s.lays);
    RR_CHECK_NEAR(book.Laid(GlassEdge::Left) + book.Lost(GlassEdge::Left), 5.0e4, 1e-6);
    RR_CHECK_NEAR(book.Balance(), 0.0, 1e-6);
}

RR_TEST(EdgeRunoff_StripHoldsExactlyItsCellsAndVolume) {
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    int worstCount = 0;
    double worstVolume = 0.0;
    for (int k = 0; k < 300; ++k) {
        EdgeWindow w = DoorWindow();
        w.cellsW = 100 + static_cast<int>(uni(rng) * 200.0);
        w.cellsH = 80 + static_cast<int>(uni(rng) * 150.0);
        w.width = 0.7 + 0.5 * uni(rng);
        w.height = 0.6 + 0.4 * uni(rng);
        if (k % 3 == 1) w.drop = 0.5 * w.height * uni(rng); // lowered
        const GlassEdge edge = (k % 2) ? GlassEdge::Left : GlassEdge::Right;
        const double volume = std::pow(10.0, 4.0 + 4.0 * uni(rng)); // 10 uL .. 100 mL
        const EdgeStrip s = PlanEdgeStrip(edge, volume, uni(rng), Geometry(), w);
        if (!s.lays) continue;
        const int counted = CellsTheKernelLays(s, w);
        worstCount = std::max(worstCount, std::abs(counted - s.cellsX * s.cellsY));
        // What the kernel lays: depth x cells x cell area (nL) is what the strip says it holds, and with the cells that were cut
        // (above a lowered window's glass, or off it) the rest of the volume is booked as lost.
        const double cellM2 = w.width / w.cellsW * w.height / w.cellsH;
        const double laid = s.depthMm * 1e-3 * counted * cellM2 * 1e12;
        worstVolume = std::max(worstVolume, std::fabs(laid - s.layNl) / std::max(volume, 1.0));
        RR_CHECK_NEAR(s.layNl + s.lostNl, volume, 1e-6 * volume);
        RR_CHECK(s.layNl > 0.0 && s.lostNl >= -1e-6);
    }
    std::printf("    300 strips: the kernel's cell count differs from the strip's by at most %d, its volume by %.1e of the water\n", worstCount, worstVolume);
    RR_CHECK_EQ(worstCount, 0);
    RR_CHECK(worstVolume < 1e-9);
}

RR_TEST(EdgeRunoff_HeightFollowsTheGeometry) {
    const EdgeWindow w = DoorWindow();
    auto centreRow = [&](double meanHeight, const EdgeGeometry& g) {
        const EdgeStrip s = PlanEdgeStrip(GlassEdge::Left, 1.0e5, meanHeight, g, w);
        return 0.5 * (s.v0 + s.v1); // m up the window
    };
    // Higher up the windshield: higher on the window, by cos(rake) of the windshield's height (the same mapping as the drops' runoff).
    const EdgeGeometry g = Geometry();
    const double low = centreRow(0.1, g), high = centreRow(0.5, g); // (both inside the window: 0.5 m up the windshield is 0.78 m up it)
    RR_CHECK(high > low);
    const double expected = 0.4 * g.windshieldCosRake; // the rise of the water's height on the windshield, mapped
    RR_CHECK_NEAR(high - low, expected, 2.0 * w.height / w.cellsH); // to a cell
    // A cabin whose window sits higher puts the same water lower on it.
    EdgeGeometry g2 = g;
    g2.windowOriginY += 0.1;
    RR_CHECK_NEAR(centreRow(0.3, g) - centreRow(0.3, g2), 0.1, 2.0 * w.height / w.cellsH);
    // A steeper windshield (more rake) lifts the same height less.
    EdgeGeometry g3 = g;
    g3.windshieldCosRake = std::cos(45.0 * 3.14159265358979 / 180.0);
    RR_CHECK(centreRow(0.5, g3) < centreRow(0.5, g));
}

RR_TEST(EdgeRunoff_LoweredMissingAndSheetlessWindows) {
    EdgeRunoff book;
    const EdgeGeometry g = Geometry();
    // A lowered window: only the glass is laid on. Water that left at 0.1 m up the window lands on a window lowered by 0.5 m of its
    // 0.78 m: the glass's top edge is 0.25 m up.
    EdgeWindow low = DoorWindow();
    low.drop = 0.5;
    book.Add(GlassEdge::Left, 4.0e5, 4.0e5 * 20.0); // mean 20 cm up the windshield: 0.20 x cos20 + 1.05 - 0.95 = 0.29 m up the window
    EdgeStrip s = book.Deliver(GlassEdge::Left, g, low, 1.0, 0.5);
    RR_CHECK(s.lays);
    RR_CHECK(s.v1 <= 0.78 - 0.03 - 0.5 + 1e-9); // nothing above the glass's top edge
    RR_CHECK(s.layNl < 4.0e5 && s.lostNl > 0.0); // the rows above the glass took their share with them
    RR_CHECK_NEAR(s.layNl + s.lostNl, 4.0e5, 1e-6);
    // Water that leaves above a lowered window's glass is all lost.
    book.Add(GlassEdge::Left, 2.0e5, 2.0e5 * 90.0);
    s = book.Deliver(GlassEdge::Left, g, low, 1.0, 0.5);
    RR_CHECK(!s.lays);
    RR_CHECK_NEAR(book.Waiting(GlassEdge::Left), 0.0, 1e-9);
    // A window that does not run, or has no sheet, takes none of it: booked as lost, and nothing waits for it.
    EdgeWindow none;
    book.Add(GlassEdge::Right, 3.0e5, 3.0e5 * 50.0);
    RR_CHECK(!book.Deliver(GlassEdge::Right, g, none, 1.0, 0.5).lays);
    EdgeWindow noSheet = DoorWindow();
    noSheet.sheetOk = false;
    book.Add(GlassEdge::Right, 3.0e5, 3.0e5 * 50.0);
    RR_CHECK(!book.Deliver(GlassEdge::Right, g, noSheet, 1.0, 0.5).lays);
    RR_CHECK_NEAR(book.Lost(GlassEdge::Right), 6.0e5, 1e-6);
    RR_CHECK_NEAR(book.Balance(), 0.0, 1e-6);
}

RR_TEST(EdgeRunoff_WaitsForTenMicrolitresThenLays) {
    EdgeRunoff book;
    const EdgeWindow w = DoorWindow();
    int laidFrames = 0, frames = 0;
    double laid = 0.0;
    // A trickle of 0.5 uL a frame (500 nL), read from the ledger: laid in chunks of at least 10 uL, a delivery a frame at most.
    for (int f = 0; f < 100; ++f) {
        book.Add(GlassEdge::Left, 500.0, 500.0 * 40.0);
        const EdgeStrip s = book.Deliver(GlassEdge::Left, Geometry(), w, 1.0, 0.5);
        ++frames;
        if (s.lays) {
            ++laidFrames;
            laid += s.layNl;
            RR_CHECK(s.layNl >= kEdgeMinNl - 1.0);
        }
    }
    std::printf("    100 frames of 0.5 uL: %d deliveries, %.1f uL laid, %.1f uL waiting\n", laidFrames, laid * 1e-3, book.Waiting(GlassEdge::Left) * 1e-3);
    RR_CHECK(laidFrames == 5 && frames == 100); // 10 uL = 20 frames
    RR_CHECK(book.Waiting(GlassEdge::Left) < kEdgeMinNl);
    RR_CHECK_NEAR(book.Balance(), 0.0, 1e-6);
}

RR_TEST(EdgeRunoff_DeepWaterWidensTheStrip) {
    const EdgeWindow w = DoorWindow();
    const EdgeStrip small = PlanEdgeStrip(GlassEdge::Left, 5.0e4, 0.4, Geometry(), w);
    const EdgeStrip big = PlanEdgeStrip(GlassEdge::Left, 5.0e7, 0.4, Geometry(), w); // 50 mL
    RR_CHECK(small.lays && big.lays);
    RR_CHECK(big.cellsX * big.cellsY > small.cellsX * small.cellsY);
    RR_CHECK(big.depthMm <= kEdgeMaxMm + 1e-9 || big.cellsX >= w.cellsW / 2); // deep only when the window's half is full
    RR_CHECK(small.depthMm < kEdgeMaxMm);
    std::printf("    50 uL: %d x %d cells %.4f mm; 50 mL: %d x %d cells %.3f mm\n", small.cellsX, small.cellsY, small.depthMm, big.cellsX, big.cellsY, big.depthMm);
}

RR_TEST(EdgeRunoff_BookClosesAndClears) {
    std::mt19937 rng(21);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    EdgeRunoff book;
    EdgeWindow w = DoorWindow();
    for (int f = 0; f < 5000; ++f) {
        for (int e = 0; e < 4; ++e)
            if (uni(rng) < 0.3) book.Add(static_cast<GlassEdge>(e), std::pow(10.0, 2.0 + 4.0 * uni(rng)), e < 2 ? 40.0 * uni(rng) * 1e4 : 0.0);
        w.drop = (f / 400) % 3 == 1 ? 0.45 : 0.0;
        w.active = (f / 700) % 4 != 3;
        w.sheetOk = (f / 1100) % 5 != 4;
        for (int e = 0; e < 4; ++e) book.Deliver(static_cast<GlassEdge>(e), Geometry(), w, 1.0, 0.5);
        if (f == 3000) book.Clear(); // a truck switch
    }
    double in = 0.0, laid = 0.0, lost = 0.0;
    for (int e = 0; e < 4; ++e) {
        in += book.Read(static_cast<GlassEdge>(e));
        laid += book.Laid(static_cast<GlassEdge>(e));
        lost += book.Lost(static_cast<GlassEdge>(e));
    }
    std::printf("    5000 frames: read %.1f uL, laid %.1f, lost %.1f, cleared %.1f, balance %+.2e nL\n", in * 1e-3, laid * 1e-3, lost * 1e-3,
                book.Cleared() * 1e-3, book.Balance());
    RR_CHECK(laid > 0.0 && lost > 0.0 && book.Cleared() > 0.0);
    RR_CHECK(std::fabs(book.Balance()) <= 1e-9 * in);
}

// The solver's outflow by edge (the CPU reference; the GPU's CSSheetStep books the same, words 22-27): water driven toward an edge
// leaves over that one, the four add to the total, and the height moment gives the mean height it left at.
RR_TEST(EdgeRunoff_SolverSplitsTheOutflowByEdge) {
    struct Case {
        const char* name;
        float gx, gy;
        int edge; // 0 left, 1 right, 2 top, 3 bottom
    };
    const Case cases[] = {{"left", -9.0f, 0.0f, 0}, {"right", 9.0f, 0.0f, 1}, {"top", 0.0f, 9.0f, 2}, {"bottom", 0.0f, -9.0f, 3}};
    for (const Case& c : cases) {
        sim::SheetRefConfig cfg;
        cfg.nx = 48;
        cfg.ny = 48;
        cfg.pinMap = false;
        cfg.gate = false;
        cfg.retract = false;
        sim::SheetReference s(cfg);
        // A 0.3 mm layer over the middle third, near mid height.
        for (int j = 16; j < 32; ++j)
            for (int i = 16; i < 32; ++i) s.Depth()[s.Index(i, j)] = 0.3e-3f;
        s.SetGravity(hlsl::float2(c.gx, c.gy), 3.3552f);
        s.SetShear(hlsl::float2(0.0f, 0.0f));
        s.ResetLedger();
        for (int k = 0; k < 240; ++k) s.Frame(1.0f / 60.0f);
        const auto& l = s.Ledger();
        const double edges[4] = {l.outLeft, l.outRight, l.outTop, l.outBottom};
        const double sum = edges[0] + edges[1] + edges[2] + edges[3];
        std::printf("    toward the %s: left %.2f right %.2f top %.2f bottom %.2f uL, out %.2f uL\n", c.name, edges[0] * 1e9, edges[1] * 1e9, edges[2] * 1e9,
                    edges[3] * 1e9, l.out * 1e9);
        RR_CHECK_NEAR(sum, l.out, 1e-9 * std::max(std::fabs(l.out), 1e-12));
        RR_CHECK(edges[c.edge] > 0.5 * l.out && l.out > 1e-9); // more than 1 uL leaves, mostly over the edge it was driven to
        for (int e = 0; e < 4; ++e)
            if (e != c.edge) RR_CHECK(edges[e] < 0.05 * edges[c.edge] + 1e-15);
        RR_CHECK(std::fabs(s.Balance()) <= 1e-6 * (s.Initial() + l.deposited));
        if (c.edge == 0 || c.edge == 1) { // the mean height it left at: the rows it ran along, near mid-glass
            const double moment = c.edge == 0 ? l.outLeftMoment : l.outRightMoment;
            const double mean = moment / edges[c.edge];
            RR_CHECK(mean > 16 * cfg.dy && mean < 32 * cfg.dy);
        }
    }
}
