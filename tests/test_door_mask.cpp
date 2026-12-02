#include "test_framework.h"

#include <cmath>
#include <random>
#include <vector>

#include "simulation/door_mask.h"

using namespace rr::sim;

namespace {

// A pane 0.584 x 0.814 m whose glass has a curved corner cut off at +x, +y (the MAN Lion's Coach's sliding driver glass): glass where
// the point lies outside a circle of 0.25 m about that corner's inner centre... simply: no glass within the corner's triangle.
bool Glass(double x, double y, double hx, double hy) { return !(x > hx - 0.20 && y > hy - 0.20 && (x - (hx - 0.20)) + (y - (hy - 0.20)) > 0.20); }

std::vector<float> Snapshot(std::mt19937& rng, double hx, double hy, int live, int texels, bool masked = true) {
    std::uniform_real_distribution<double> ux(-hx, hx), uy(-hy, hy);
    std::vector<float> t(static_cast<size_t>(texels) * 4, 0.0f);
    for (int i = 0; i < texels; ++i) {
        if (i < live) {
            double x, y;
            do {
                x = ux(rng);
                y = uy(rng);
            } while (masked && !Glass(x, y, hx, hy));
            t[static_cast<size_t>(i) * 4] = static_cast<float>(x);
            t[static_cast<size_t>(i) * 4 + 1] = static_cast<float>(y);
        } else {
            t[static_cast<size_t>(i) * 4] = 65504.0f; // dead
        }
    }
    return t;
}

} // namespace

RR_TEST(DoorMask_LearnsTheCurvedCornerFromTheDrops) {
    const double hx = 0.292, hy = 0.407;
    DoorMaskGrid g;
    g.Reset(hx, hy);
    std::mt19937 rng(11);
    for (int s = 0; s < DoorMaskGrid::kSnapshots; ++s) {
        RR_CHECK(!g.Ready());
        const std::vector<float> t = Snapshot(rng, hx, hy, 4900, 16384);
        RR_CHECK(g.Add(t.data(), 16384));
    }
    RR_CHECK(g.Ready());
    const std::vector<std::uint8_t> m = g.Build();
    int wrong = 0, cells = 0;
    for (int y = 0; y < g.Height(); ++y)
        for (int x = 0; x < g.Width(); ++x) {
            // the cell's middle, and whether it lies well inside the glass or well inside the cut corner (a cell off the edge)
            const double px = -hx + (x + 0.5) * DoorMaskGrid::kCell, py = hy - (y + 0.5) * DoorMaskGrid::kCell;
            if (std::fabs(px) > hx - 0.01 || std::fabs(py) > hy - 0.01) continue; // the pane's partial edge cells
            const bool in = Glass(px, py, hx, hy);
            bool nearEdge = false;
            for (const double dx : {-0.03, 0.0, 0.03})
                for (const double dy : {-0.03, 0.0, 0.03}) nearEdge = nearEdge || Glass(px + dx, py + dy, hx, hy) != in;
            if (nearEdge) continue;
            ++cells;
            wrong += (m[static_cast<size_t>(y) * g.Width() + x] != 0) != in ? 1 : 0;
        }
    RR_CHECK(cells > 800);
    RR_CHECK(wrong == 0);
    // the corner's cells are no glass: the top row's +x end
    RR_CHECK(m[static_cast<size_t>(1) * g.Width() + g.Width() - 2] == 0);
    RR_CHECK(m[static_cast<size_t>(g.Height() - 2) * g.Width() + g.Width() - 2] == 255);
}

RR_TEST(DoorMask_NoRainAndOtherTexturesGiveNoMask) {
    DoorMaskGrid g;
    g.Reset(0.292, 0.407);
    std::mt19937 rng(3);
    // no rain in the game: a handful of drops - never ready, never failed
    for (int s = 0; s < 40; ++s) {
        const std::vector<float> t = Snapshot(rng, 0.292, 0.407, 40, 16384);
        RR_CHECK(g.Add(t.data(), 16384));
    }
    RR_CHECK(!g.Ready());
    RR_CHECK(!g.Failed());
    // texels that are no drop places on this pane (another pane's, twice its size): failed for good
    const std::vector<float> other = Snapshot(rng, 0.9, 0.9, 5000, 16384, false);
    RR_CHECK(!g.Add(other.data(), 16384));
    RR_CHECK(g.Failed());
    RR_CHECK(!g.Ready());
}

// Sparse drops (a moderate rain on another bus: a third of the cells saw no drop in 8 snapshots): the mask built at kSnapshots and
// refined to kMaxSnapshots has no holes and no steps well inside the glass, and still cuts the corner off.
RR_TEST(DoorMask_SparseDropsGiveAWholeMask) {
    const double hx = 0.292, hy = 0.407;
    DoorMaskGrid g;
    g.Reset(hx, hy);
    std::mt19937 rng(23);
    std::vector<std::uint8_t> m;
    for (int s = 0; s < DoorMaskGrid::kMaxSnapshots; ++s) {
        const std::vector<float> t = Snapshot(rng, hx, hy, 400, 16384);
        RR_CHECK(g.Add(t.data(), 16384));
        if (g.Ready() && (g.Snapshots() == DoorMaskGrid::kSnapshots || !g.Refining())) {
            m = g.Build();
            g.Commit(m);
        }
    }
    RR_CHECK(!g.Refining());
    RR_CHECK(!m.empty());
    if (m.empty()) return;
    int wrong = 0, cells = 0;
    for (int y = 0; y < g.Height(); ++y)
        for (int x = 0; x < g.Width(); ++x) {
            const double px = -hx + (x + 0.5) * DoorMaskGrid::kCell, py = hy - (y + 0.5) * DoorMaskGrid::kCell;
            if (std::fabs(px) > hx - 0.03 || std::fabs(py) > hy - 0.03) continue;
            const bool in = Glass(px, py, hx, hy);
            bool nearEdge = false;
            for (const double dx : {-0.05, 0.0, 0.05})
                for (const double dy : {-0.05, 0.0, 0.05}) nearEdge = nearEdge || Glass(px + dx, py + dy, hx, hy) != in;
            if (nearEdge) continue;
            ++cells;
            wrong += (m[static_cast<size_t>(y) * g.Width() + x] != 0) != in ? 1 : 0;
        }
    RR_CHECK(cells > 600);
    RR_CHECK_EQ(wrong, 0);
}

RR_TEST(DoorMask_SmoothedEdgeFollowsTheSlantNotTheSteps) {
    // A sliding glass's top slanted at 1 cell in 3 (the cells a staircase of steps a cell high): the 0.5 line of the smoothed mask,
    // read along each column of texels, lies within a third of a cell of the slanted line itself - not on the steps.
    const int w = 24, h = 16, scale = 4;
    std::vector<std::uint8_t> cells(static_cast<size_t>(w) * h);
    auto edgeAt = [](double x) { return 4.0 + x / 3.0; }; // the glass below this row (cell units, from the top)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) cells[static_cast<size_t>(y) * w + x] = (y + 0.5) > edgeAt(x + 0.5) ? 255 : 0;
    const std::vector<std::uint8_t> s = SmoothMask(cells, w, h, scale, 0.75);
    RR_CHECK_EQ(s.size(), static_cast<size_t>(w * scale) * (h * scale));
    double worst = 0.0;
    for (int fx = 2 * scale; fx < (w - 2) * scale; ++fx) {
        // the first texel down the column at 0.5 or more, interpolated
        double at = -1.0;
        for (int fy = 1; fy < h * scale && at < 0.0; ++fy) {
            const double a = s[static_cast<size_t>(fy - 1) * w * scale + fx] / 255.0, b = s[static_cast<size_t>(fy) * w * scale + fx] / 255.0;
            if (a < 0.5 && b >= 0.5) at = (fy - 1 + 0.5 + (0.5 - a) / std::max(b - a, 1e-9)) / scale;
        }
        RR_CHECK(at > 0.0);
        worst = std::max(worst, std::fabs(at - edgeAt((fx + 0.5) / scale)));
    }
    RR_CHECK(worst < 0.34);
}
