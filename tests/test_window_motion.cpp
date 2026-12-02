#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

#include "simulation/window_motion.h"
#include "simulation/window_reading.h"

using namespace rr::sim;

namespace {

// ---- The game's glass and the plugin's path to the water, frame by frame: the composite's profile of the glass (the sample rows'
// quantum, the modelled camera's error), its read-back two frames later (one in ten three), WindowGlassEdge, the tracker in
// capture order, the follower at OnPresent; the water drawn the next frame. The old path (rain_system.cpp before this change:
// a reading every 0.1 s of simulation time at most, the median of five, changes under 1 cm dropped, one remap per reading) runs on
// the same profiles for comparison.

// Per-frame lines of the new path when RR_WM_DUMP is set (a debugging aid).
bool Dump() {
    static const bool on = [] {
        char* v = nullptr;
        size_t n = 0;
        const bool set = _dupenv_s(&v, &n, "RR_WM_DUMP") == 0 && v != nullptr;
        std::free(v);
        return set;
    }();
    return on;
}

struct Hold {
    double t0, t1, speed; // a window key held: the glass moves at `speed` (m/s, + down) from t0 to t1 (motion clock)
};

struct Scenario {
    double fps = 55.0;
    double jitter = 0.1;                    // frame times +-10 %
    double paneH = 0.84;                    // the s141 right window's pane
    double bottomV = 1.0;                   // the pane's bottom in the cabin plane's v (m)
    double closedTop = 0.84 - kPaneMargin;  // the closed glass's top above the pane's bottom (m): the pane's margin below its top
    double travelMax = 0.84 - kPaneMargin;  // how far the glass goes down (m)
    double d0 = 0.0;                        // its travel at the start (m)
    std::vector<Hold> holds;                // in time order
    double duration = 6.0;
    double quantum = 0.0051;                // one sampled pixel row in 4 at ~780 px/m
    double white = 0.0015;                  // the edge's own noise per reading (m)
    double arSigma = 0.0, arHz = 1.0, arClip = 0.02; // the modelled camera's error while driving: AR(1), clipped at the log's max
    double wobble = 0.0, wobbleHz = 0.7;    // a slow sway of the reading with the view (m)
    double lostBelow = -1.0;                // no edge reading with the glass's top under this height (m above the bottom)
    std::vector<std::pair<double, double>> unseen;   // the window off screen: no profile (motion clock)
    std::vector<std::pair<double, double>> blind;    // the window on screen, its glass's edge not readable (profiles with no edge)
    std::vector<std::pair<double, double>> paused;   // the game paused (wall time): the clock stops, its profiles are dropped
    std::vector<std::pair<double, double>> outliers; // another view in these frames: the edge read 0.1 m above the bottom
    double hitchAt = -1.0, hitchS = 0.0;    // one frame that takes this long
    double growAt = -1.0, grow = 0.0;       // the pane grows down by `grow` (m) at this time: its bottom moves, the glass does not
    std::uint32_t seed = 1;
};

double Travel(const Scenario& s, double t) {
    double d = s.d0;
    for (const Hold& h : s.holds)
        if (t > h.t0) d = std::clamp(d + h.speed * (std::min(t, h.t1) - h.t0), 0.0, s.travelMax);
    return d;
}

bool In(const std::vector<std::pair<double, double>>& spans, double t) {
    return std::any_of(spans.begin(), spans.end(), [t](const auto& s) { return t >= s.first && t < s.second; });
}

struct Frame {
    double t = 0.0;      // motion clock at this OnPresent
    double dt = 0.0;
    double tDraw = 0.0;  // when the water simulated now is drawn (the next frame)
    double glass = 0.0;  // the glass's top when drawn (cabin v)
    double shown = 0.0;  // the water's glass top after this frame (cabin v)
    double prompt = 0.0; // the tracker's prompt top after this frame (cabin v), and how far above it the glass may stand (m)
    double reach = 0.0;
    double closedTop = 0.0; // the closed top as the tracker knows it (cabin v)
    bool lowered = false;   // the follower shows the glass down (the plugin's cut: not closed, over 2 cm of travel)
    double step = 0.0;   // its move this frame (m, + up the glass)
    double glassStep = 0.0;
    bool moving = false; // the glass moves when drawn
};

struct OldPath {
    double drop = 0.0, readings[5] = {}, at = -1.0, time = 0.0;
    int next = 0, count = 0;
};

// Runs the scenario through the new path (old = false) or the old one; frames as drawn.
std::vector<Frame> Run(const Scenario& s, WindowMotion* wm, bool old = false) {
    std::mt19937 rng(s.seed);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    std::normal_distribution<double> gauss(0.0, 1.0);
    struct Pending {
        int deliver;
        WindowSample sample;
        WindowProfile profile; // as the old composite counted it (no frame counter)
        double height;
    };
    std::vector<Pending> queue;
    std::vector<Frame> frames;
    std::vector<double> clocks;
    OldPath op;
    double clock = 0.0, wall = 0.0, ar = 0.0;
    const double frameS = 1.0 / s.fps;
    double oldShown = s.bottomV + s.closedTop - s.d0;
    double water = oldShown; // the new path's water (its glass top, cabin v)
    bool oldKnown = false;
    for (int k = 0; wall < s.duration + 1.0; ++k) {
        double dt = frameS * (1.0 + s.jitter * (2.0 * uni(rng) - 1.0));
        if (s.hitchAt >= 0.0 && clock < s.hitchAt && clock + dt >= s.hitchAt) dt += s.hitchS;
        wall += dt;
        const bool paused = In(s.paused, wall);
        const double dtClock = paused ? 0.0 : dt;
        clock += dtClock;
        if (s.arSigma > 0.0 && dtClock > 0.0) {
            const double a = std::exp(-2.0 * 3.14159265358979 * s.arHz * dtClock);
            ar = std::clamp(ar * a + s.arSigma * std::sqrt(1.0 - a * a) * gauss(rng), -s.arClip, s.arClip);
        }
        // The composite of this frame: the picture of the glass at this clock.
        const bool grown = s.growAt >= 0.0 && clock >= s.growAt;
        const double bottom = s.bottomV - (grown ? s.grow : 0.0), height = s.paneH + (grown ? s.grow : 0.0);
        if (!In(s.unseen, clock) && !paused) {
            const double topRel = s.bottomV + s.closedTop - Travel(s, clock) - bottom;
            const double closedRel = s.bottomV + s.closedTop - bottom;
            const double nz = s.white * gauss(rng) + ar + s.wobble * std::sin(2.0 * 3.14159265358979 * s.wobbleHz * clock);
            auto quantise = [&](double y) { return (std::floor(y / s.quantum) + 0.5) * s.quantum; };
            double eq = quantise(topRel + nz);
            const double cq = quantise(closedRel + nz);
            if (In(s.outliers, clock)) eq = 0.1;
            Pending p{k + (uni(rng) < 0.1 ? 3 : 2), {}, {}, height};
            WindowProfile prof = SyntheticWindowProfile(height, std::max(eq, 0.0), cq, 0, kWindowBands - 1, 1000);
            const WindowEdge edge = WindowGlassEdge(prof, height);
            p.sample.time = clock;
            p.sample.kind = edge.kind;
            p.sample.edgeV = edge.top + bottom;
            p.sample.frame = edge.frame;
            p.sample.paneBottomV = bottom;
            p.sample.paneTopV = bottom + height;
            p.sample.quantum = s.quantum;
            const bool noEdge = (s.lostBelow >= 0.0 && topRel < s.lostBelow) || In(s.blind, clock);
            if (noEdge) p.sample.kind = WindowEdgeKind::None;
            prof.frame.fill(0); // the old composite counted glass and openings only
            p.profile = prof;
            if (noEdge) p.profile = WindowProfile{};
            queue.push_back(p);
        }
        // OnPresent: the profiles read back this frame, in capture order.
        std::vector<Pending> ready;
        for (size_t i = 0; i < queue.size();)
            if (queue[i].deliver <= k) {
                ready.push_back(queue[i]);
                queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        std::sort(ready.begin(), ready.end(), [](const Pending& a, const Pending& b) { return a.sample.time < b.sample.time; });
        Frame f;
        f.t = clock;
        f.dt = dtClock;
        double before = old ? oldShown : water;
        if (!old) {
            const bool known = wm->Known();
            for (const Pending& p : ready) wm->Add(p.sample);
            // The water: placed with a fresh window's first readings, then moved by what the follower says - the followed glass top
            // itself may be re-based (a closed top learnt) without the water moving.
            const double move = wm->Advance(clock, dtClock);
            if (!known && wm->Known()) {
                water = wm->Shown();
                before = water;
            } else if (known) {
                water -= move;
            }
            // A closed window's water reaches the closed top the tracker knows: rain lands up to it (the plugin's spawn cut, the sheet's
            // top) and the frame hides anything above. Re-learning that top (more readings of the glass meeting the frame) moves no water
            // and no glass, so the water's top is where the tracker puts the closed top while the glass stays closed.
            if (wm->Known() && wm->Closed()) water = wm->Shown();
            f.shown = water;
            f.prompt = wm->Prompt();
            f.reach = wm->PromptReach();
            f.closedTop = wm->ClosedTop();
            f.lowered = wm->Known() && !wm->Closed() && wm->Travel() > 0.02;
            if (Dump())
                std::printf("      dump t %.4f dt %.4f glass %.4f shown %.4f water %.4f target %.4f state %d v %.3f tol %.4f ready %zu pstop %.3f sig %.4f "
                            "lat %.4f prompt %.4f reach %.4f\n",
                            clock, dtClock, s.bottomV + s.closedTop - Travel(s, clock), wm->Shown(), water, wm->Target(),
                            static_cast<int>(wm->Current()), wm->Speed(), wm->Tolerance(), ready.size(), wm->StopChance(), wm->RunNoise(),
                            wm->Latency(), wm->Prompt(), wm->PromptReach());
        } else {
            op.time += std::min(dtClock, 0.1);
            for (const Pending& p : ready) {
                const auto top = WindowGlassTop(p.profile, p.height);
                if (!top || op.time - op.at < 0.1) continue;
                op.at = op.time;
                const double reading = std::clamp(p.height - 0.03 - *top, 0.0, p.height - 0.03);
                op.readings[op.next] = reading;
                op.next = (op.next + 1) % 5;
                op.count = std::min(op.count + 1, 5);
                if (op.count < 3) continue;
                double sorted[5];
                std::copy(op.readings, op.readings + op.count, sorted);
                std::sort(sorted, sorted + op.count);
                const double drop = sorted[op.count / 2];
                if (std::fabs(drop - op.drop) > 0.01 || !oldKnown) op.drop = drop;
                oldKnown = true;
            }
            oldShown = s.bottomV + s.paneH - 0.03 - op.drop;
            f.shown = oldShown;
        }
        f.step = f.shown - before;
        frames.push_back(f);
        clocks.push_back(clock);
    }
    for (size_t i = 0; i + 1 < frames.size(); ++i) {
        frames[i].tDraw = clocks[i + 1];
        frames[i].glass = s.bottomV + s.closedTop - Travel(s, clocks[i + 1]);
        const double was = s.bottomV + s.closedTop - Travel(s, clocks[i]);
        frames[i].glassStep = frames[i].glass - was;
        frames[i].moving = std::fabs(Travel(s, clocks[i + 1] + 1e-4) - Travel(s, clocks[i + 1])) > 0.0;
    }
    frames.pop_back();
    return frames;
}

struct Metrics {
    double excessMax = 0.0;   // |the water's step - the glass's step| in one drawn frame (m): the jerk seen against the glass
    int excessOver3 = 0;      // frames with more than 3 mm of it
    double stepMax = 0.0;     // the water's largest move in one frame (m)
    double lagMean = 0.0, lagMax = 0.0; // the water behind the glass during the run, after its first 0.3 s (m)
    double startLagMax = 0.0; // in the run's first 0.3 s
    double overshoot = 0.0;   // past the glass after it stopped (m)
    double finalErr = 0.0;    // |water - glass| at the end (m)
    double settle = 0.0;      // s after the stop to the water's last move over 0.1 mm
    int moves = 0;            // frames the water moved by more than 0.1 mm during the run
};

// dir +1: the glass goes down (its top's v falls), -1 up.
Metrics Measure(const std::vector<Frame>& f, double runFrom, double runTo, double dir) {
    Metrics m;
    double lagSum = 0.0;
    int lagN = 0;
    for (const Frame& x : f) {
        const double lag = (x.shown - x.glass) * dir;
        if (x.tDraw >= runFrom && x.tDraw <= runTo + 0.3) {
            const double excess = std::fabs(x.step - x.glassStep);
            m.excessMax = std::max(m.excessMax, excess);
            m.excessOver3 += excess > 0.003 ? 1 : 0;
            m.stepMax = std::max(m.stepMax, std::fabs(x.step));
        }
        if (x.tDraw >= runFrom && x.tDraw < runFrom + 0.3) m.startLagMax = std::max(m.startLagMax, lag);
        if (x.tDraw >= runFrom + 0.3 && x.tDraw <= runTo) {
            lagSum += lag;
            ++lagN;
            m.lagMax = std::max(m.lagMax, lag);
            m.moves += std::fabs(x.step) > 1e-4 ? 1 : 0;
        }
        if (x.tDraw > runTo) {
            m.overshoot = std::max(m.overshoot, -lag);
            if (std::fabs(x.step) > 1e-4) m.settle = x.tDraw - runTo;
        }
    }
    m.lagMean = lagN ? lagSum / lagN : 0.0;
    m.finalErr = f.empty() ? 0.0 : std::fabs(f.back().shown - f.back().glass);
    return m;
}

void Print(const char* name, const Metrics& m) {
    std::printf("    %-34s excess max %5.1f mm (%3d > 3 mm), step max %5.1f mm, lag mean %5.1f max %5.1f mm, start lag %5.1f mm, overshoot %4.1f mm, "
                "final %4.1f mm, settle %4.2f s\n",
                name, 1e3 * m.excessMax, m.excessOver3, 1e3 * m.stepMax, 1e3 * m.lagMean, 1e3 * m.lagMax, 1e3 * m.startLagMax, 1e3 * m.overshoot,
                1e3 * m.finalErr, m.settle);
}

// The s141 lowering: 0.44 m at 0.152 m/s from closed.
Scenario Lowering(double fps) {
    Scenario s;
    s.fps = fps;
    s.holds = {{1.0, 1.0 + 0.44 / 0.152, 0.152}};
    s.duration = 1.0 + 0.44 / 0.152 + 2.0;
    return s;
}

double MaxAbsStepAfter(const std::vector<Frame>& f, double from) {
    double m = 0.0;
    for (const Frame& x : f)
        if (x.t >= from) m = std::max(m, std::fabs(x.step));
    return m;
}

} // namespace

// ---- the reading

// ---- The glass of a lowered window, cell by cell (session 142, the user's report: on the Scania 113H a strip of glass stays up along
// the front of the opening and bends into the part left above the sill; above the straight cut at the glass's top edge it took no
// rain). The picture of such a window as the composite counts it: glass under `top`, the strip `strip` cells wide at the right from
// the bottom to the pane's top, a rounded corner between them; `per` samples a cell, half the cells of each frame in view.
namespace {

bool LShapedGlass(int u, int v, int top, int strip) {
    if (v < top) return true;                    // the part left above the sill
    if (u >= kWindowMapU - strip) return true;   // the strip along the front
    const int du = (kWindowMapU - strip) - u, dv = v - top + 1; // cells from the strip, and above the part under the edge
    return du + dv <= 3;                         // the corner between them, filled in
}

WindowCells CountCells(int top, int strip, std::uint32_t per, int frame, double noise = 0.0) {
    WindowCells c;
    std::mt19937 rng(static_cast<std::uint32_t>(1000 + frame));
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    for (int v = 0; v < kWindowMapV; ++v)
        for (int u = 0; u < kWindowMapU; ++u) {
            if (((u + v + frame) & 1) != 0) continue; // out of the picture in this frame
            const size_t i = static_cast<size_t>(v) * kWindowMapU + static_cast<size_t>(u);
            for (std::uint32_t s = 0; s < per; ++s) {
                bool glass = LShapedGlass(u, v, top, strip);
                if (uni(rng) < noise) glass = !glass; // a sample on the other side of an edge (the camera's error)
                (glass ? c.glass[i] : c.other[i]) += 1;
            }
        }
    return c;
}

} // namespace

RR_TEST(WindowGlassMap_LearnsTheGlassCellByCell) {
    WindowGlassMap map;
    RR_CHECK(map.KnownCells() == 0);
    // Nothing known: the caller's answer (the straight cut) stands.
    RR_CHECK(map.Glass(0.5, 0.9, false) == false && map.Glass(0.5, 0.1, true) == true);
    const int top = 6, strip = 2; // glass 6 cells high above the sill, a strip 2 cells wide up the front
    for (int f = 0; f < 6; ++f) map.Add(CountCells(top, strip, 12, f, 0.05));
    RR_CHECK(map.KnownCells() == kWindowMapU * kWindowMapV);
    int wrong = 0;
    for (int v = 0; v < kWindowMapV; ++v)
        for (int u = 0; u < kWindowMapU; ++u)
            wrong += map.Glass((u + 0.5) / kWindowMapU, (v + 0.5) / kWindowMapV, false) != LShapedGlass(u, v, top, strip) ? 1 : 0;
    std::printf("    L-shaped glass, 6 frames of 12 samples a cell, 5 %% of them wrong: %d of %d cells wrong; glass cells %d, above the edge %d\n", wrong,
                kWindowMapU * kWindowMapV, map.GlassCells(), map.GlassCellsAbove(static_cast<double>(top) / kWindowMapV));
    RR_CHECK(wrong == 0);
    // The strip above the straight cut is glass: rain lands there; the opening beside it takes none.
    RR_CHECK(map.Glass((kWindowMapU - 0.5) / kWindowMapU, 0.9, false));
    RR_CHECK(!map.Glass(0.3, 0.9, true));
    RR_CHECK(map.GlassCellsAbove(static_cast<double>(top) / kWindowMapV) >= strip * (kWindowMapV - top));
    // Off the pane: the caller's answer.
    RR_CHECK(map.Glass(-0.1, 0.5, true) && !map.Glass(1.2, 0.5, false));
}

RR_TEST(WindowGlassMap_FollowsAChangeAndForgets) {
    WindowGlassMap map;
    for (int f = 0; f < 8; ++f) map.Add(CountCells(20, 2, 12, f));
    RR_CHECK(map.Glass(0.3, 15.5 / kWindowMapV, false)); // glass up to cell 20
    // The glass went down to cell 6 (the tracker did not say so): the cells follow within the frames they are seen in.
    int frames = 0;
    while (frames < 60 && map.Glass(0.3, 15.5 / kWindowMapV, false)) map.Add(CountCells(6, 2, 12, 100 + frames++));
    std::printf("    glass lowered from cell 20 to 6: a cell between them reads open after %d frames (it is in every other one)\n", frames);
    RR_CHECK(frames <= 12);
    // A cell seen in no frame keeps what it had; forgetting makes everything unknown again.
    WindowCells none;
    map.Add(none);
    RR_CHECK(map.KnownCells() == kWindowMapU * kWindowMapV);
    map.Forget();
    RR_CHECK(map.KnownCells() == 0 && map.GlassCells() == 0);
    RR_CHECK(map.Glass(0.3, 0.1, true) && !map.Glass(0.3, 0.1, false));
}

// A strip narrower than a cell shares its cells with the opening beside it: still glass.
RR_TEST(WindowGlassMap_NarrowStripIsGlass) {
    WindowGlassMap map;
    WindowCells c;
    for (int v = 0; v < kWindowMapV; ++v) {
        const size_t i = static_cast<size_t>(v) * kWindowMapU + static_cast<size_t>(kWindowMapU - 1);
        c.glass[i] = 5; // 5 of 12 samples of the last column: a strip 0.4 of a cell wide
        c.other[i] = 7;
        c.other[i - 1] = 12;
    }
    for (int f = 0; f < 4; ++f) map.Add(c);
    RR_CHECK(map.Glass((kWindowMapU - 0.5) / kWindowMapU, 0.5, false));
    RR_CHECK(!map.Glass((kWindowMapU - 1.5) / kWindowMapU, 0.5, true));
    RR_CHECK(map.Share(kWindowMapU - 1, 3) > 0.4 && map.Share(kWindowMapU - 1, 3) < 0.43 && map.Share(0, 0) < 0.0);
}

// The closed glass's top edge as a shape (session 142b: the lowered Scania 113H's glass leaves a rim along the frame, a strip up the
// front of the opening and a line along its top; drops showed on it). A closed glass with rounded top corners: the middle columns at
// the median, the corner columns below it; the lowered pane keeps that shape, so glass far above it is not the pane.
RR_TEST(WindowGlassMap_TopShapeOfTheClosedGlass) {
    WindowGlassMap map;
    std::array<float, kWindowMapU> shape;
    RR_CHECK(!map.TopShape(shape)); // nothing known
    auto closedTop = [](int u) { // cells of glass in column u: 28 in the middle, down to 24 at the corners (4 columns each side)
        const int fromEdge = std::min(u, kWindowMapU - 1 - u);
        return fromEdge >= 4 ? 28 : 24 + fromEdge;
    };
    WindowCells c;
    for (int v = 0; v < kWindowMapV; ++v)
        for (int u = 0; u < kWindowMapU; ++u) {
            const size_t i = static_cast<size_t>(v) * kWindowMapU + static_cast<size_t>(u);
            (v < closedTop(u) ? c.glass[i] : c.other[i]) = 12;
        }
    for (int f = 0; f < 4; ++f) map.Add(c);
    RR_CHECK(map.TopShape(shape));
    double top = 0.0;
    RR_CHECK(map.ColumnTop(16, top));
    RR_CHECK_NEAR(top, 28.0 / kWindowMapV, 1e-6);
    RR_CHECK_NEAR(shape[16], 0.0, 1e-6);                               // the middle: at the median
    RR_CHECK_NEAR(shape[0], (24.25 - 28.0) / kWindowMapV, 1e-3);      // the corner column, smoothed with its neighbour
    RR_CHECK(shape[2] < 0.0f && shape[2] > shape[0] && shape[5] <= 0.0f && shape[5] > -0.3f / kWindowMapV);
    std::printf("    closed glass with rounded corners: top edge %+.1f %% of the pane's height at the corner column, %+.1f %% two in, %+.1f %% in the middle\n",
                100.0 * shape[0], 100.0 * shape[2], 100.0 * shape[16]);
    // A quarter of the columns out of the picture: still told, the unseen ones from their neighbours.
    WindowGlassMap part;
    WindowCells half = c;
    for (int v = 0; v < kWindowMapV; ++v)
        for (int u = 0; u < 7; ++u) half.glass[static_cast<size_t>(v) * kWindowMapU + u] = half.other[static_cast<size_t>(v) * kWindowMapU + u] = 0;
    for (int f = 0; f < 4; ++f) part.Add(half);
    std::array<float, kWindowMapU> partShape;
    RR_CHECK(part.TopShape(partShape));
    RR_CHECK_NEAR(partShape[3], partShape[7], 1e-6);
    // Too little of the window in the picture: no shape (the straight line stands).
    WindowGlassMap few;
    WindowCells strip;
    for (int v = 0; v < kWindowMapV; ++v)
        for (int u = 0; u < 10; ++u) strip.glass[static_cast<size_t>(v) * kWindowMapU + u] = 12;
    for (int f = 0; f < 4; ++f) few.Add(strip);
    RR_CHECK(!few.TopShape(shape));
    RR_CHECK(shape[3] == 0.0f);
}

RR_TEST(WindowEdge_ClosedMeetsTheFrame) {
    const double h = 0.84, closed = h - kPaneMargin;
    const WindowEdge e = WindowGlassEdge(SyntheticWindowProfile(h, closed, closed), h);
    RR_CHECK(e.kind == WindowEdgeKind::Closed && e.frame);
    RR_CHECK_NEAR(e.top, closed, 0.001); // where the glass meets the frame: the closed top, measured
    // Lowered by 5 mm: no band is open yet, but the samples between the glass and the frame show the opening.
    const WindowEdge low = WindowGlassEdge(SyntheticWindowProfile(h, closed - 0.005, closed), h);
    RR_CHECK(low.kind == WindowEdgeKind::Edge);
    RR_CHECK_NEAR(low.top, closed - 0.005, 0.001);
    // Lowered by 1 mm: under the opening's threshold, still closed.
    RR_CHECK(WindowGlassEdge(SyntheticWindowProfile(h, closed - 0.001, closed), h).kind == WindowEdgeKind::Closed);
    // Lowered further: the edge as before; all the way down: Down at the lowest band seen.
    for (double top : {0.70, 0.45, 0.2}) {
        const WindowEdge m = WindowGlassEdge(SyntheticWindowProfile(h, top, closed), h);
        RR_CHECK(m.kind == WindowEdgeKind::Edge);
        RR_CHECK_NEAR(m.top, top, 0.001);
    }
    const WindowEdge down = WindowGlassEdge(SyntheticWindowProfile(h, 0.0, closed), h);
    RR_CHECK(down.kind == WindowEdgeKind::Down && down.top == 0.0);
    // A pane reaching 10 cm above the closed glass (a cut view extended to the typical size): the frame above tells the closed top.
    const WindowEdge tall = WindowGlassEdge(SyntheticWindowProfile(h, h - 0.13, h - 0.13), h);
    RR_CHECK(tall.kind == WindowEdgeKind::Closed && tall.frame);
    RR_CHECK_NEAR(tall.top, h - 0.13, 0.001);
    // A pane whose top lies under the closed glass's: glass to the top, no frame - closed, the glass may go on above.
    const WindowEdge cut = WindowGlassEdge(SyntheticWindowProfile(h, h + 0.08, h + 0.08), h);
    RR_CHECK(cut.kind == WindowEdgeKind::Closed && !cut.frame);
    // The old profiles (no frame counted) read as before.
    WindowProfile old = SyntheticWindowProfile(h, closed, closed);
    old.frame.fill(0);
    RR_CHECK(WindowGlassTop(old, h).has_value() && *WindowGlassTop(old, h) == h);
    RR_CHECK(WindowProfileText(SyntheticWindowProfile(h, 0.4, closed)).find('f') != std::string::npos);
    RR_CHECK(WindowGlassEdge(WindowProfile{}, h).kind == WindowEdgeKind::None);
}

// ---- the tracker against the s141 lowering (the numbers printed are the old path's and the new one's)

RR_TEST(WindowMotion_SteadyRunHasNoSteps) {
    struct Case {
        double fps, excessMax, lagExtra;
    };
    for (const Case c : {Case{30.0, 0.008, 0.004}, Case{55.0, 0.005, 0.004}, Case{144.0, 0.004, 0.004}}) {
        const Scenario s = Lowering(c.fps);
        const double t1 = s.holds[0].t1;
        WindowMotion wm;
        const auto fNew = Run(s, &wm);
        const auto fOld = Run(s, nullptr, true);
        const Metrics mn = Measure(fNew, 1.0, t1, 1.0), mo = Measure(fOld, 1.0, t1, 1.0);
        std::printf("    lowering 0.44 m at 0.152 m/s, %.0f fps:\n", c.fps);
        Print("old path", mo);
        Print("new path", mn);
        // Once the start is caught up (the run is confirmed some 0.1-0.2 s after the glass starts, then caught up at 1.5 x its
        // speed and a millimetre a frame), every frame moves with the glass.
        double worst = 0.0, worstStart = 0.0;
        for (const Frame& x : fNew) {
            if (x.tDraw >= 1.6 && x.tDraw < t1) worst = std::max(worst, std::fabs(x.step - x.glassStep));
            if (x.tDraw >= 1.0 && x.tDraw < 1.6) worstStart = std::max(worstStart, std::fabs(x.step - x.glassStep));
        }
        std::printf("    %.0f fps: |water step - glass step| at most %.2f mm in the first 0.6 s, %.2f mm after\n", c.fps, 1e3 * worstStart,
                    1e3 * worst);
        RR_CHECK(worst <= 0.0015);
        RR_CHECK(mn.excessMax <= c.excessMax);
        // Behind the glass by the pipeline's three frames and a few millimetres.
        RR_CHECK(mn.lagMean <= 0.152 * 3.0 / c.fps + c.lagExtra);
        RR_CHECK(mn.lagMean < mo.lagMean / 3.0);
        RR_CHECK(mn.excessMax < mo.excessMax);
        RR_CHECK(wm.Counts().runs == 1 && wm.Counts().stops == 1);
        RR_CHECK(mn.finalErr <= 0.0035);
    }
}

RR_TEST(WindowMotion_StopsWhereTheGlassStops) {
    // The right window (~1.9 m from the eye: a sampled row of pixels is ~5 mm of glass) and the driver's (~0.6 m: ~2 mm).
    for (double quantum : {0.0051, 0.002})
    for (double fps : {30.0, 55.0, 144.0}) {
        Scenario s;
        s.fps = fps;
        s.quantum = quantum;
        s.holds = {{1.0, 2.0, 0.152}}; // the key released after 1 s
        s.duration = 4.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        const Metrics m = Measure(f, 1.0, 2.0, 1.0);
        std::printf("    key released after 1 s, %.0f fps, %.1f mm rows:\n", fps, 1e3 * quantum);
        Print("new path", m);
        Print("old path", Measure(Run(s, nullptr, true), 1.0, 2.0, 1.0));
        // Past the glass by 3 mm at most - or one sample row where a row is more: a stopped glass's readings stay on the row it stopped in,
        // so a stop shows only once the line has passed that row's far edge (half a row on average, a whole one at worst), whatever the
        // tracker. The s141 right window's rows are 5.1 mm (handoff_window_motion.md section 6), and that handoff's own model overshot
        // 5.0 mm on the s141 lowering (its section 7, test 3): 3 mm there is below what its readings resolve. (WindowMotion_Sweep prints
        // the spread over where the glass stops against the rows.)
        RR_CHECK(m.overshoot <= std::max(0.003, quantum));
        // 0.3 s after the stop, where the glass is; no move afterwards.
        double at = 0.0;
        for (const Frame& x : f)
            if (x.tDraw <= 2.3) at = std::fabs(x.shown - x.glass);
        RR_CHECK(at <= 0.0035);
        RR_CHECK(MaxAbsStepAfter(f, 2.6) <= 1e-9);
        RR_CHECK(m.finalErr <= 0.0035);
    }
}

// Not a check: with RR_WM_SWEEP set, the stop and the steady run over frame rates, sample-row sizes, where the glass stops against the
// rows and the noise's seed - the spread the single cases above sample once (a tuning aid).
// Session 142 (2026-11-09, Scania 113H, the right window): the glass went down 0.25 m in a run the tracker did not follow, and
// stood there with every frame's reading of it refused - the water stayed at the closed top. Here the glass moves while its
// edge cannot be read (the profiles keep coming, so the window is not "unseen"), then stands where it stopped: within a
// second of the edge showing again the water is on the glass, whatever the distance (0.25 m and 0.45 m and more were the ones
// never found: candidates came 0.275 s apart, or more than 0.5 s).
RR_TEST(WindowMotion_GlassFoundWhereItStands) {
    for (double moved : {0.04, 0.10, 0.25, 0.30, 0.45, 0.60}) {
        for (double fps : {30.0, 55.0, 144.0}) {
            Scenario s;
            s.fps = fps;
            const double t1 = 1.0 + moved / 0.152;
            s.holds = {{1.0, t1, 0.152}};
            s.blind = {{0.9, t1 + 0.2}};
            s.duration = t1 + 0.2 + 2.0;
            s.seed = 11;
            WindowMotion wm;
            const std::vector<Frame> f = Run(s, &wm);
            double worst = 0.0, last = 0.0;
            for (const Frame& x : f) {
                if (x.tDraw < t1 + 0.2 + 1.0) continue;
                worst = std::max(worst, std::fabs(x.shown - x.glass));
                last = std::fabs(x.shown - x.glass);
            }
            std::printf("    glass %.2f m down unread, %3.0f fps: water off the glass by %.1f mm at most from 1 s after its edge shows (%.1f mm at the end); "
                        "relevels %llu, taken %llu, rejected %llu\n",
                        moved, fps, 1e3 * worst, 1e3 * last, static_cast<unsigned long long>(wm.Counts().relevels),
                        static_cast<unsigned long long>(wm.Counts().taken), static_cast<unsigned long long>(wm.Counts().rejected));
            RR_CHECK(worst <= std::max(0.004, s.quantum));
            RR_CHECK(!wm.Closed());
        }
    }
}

// The same session: with a recording slowing the game to 6 frames a second a reading was 0.3 to 0.5 s old when read, every run
// was "held" (no reading for 0.3 s) the frame it began, and the glass went down without the water. At any frame rate the run is
// followed: one run and no hold, the water behind the glass by the read-back's frames of travel and a little, on it at the end.
RR_TEST(WindowMotion_FollowsAtLowFrameRates) {
    for (double fps : {6.0, 10.0, 15.0, 20.0}) {
        for (double speed : {0.07, 0.152}) {
            Scenario s;
            s.fps = fps;
            const double t1 = 1.0 + 0.30 / speed;
            s.holds = {{1.0, t1, speed}};
            s.duration = t1 + 2.5;
            s.seed = 5;
            WindowMotion wm;
            const std::vector<Frame> f = Run(s, &wm);
            const Metrics m = Measure(f, 1.0, t1, 1.0);
            std::printf("    %4.0f fps, %.3f m/s: lag mean %5.1f max %5.1f mm (3 frames of travel %5.1f mm), overshoot %4.1f mm, final %4.1f mm; runs %llu, "
                        "holds %llu, stops %llu, taken %llu\n",
                        fps, speed, 1e3 * m.lagMean, 1e3 * m.lagMax, 1e3 * speed * 3.0 / fps, 1e3 * m.overshoot, 1e3 * m.finalErr,
                        static_cast<unsigned long long>(wm.Counts().runs), static_cast<unsigned long long>(wm.Counts().holds),
                        static_cast<unsigned long long>(wm.Counts().stops), static_cast<unsigned long long>(wm.Counts().taken));
            RR_CHECK(wm.Counts().holds == 0);
            RR_CHECK(m.lagMax <= speed * 4.5 / fps + 0.02);
            RR_CHECK(m.finalErr <= std::max(0.006, s.quantum));
            RR_CHECK(!wm.Closed());
        }
    }
}

// A game that slows down for good (57 frames a second, then 6): the long frames are its frame rate, not hitches one after the
// other, and a window lowered then is followed.
RR_TEST(WindowMotion_FollowsWhenTheFrameRateDrops) {
    WindowMotionParams p;
    WindowMotion wm(p);
    const double bottom = 1.0, paneH = 0.84, closed = bottom + paneH - kPaneMargin, speed = 0.07, quantum = 0.0051;
    auto sample = [&](double t, double top) {
        WindowSample s;
        s.time = t;
        const WindowEdge e = WindowGlassEdge(SyntheticWindowProfile(paneH, (std::floor((top - bottom) / quantum) + 0.5) * quantum, closed - bottom, 0,
                                                                    kWindowBands - 1, 1000),
                                             paneH);
        s.kind = e.kind;
        s.edgeV = e.top + bottom;
        s.frame = e.frame;
        s.paneBottomV = bottom;
        s.paneTopV = bottom + paneH;
        s.quantum = quantum;
        return s;
    };
    auto glassAt = [&](double t) { return closed - std::clamp(t - 4.0, 0.0, 3.5) * speed; };
    std::vector<double> times;
    double t = 0.0;
    while (t < 3.0) times.push_back(t += 1.0 / 57.0); // closed, fast frames
    while (t < 9.5) times.push_back(t += 1.0 / 6.0);  // the game slowed down; the window goes down from 4.0 s for 3.5 s
    double water = closed, worstLag = 0.0;
    bool known = false;
    for (size_t i = 0; i < times.size(); ++i) {
        if (i >= 2) wm.Add(sample(times[i - 2], glassAt(times[i - 2]))); // read back two frames later
        const bool was = wm.Known();
        const double move = wm.Advance(times[i], i ? times[i] - times[i - 1] : 1.0 / 57.0);
        if (!was && wm.Known()) water = wm.Shown();
        else if (was) water -= move;
        if (wm.Known() && wm.Closed()) water = wm.Shown();
        known = wm.Known();
        if (times[i] > 5.0 && times[i] < 7.5) worstLag = std::max(worstLag, water - glassAt(times[i]));
    }
    std::printf("    57 -> 6 fps: lag max %.1f mm in the run (3 frames of travel %.1f mm), final %.1f mm; runs %llu, holds %llu\n", 1e3 * worstLag,
                1e3 * speed * 3.0 / 6.0, 1e3 * std::fabs(water - glassAt(times.back())), static_cast<unsigned long long>(wm.Counts().runs),
                static_cast<unsigned long long>(wm.Counts().holds));
    RR_CHECK(known);
    RR_CHECK(wm.Counts().holds == 0);
    RR_CHECK(worstLag <= speed * 4.5 / 6.0 + 0.02);
    RR_CHECK(std::fabs(water - glassAt(times.back())) <= 0.006);
}

RR_TEST(WindowMotion_Sweep) {
    char* env = nullptr;
    size_t len = 0;
    const bool on = _dupenv_s(&env, &len, "RR_WM_SWEEP") == 0 && env != nullptr;
    // "fps:rows mm:k:seed index" runs that one case only (with RR_WM_DUMP, its frames).
    double onlyFps = 0.0, onlyRows = 0.0;
    int onlyK = -1, onlySeed = -1;
    if (on && std::strchr(env, ':') != nullptr && std::sscanf(env, "%lf:%lf:%d:%d", &onlyFps, &onlyRows, &onlyK, &onlySeed) != 4) onlyFps = 0.0;
    std::free(env);
    if (!on) return;
    for (double quantum : {0.0051, 0.002})
    for (double fps : {30.0, 55.0, 144.0}) {
        if (onlyFps > 0.0 && (onlyFps != fps || std::fabs(onlyRows - 1e3 * quantum) > 0.05)) continue;
        double over = 0.0, at03 = 0.0, fin = 0.0, late = 0.0, steady = 0.0, lagMax = 0.0, overSum = 0.0;
        int n = 0, moved = 0;
        for (int k = 0; k < 6; ++k)
        for (std::uint32_t seed = 1; seed <= 4; ++seed) {
            if (onlyK >= 0 && (k != onlyK || static_cast<int>(seed) != onlySeed)) continue;
            Scenario s;
            s.fps = fps;
            s.quantum = quantum;
            s.seed = seed * 7919u + static_cast<std::uint32_t>(k);
            const double t1 = 2.0 + k * 0.0085; // the stop moves 1.3 mm against the rows a step
            s.holds = {{1.0, t1, 0.152}};
            s.duration = t1 + 2.0;
            WindowMotion wm;
            const auto f = Run(s, &wm);
            const Metrics m = Measure(f, 1.0, t1, 1.0);
            double a = 0.0;
            for (const Frame& x : f)
                if (x.tDraw <= t1 + 0.3) a = std::fabs(x.shown - x.glass);
            double worst = 0.0;
            for (const Frame& x : f)
                if (x.tDraw >= 1.6 && x.tDraw < t1) worst = std::max(worst, std::fabs(x.step - x.glassStep));
            over = std::max(over, m.overshoot);
            overSum += m.overshoot;
            at03 = std::max(at03, a);
            fin = std::max(fin, m.finalErr);
            late = std::max(late, MaxAbsStepAfter(f, t1 + 0.6));
            steady = std::max(steady, worst);
            lagMax = std::max(lagMax, m.lagMean - 0.152 * 3.0 / fps);
            moved += MaxAbsStepAfter(f, t1 + 0.6) > 1e-9 ? 1 : 0;
            ++n;
            if (m.overshoot > 0.004 || m.lagMean - 0.152 * 3.0 / fps > 0.004 || worst > 0.0015)
                std::printf("      run k %d seed %u: overshoot %.2f mm, steady excess %.2f mm, lag over %.2f mm, runs %llu stops %llu\n", k, s.seed,
                            1e3 * m.overshoot, 1e3 * worst, 1e3 * (m.lagMean - 0.152 * 3.0 / fps), static_cast<unsigned long long>(wm.Counts().runs),
                            static_cast<unsigned long long>(wm.Counts().stops));
        }
        std::printf("    sweep %.1f mm rows %3.0f fps (%d runs): overshoot max %.2f mean %.2f mm, 0.3 s after %.2f mm, final %.2f mm, moves after 0.6 s %d "
                    "(%.2f mm), steady excess %.2f mm, lag over the pipeline %.2f mm\n",
                    1e3 * quantum, fps, n, 1e3 * over, 1e3 * overSum / n, 1e3 * at03, 1e3 * fin, moved, 1e3 * late, 1e3 * steady, 1e3 * lagMax);
    }
}

RR_TEST(WindowMotion_ClosesExactly) {
    for (double fps : {30.0, 55.0, 144.0}) {
        Scenario s;
        s.fps = fps;
        s.d0 = 0.26;
        s.holds = {{1.0, 1.0 + 0.30 / 0.154, -0.154}}; // more than the travel left: it closes and stops there
        s.duration = 4.5;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        const double tClosed = 1.0 + 0.26 / 0.154;
        const Metrics m = Measure(f, 1.0, tClosed, -1.0);
        std::printf("    raise 0.26 m to closed at 0.154 m/s, %.0f fps:\n", fps);
        Print("new path", m);
        Print("old path", Measure(Run(s, nullptr, true), 1.0, tClosed, -1.0));
        RR_CHECK(wm.Closed());
        RR_CHECK_NEAR(wm.Shown(), wm.ClosedTop(), 1e-12); // exactly at the closed top (as learnt where the glass meets the frame)
        RR_CHECK_NEAR(wm.ClosedTop(), s.bottomV + s.closedTop, 0.5 * s.quantum);
        // No last step of centimetres: every frame within 1.5 x the glass's step and a millimetre and a half (the line's speed is
        // estimated: a few percent).
        double worst = 0.0;
        for (const Frame& x : f) worst = std::max(worst, std::fabs(x.step) - 1.5 * 0.154 * x.dt);
        RR_CHECK(worst <= 0.0015);
    }
}

RR_TEST(WindowMotion_StartAfterTheCensoredTopCatchesUpSmoothly) {
    const Scenario s = Lowering(55.0);
    WindowMotion wm;
    const auto f = Run(s, &wm);
    for (const Frame& x : f)
        if (x.dt > 0.0) RR_CHECK(std::fabs(x.step) <= WindowMotionParams{}.catchUp * x.dt + 1e-9);
    // The run starts within 0.3 s of the glass (before it, the closed top is learnt: the water of a closed window takes it, rain lands up
    // to it, and nothing on screen moves).
    double first = -1.0;
    for (const Frame& x : f)
        if (first < 0.0 && x.t > 0.9 && std::fabs(x.step) > 1e-4) first = x.t;
    std::printf("    the water's first move %.3f s after the glass's\n", first - 1.0);
    RR_CHECK(first > 1.0 && first < 1.3);
}

RR_TEST(WindowMotion_AllTheWayDownAndTheLostEdge) {
    // All the way down: the last readings are Down; the water reaches the bottom at the glass's speed.
    {
        Scenario s;
        s.holds = {{1.0, 8.0, 0.152}};
        s.duration = 8.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        RR_CHECK_NEAR(wm.Shown(), s.bottomV + s.closedTop - s.travelMax, 0.006);
        double worst = 0.0;
        for (const Frame& x : f) worst = std::max(worst, std::fabs(x.step) - 1.5 * 0.152 * x.dt);
        RR_CHECK(worst <= 0.0015);
    }
    // The s141 case: the edge lost 0.40 m down, the glass stopping at 0.46 m of the pane's 0.84 m. The water never runs on past the
    // newest reading toward an end stop the readings did not show; raised again, water and glass agree once the edge is back.
    {
        Scenario s;
        s.travelMax = 0.46;
        s.lostBelow = s.closedTop - 0.40;
        s.holds = {{1.0, 5.0, 0.152}, {7.0, 11.0, -0.154}};
        s.duration = 11.5;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        double atHold = 0.0, worstStep = 0.0;
        for (const Frame& x : f) {
            if (x.t > 5.0 && x.t < 7.0) atHold = s.bottomV + s.closedTop - x.shown;
            worstStep = std::max(worstStep, std::fabs(x.step) - 1.5 * 0.154 * x.dt);
        }
        std::printf("    edge lost 0.40 m down, glass at 0.46 m: water held at %.3f m down; closed again: %.4f m off; worst step over 1.5 v dt %.1f mm\n",
                    atHold, wm.Shown() - (s.bottomV + s.closedTop), 1e3 * worstStep);
        RR_CHECK(atHold <= 0.40 + 0.006);
        RR_CHECK(atHold >= 0.40 - 0.03);
        RR_CHECK(wm.Closed());
        RR_CHECK(worstStep <= 0.004);
    }
}

RR_TEST(WindowMotion_StillUnderViewWobbleAndDrivingNoise) {
    // A slow sway of the reading (+-10 mm at 0.7 Hz) on a still, half-open window: the water stays.
    {
        Scenario s;
        s.d0 = 0.3;
        s.wobble = 0.010;
        s.duration = 20.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        double lo = 1e9, hi = -1e9;
        for (const Frame& x : f)
            if (x.t > 0.5) {
                lo = std::min(lo, x.shown);
                hi = std::max(hi, x.shown);
            }
        std::printf("    still window, +-10 mm sway: water moved over %.2f mm, %llu runs, %llu relevels\n", 1e3 * (hi - lo),
                    static_cast<unsigned long long>(wm.Counts().runs), static_cast<unsigned long long>(wm.Counts().relevels));
        RR_CHECK(hi - lo <= 0.002);
        RR_CHECK(wm.Counts().runs == 0);
    }
    // The modelled camera's error while driving (the user's log: 13 mm mean, 20 mm at most): AR(1) of 10 mm at 0.5, 1 and 3 Hz,
    // clipped at 20 mm, plus one quantum of white noise, 10 minutes of a still window each. No false run; the water's rms move.
    for (double hz : {0.5, 1.0, 3.0}) {
        for (double d0 : {0.0, 0.3}) {
            Scenario s;
            s.d0 = d0;
            s.arSigma = 0.010;
            s.arHz = hz;
            s.white = s.quantum;
            s.duration = 600.0;
            s.seed = static_cast<std::uint32_t>(hz * 100.0 + d0 * 10.0);
            WindowMotion wm;
            const auto f = Run(s, &wm);
            // The water's moves from where it was placed (a fresh window takes its first readings, noise and all: no water moves then).
            double sum2 = 0.0, placed = 0.0;
            int n = 0;
            for (const Frame& x : f)
                if (x.t > 2.0) {
                    if (n == 0) placed = x.shown;
                    const double off = x.shown - placed;
                    sum2 += off * off;
                    ++n;
                }
            const double rms = std::sqrt(sum2 / std::max(n, 1));
            std::printf("    still window %s, driving noise at %.1f Hz, 10 min: rms %.2f mm, %llu runs, %llu relevels, tolerance %.1f mm\n",
                        d0 > 0.0 ? "half open" : "closed", hz, 1e3 * rms, static_cast<unsigned long long>(wm.Counts().runs),
                        static_cast<unsigned long long>(wm.Counts().relevels), 1e3 * wm.Tolerance());
            RR_CHECK(wm.Counts().runs == 0);
            RR_CHECK(rms <= 0.003);
        }
    }
}

RR_TEST(WindowMotion_RunsUnderDrivingNoise) {
    // Lowering while driving: the run is found and followed through the camera's error, without steps.
    Scenario s = Lowering(55.0);
    s.arSigma = 0.010;
    s.arHz = 1.0;
    s.white = s.quantum;
    s.duration += 6.0;
    s.holds[0].t0 += 6.0; // 6 s of driving first: the noise is measured
    s.holds[0].t1 += 6.0;
    WindowMotion wm;
    const auto f = Run(s, &wm);
    const Metrics m = Measure(f, s.holds[0].t0, s.holds[0].t1, 1.0);
    Print("lowering under driving noise", m);
    std::printf("    runs %llu, stops %llu, relevels %llu, retaken %llu, tolerance %.1f mm\n", static_cast<unsigned long long>(wm.Counts().runs),
                static_cast<unsigned long long>(wm.Counts().stops), static_cast<unsigned long long>(wm.Counts().relevels),
                static_cast<unsigned long long>(wm.Counts().retaken), 1e3 * wm.Tolerance());
    RR_CHECK(m.excessMax <= 0.0075);
    RR_CHECK(m.finalErr <= 0.02);
    RR_CHECK(m.lagMean <= 0.03);
}

RR_TEST(WindowMotion_OutlierFramesAndThePauseMenu) {
    // Three frames of another view (the edge 0.1 m up) during the run and while still: no step beyond the glass's.
    Scenario s = Lowering(55.0);
    s.outliers = {{2.0, 2.0 + 3.0 / 55.0}, {6.0, 6.0 + 3.0 / 55.0}};
    WindowMotion wm;
    const auto f = Run(s, &wm);
    double worst = 0.0;
    for (const Frame& x : f) worst = std::max(worst, std::fabs(x.step) - 1.5 * 0.152 * x.dt);
    RR_CHECK(worst <= 0.0015);
    RR_CHECK(wm.Counts().runs == 1);
    // The pause menu's view (s141: the left window read 0.82 m down for 4.6 s): its profiles come with the clock stopped. The plugin
    // drops them; and given to the tracker, they cannot move it - they lie beyond its reach at no elapsed time.
    WindowMotion still;
    for (int i = 0; i < 60; ++i) {
        WindowSample c{0.0, WindowEdgeKind::Closed, 1.81, true, 1.0, 1.84};
        c.time = i / 55.0;
        still.Add(c);
        still.Advance(c.time, 1.0 / 55.0);
    }
    const double before = still.Shown();
    for (int i = 0; i < 253; ++i) { // 4.6 s of frames, the clock stopped
        still.Add({59.0 / 55.0, WindowEdgeKind::Down, 1.0, false, 1.0, 1.84});
        RR_CHECK_NEAR(still.Advance(59.0 / 55.0, 0.0), 0.0, 1e-12);
    }
    still.Advance(60.0 / 55.0, 1.0 / 55.0);
    RR_CHECK_NEAR(still.Shown(), before, 1e-12);
    RR_CHECK(still.Closed());
    // Through the pipeline: a pause in the middle of the run stops the glass and the water alike.
    Scenario p = Lowering(55.0);
    p.paused = {{2.0, 6.6}};
    p.duration += 4.6;
    WindowMotion wp;
    const auto fp = Run(p, &wp);
    double movedPaused = 0.0;
    for (const Frame& x : fp)
        if (x.dt == 0.0) movedPaused = std::max(movedPaused, std::fabs(x.step));
    RR_CHECK(movedPaused == 0.0);
    RR_CHECK(Measure(fp, 1.0, p.holds[0].t1, 1.0).finalErr <= 0.0035);
}

RR_TEST(WindowMotion_UnseenTakesAtOnceAndOffScreenMidRun) {
    // No profile for 2 s while the glass went 0.3 m: the median of the first readings after is taken at once (nothing on screen moved).
    {
        Scenario s;
        s.holds = {{1.0, 1.0 + 0.3 / 0.152, 0.152}};
        s.unseen = {{0.8, 3.5}};
        s.duration = 5.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        double jump = 0.0;
        for (const Frame& x : f)
            if (x.t >= 3.5 && x.t < 3.9) jump = std::max(jump, std::fabs(x.step)); // (a closed glass found lowered: after acquireOpenS of readings)
        RR_CHECK(jump >= 0.29);
        RR_CHECK(wm.Counts().taken == 1);
        RR_CHECK_NEAR(wm.Shown(), s.bottomV + s.closedTop - 0.3, 0.004);
    }
    // Off screen for 1 s in the middle of a run, then back: held while unseen, taken where the glass is, and followed on.
    {
        Scenario s = Lowering(55.0);
        s.unseen = {{1.8, 2.8}};
        WindowMotion wm;
        const auto f = Run(s, &wm);
        const Metrics m = Measure(f, 3.2, s.holds[0].t1, 1.0);
        Print("off screen 1 s mid-run", m);
        RR_CHECK(m.finalErr <= 0.0035);
        RR_CHECK(m.lagMean <= 0.152 * 3.0 / 55.0 + 0.004);
    }
}

// A closed window seen again after a look elsewhere: a few frames that read it as an opening from top to bottom (a fast turn of
// the head) do not lower it; readings that go on saying so do.
RR_TEST(WindowMotion_AFewOpenFramesDoNotLowerAClosedWindow) {
    const double bottom = 1.0, paneH = 0.84, top = bottom + paneH - kPaneMargin;
    auto sample = [&](double t, WindowEdgeKind kind) {
        WindowSample s;
        s.time = t;
        s.kind = kind;
        s.frame = kind == WindowEdgeKind::Closed;
        s.edgeV = kind == WindowEdgeKind::Closed ? top : bottom;
        s.paneBottomV = bottom;
        s.paneTopV = bottom + paneH;
        s.quantum = 0.005;
        return s;
    };
    for (int open = 0; open < 2; ++open) {
        WindowMotion wm;
        double t = 0.0;
        const double dt = 0.007;
        auto run = [&](double seconds, int kind) { // kind: 0 closed readings, 1 open ones, -1 none (the window out of the picture)
            for (const double end = t + seconds; t < end; t += dt) {
                if (kind >= 0) wm.Add(sample(t, kind == 0 ? WindowEdgeKind::Closed : WindowEdgeKind::Down));
                wm.Advance(t, dt);
            }
        };
        run(1.0, 0);
        RR_CHECK(wm.Known() && wm.Closed());
        run(1.0, -1);
        if (!open) {
            run(3 * dt, 1);  // three frames in the middle of the turn
            run(2.0, -1);    // the head looks elsewhere
            run(2 * dt, 1);  // two more, as it turns back
            run(0.6, 0);     // and the window as it is
            RR_CHECK(wm.Closed());
            RR_CHECK(wm.Counts().taken == 0);
            RR_CHECK_NEAR(wm.Travel(), 0.0, 0.002);
        } else {
            run(0.5, 1); // lowered while it was out of the picture: the readings go on saying so
            RR_CHECK(!wm.Closed());
            RR_CHECK(wm.Travel() > 0.7);
        }
    }
}

RR_TEST(WindowMotion_HitchReversalAndPaneGrowth) {
    // A 150 ms frame in the middle of the run (the clock is not clamped): no step beyond 1.5 x the glass's over the frame.
    {
        Scenario s = Lowering(55.0);
        s.hitchAt = 2.0;
        s.hitchS = 0.15;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        double worst = 0.0;
        for (const Frame& x : f) worst = std::max(worst, std::fabs(x.step) - 1.5 * 0.152 * x.dt);
        std::printf("    150 ms hitch: largest step over 1.5 x the glass's %.2f mm\n", 1e3 * worst);
        RR_CHECK(worst <= 0.0015);
        RR_CHECK(Measure(f, 1.0, s.holds[0].t1, 1.0).finalErr <= 0.0035);
    }
    // Lowering then raising at once (the other key): one stop, a new run, little overshoot either way.
    {
        Scenario s;
        s.holds = {{1.0, 2.5, 0.152}, {2.5, 3.5, -0.154}};
        s.duration = 5.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        double past = 0.0; // beyond the lowest point the glass reached
        const double lowest = s.bottomV + s.closedTop - 1.5 * 0.152;
        for (const Frame& x : f) past = std::max(past, lowest - x.shown);
        std::printf("    reversal: past the turning point by %.1f mm, %llu runs, final %.1f mm\n", 1e3 * past,
                    static_cast<unsigned long long>(wm.Counts().runs), 1e3 * std::fabs(f.back().shown - f.back().glass));
        RR_CHECK(past <= 0.003);
        RR_CHECK(wm.Counts().runs == 2);
        RR_CHECK(std::fabs(f.back().shown - f.back().glass) <= 0.0035);
    }
    // The pane grows 2 cm down by calibration in the middle of the run: the glass's v does not change, nor does the water.
    {
        Scenario s = Lowering(55.0);
        s.growAt = 2.0;
        s.grow = 0.02;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        // Along the run (as in SteadyRunHasNoSteps: after the glass stops, the water drawn three frames late still moves).
        double worst = 0.0;
        for (const Frame& x : f)
            if (x.tDraw >= 1.6 && x.tDraw < s.holds[0].t1) worst = std::max(worst, std::fabs(x.step - x.glassStep));
        std::printf("    pane grows 2 cm mid-run: |water step - glass step| at most %.2f mm\n", 1e3 * worst);
        RR_CHECK(worst <= 0.0015);
        RR_CHECK(wm.Counts().runs == 1);
    }
}

// The condensation's glass (Prompt, PromptReach). The user, 2026-11-10: with the window opened and closed right away "a condensação
// não acompanha o suficiente ficando um pouco para trás". The follower may not step: after a turn back it waits for the stop and for
// a new run to be confirmed, then catches up at half again the glass's speed.
RR_TEST(WindowMotion_PromptTopFollowsATurnBack) {
    for (double fps : {30.0, 60.0, 144.0}) {
        Scenario s;
        s.fps = fps;
        const double down = 0.06 / 0.152; // 6 cm down, then up at once until it is closed
        s.holds = {{1.0, 1.0 + down, 0.152}, {1.0 + down, 2.5, -0.154}};
        s.duration = 4.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        // While the glass rises: how far its top stands above the followed top, above the prompt top, and above the veil's cut (the
        // higher of the two and the reach, cut only while the follower shows the glass down) - and for how long by over a centimetre.
        double followerUnder = 0.0, promptUnder = 0.0, cutUnder = -1.0, followerS = 0.0, promptS = 0.0, promptOff = 0.0;
        for (const Frame& x : f) {
            if (x.t < 0.5) continue;
            promptOff = std::max(promptOff, std::fabs(x.prompt - x.glass));
            if (x.tDraw < 1.0 + down || x.tDraw > 2.2) continue;
            followerUnder = std::max(followerUnder, x.glass - x.shown);
            promptUnder = std::max(promptUnder, x.glass - x.prompt);
            if (x.glass - x.shown > 0.01) followerS += x.dt;
            if (x.glass - x.prompt > 0.01) promptS += x.dt;
            if (x.lowered) cutUnder = std::max(cutUnder, x.glass - (std::max(x.shown, x.prompt) + x.reach));
        }
        std::printf("    6 cm down and up at once, %3.0f fps: the rising glass's top above the followed top %.1f mm (over 1 cm for %.2f s), above the "
                    "prompt top %.1f mm (%.2f s), above the veil's cut %.1f mm; prompt off the glass %.1f mm at most; reach %.1f mm\n",
                    fps, 1e3 * followerUnder, followerS, 1e3 * promptUnder, promptS, 1e3 * cutUnder, 1e3 * promptOff, 1e3 * f.back().reach);
        RR_CHECK(followerUnder >= 0.02);            // what the veil showed as a clear strip
        RR_CHECK(cutUnder <= 0.004);                // the cut's own soft edge starts 4 mm above it
        // The prompt top is the readings': behind the rising glass by its way over their age and the frame it is drawn on (at 30
        // frames a second that alone is over a centimetre for the whole rise), and by the grain of a turn back on top.
        RR_CHECK(promptUnder <= 0.6 * followerUnder);
        RR_CHECK(promptUnder <= 0.154 * (wm.Latency() + 2.0 / fps) + 0.008);
        if (fps >= 60.0) RR_CHECK(promptS <= 0.5 * followerS);
        RR_CHECK(promptOff <= 0.03);
        RR_CHECK(std::fabs(f.back().prompt - f.back().glass) <= 0.0035 && wm.Closed());
    }
    // A steady lowering and raising: the prompt top is where the follower's is, within the catching up.
    {
        Scenario s;
        s.holds = {{1.0, 3.0, 0.152}, {4.0, 6.5, -0.154}};
        s.duration = 8.0;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        double off = 0.0, under = -1.0;
        for (const Frame& x : f) {
            if (x.t < 0.5) continue;
            if (x.tDraw > 1.4 && x.tDraw < 3.0) off = std::max(off, std::fabs(x.prompt - x.shown));
            if (x.tDraw > 4.4 && x.tDraw < 5.9) off = std::max(off, std::fabs(x.prompt - x.shown));
            if (x.lowered) under = std::max(under, x.glass - (std::max(x.shown, x.prompt) + x.reach));
        }
        std::printf("    steady runs: prompt top within %.1f mm of the followed top along them; the glass above the veil's cut by %.1f mm at most\n",
                    1e3 * off, 1e3 * under);
        RR_CHECK(off <= 0.006);
        RR_CHECK(under <= 0.004);
    }
    // Still glass, closed and half open, parked and through the camera's error while driving: the prompt top is the level but for the
    // readings beyond the tolerance, which are few; a closed glass's never leaves the closed top by more than the noise.
    for (double d0 : {0.0, 0.3}) {
        for (double ar : {0.0, 0.010}) {
            Scenario s;
            s.d0 = d0;
            s.arSigma = ar;
            s.white = ar > 0.0 ? s.quantum : 0.0015;
            s.duration = 120.0;
            s.seed = static_cast<std::uint32_t>(7 + d0 * 10.0 + ar * 1000.0);
            WindowMotion wm;
            const auto f = Run(s, &wm);
            int n = 0, off = 0;
            double worst = 0.0;
            for (const Frame& x : f) {
                if (x.t < 2.0) continue;
                ++n;
                const double d = std::fabs(x.prompt - x.shown);
                off += d > 0.001 ? 1 : 0;
                worst = std::max(worst, d);
            }
            std::printf("    still glass %s, %s: prompt top off the followed top in %d of %d frames (%.2f %%), by %.1f mm at most\n",
                        d0 > 0.0 ? "half open" : "closed", ar > 0.0 ? "driving noise" : "parked", off, n, 100.0 * off / std::max(n, 1), 1e3 * worst);
            RR_CHECK(off <= (ar > 0.0 ? 0.05 : 0.005) * n);
            RR_CHECK(worst <= (ar > 0.0 ? 0.045 : 0.012));
        }
    }
}

// A key tapped and the other one held at once, the glass a few centimetres down and closed again (session 145d, 2026-11-10: a tap of
// 0.27 s at 117 frames a second). The run was confirmed as the glass turned; the line, refitted over the way down and the way
// back, lay almost flat and pointed up; the closed readings then showed its end stop and the follower went there at the line's own
// speed, a third of a millimetre a second: the water's top stood 25 mm under the closed glass's until the next key (4.7 s later in
// that session), the window taken for lowered all the while.
RR_TEST(WindowMotion_ShortTapsEndClosed) {
    int cases = 0, late = 0, open = 0;
    double worst = 0.0, worstAt = 0.0, worstFps = 0.0;
    for (double fps : {30.0, 60.0, 117.0, 144.0})
        for (int k = 0; k <= 45; ++k)
            for (std::uint32_t seed : {1u, 2u, 3u, 4u}) {
                const double tap = 0.15 + 0.01 * k; // the key down for this long: 2 to 9 cm of glass
                Scenario s;
                s.fps = fps;
                s.seed = seed + static_cast<std::uint32_t>(k) * 10u;
                s.holds = {{1.0, 1.0 + tap, 0.152}, {1.0 + tap, 1.0 + tap + 1.2, -0.154}};
                s.duration = 1.0 + tap + 2.6;
                WindowMotion wm;
                const auto f = Run(s, &wm);
                // A second after the glass is closed again (it rises a little faster than it went down): the follower shows it closed.
                const double closedAt = 1.0 + tap + tap * 0.152 / 0.154;
                double off = 0.0;
                for (const Frame& x : f)
                    if (x.tDraw >= closedAt + 1.0) off = std::max(off, std::fabs(x.shown - x.glass));
                ++cases;
                late += off > 0.0035 ? 1 : 0;
                open += wm.Closed() ? 0 : 1;
                if (off > 0.0035 || !wm.Closed())
                    std::printf("      tap of %.2f s at %.0f fps, seed %u: %.1f mm off, %s, line speed %+.4f m/s, travel shown %.1f mm, %llu runs, %llu stops\n",
                                tap, fps, s.seed, 1e3 * off, wm.Current() == WindowMotion::State::Moving ? "moving" : (wm.Closed() ? "closed" : "still"),
                                wm.Speed(), 1e3 * wm.Travel(), static_cast<unsigned long long>(wm.Counts().runs),
                                static_cast<unsigned long long>(wm.Counts().stops));
                if (off > worst) {
                    worst = off;
                    worstAt = tap;
                    worstFps = fps;
                }
            }
    std::printf("    taps of 0.15 to 0.60 s at 30 to 144 fps: %d cases, %d with the water over 3.5 mm off the closed glass a second after it "
                "closed, %d not closed at the end; worst %.1f mm (a tap of %.2f s at %.0f fps)\n",
                cases, late, open, 1e3 * worst, worstAt, worstFps);
    RR_CHECK(late == 0);
    RR_CHECK(open == 0);
}

RR_TEST(WindowMotion_ClosedTopFromTheFrame) {
    // The pane reaches 10 cm above the closed glass (its top was cut and extended to the typical size): the closed top is learnt
    // where the glass meets the frame, and the travel is measured from it - not from the pane's top less its margin.
    {
        Scenario s = Lowering(55.0);
        s.closedTop = s.paneH - 0.13;
        s.travelMax = s.closedTop;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        RR_CHECK(wm.ClosedTopLearnt());
        RR_CHECK_NEAR(wm.ClosedTop(), s.bottomV + s.closedTop, 0.003);
        RR_CHECK_NEAR(wm.Travel(), 0.44, 0.004);
        RR_CHECK(Measure(f, 1.0, s.holds[0].t1, 1.0).excessMax <= 0.005);
    }
    // The closed glass goes on 8 cm above the pane's top (no frame in view): closed without a frame; the water follows the travel
    // the pane shows.
    {
        Scenario s = Lowering(55.0);
        s.closedTop = s.paneH + 0.08;
        s.travelMax = s.closedTop;
        WindowMotion wm;
        const auto f = Run(s, &wm);
        RR_CHECK(!wm.ClosedTopLearnt());
        const Metrics m = Measure(f, 1.0 + 0.11 / 0.152, s.holds[0].t1, 1.0);
        Print("closed glass above the pane", m);
        RR_CHECK(m.finalErr <= 0.0035);
        RR_CHECK(m.excessMax <= 0.0075);
    }
}

RR_TEST(WindowMotion_PausedAndPlaced) {
    WindowMotion wm;
    WindowSample c{0.0, WindowEdgeKind::Edge, 1.5, false, 1.0, 1.84};
    for (int i = 0; i < 3; ++i) {
        c.time = i * 0.02;
        wm.Add(c);
    }
    RR_CHECK(wm.Known());
    RR_CHECK_NEAR(wm.Advance(0.05, 0.0), 0.0, 1e-12); // a fresh window's first readings move no water
    RR_CHECK_NEAR(wm.Shown(), 1.5, 1e-12);
    // dt 0: nothing moves whatever the readings.
    for (int i = 0; i < 50; ++i) {
        wm.Add({0.06, WindowEdgeKind::Edge, 1.2, false, 1.0, 1.84});
        RR_CHECK_NEAR(wm.Advance(0.06, 0.0), 0.0, 1e-12);
    }
    RR_CHECK_NEAR(wm.Shown(), 1.5, 1e-12);
    // rain_lab's fixed glass: placed without moving the water.
    wm.Place(1.3, false, 1.0, 1.84);
    RR_CHECK_NEAR(wm.Shown(), 1.3, 1e-12);
    RR_CHECK_NEAR(wm.Advance(0.1, 0.02), 0.0, 1e-12);
    wm.Place(0.0, true, 1.0, 1.84);
    RR_CHECK(wm.Closed());
    RR_CHECK_NEAR(wm.Shown(), 1.84 - kPaneMargin, 1e-12);
}

RR_TEST(WindowMotion_RowCarrySumsExactly) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> uni(-0.004, 0.006);
    for (double row : {0.0014, 0.0043, 0.0058, 0.013}) {
        RowCarry c;
        double sum = 0.0;
        long rows = 0, shifts = 0;
        for (int i = 0; i < 10000; ++i) {
            const double m = uni(rng);
            sum += m;
            const int k = c.Take(m, row);
            rows += k;
            shifts += k != 0 ? 1 : 0;
            RR_CHECK(std::fabs(c.residual) < row);
        }
        RR_CHECK_NEAR(rows * row + c.residual, sum, 1e-9);
        (void)shifts;
    }
    // To and fro under a row: no shift at all (each shift drops the row that leaves the pane).
    RowCarry c;
    int shifts = 0;
    for (int i = 0; i < 1000; ++i) shifts += c.Take(i % 2 ? 0.003 : -0.003, 0.004) != 0 ? 1 : 0;
    RR_CHECK(shifts == 0);
}

// The game's own rain pane driving the follower (WindowMotion::Drive, 2026-11-12): the glass goes 55 mm down in the door's seal before its
// edge shows, at 0.2 m/s. The water moves with the glass from its first millimetre, never more than a frame's cap from it; the top the
// follower shows (where the water is cut) stays at the closed top while the glass is in the seal, then is its edge out of the seal.
RR_TEST(WindowMotion_DrivenByTheGamePane) {
    WindowMotion wm;
    const double bottom = 1.0, top = 1.84, closedTop = top - kPaneMargin, seal = 0.055;
    WindowSample closed;
    closed.kind = WindowEdgeKind::Closed;
    closed.frame = true;
    closed.paneBottomV = bottom;
    closed.paneTopV = top;
    double t = 0.0;
    const double dt = 1.0 / 120.0;
    for (int i = 0; i < 60; ++i) {
        t += dt;
        closed.time = t;
        closed.edgeV = closedTop;
        wm.Add(closed);
        wm.Drive(t, 0.0, seal);
        wm.Advance(t, dt);
    }
    RR_CHECK(wm.Driven());
    RR_CHECK(wm.Closed());
    double water = 0.0, glass = 0.0, worst = 0.0, worstStep = 0.0;
    const double start = t;
    for (int i = 0; i < 150; ++i) { // 1.25 s down at 0.2 m/s, then still
        t += dt;
        glass = std::min(0.2 * (t - start), 0.2);
        // its sample two frames old, as the game's constants come back
        const double sampleT = t - 2.0 * dt;
        wm.Drive(sampleT, std::min(0.2 * std::max(sampleT - start, 0.0), 0.2), seal);
        const double step = wm.Advance(t, dt);
        water += step;
        worstStep = std::max(worstStep, std::fabs(step));
        if (t - start > 0.1) worst = std::max(worst, std::fabs(water - glass));
        const double shownTravel = closedTop - wm.Shown();
        if (glass < seal - 0.01) RR_CHECK(shownTravel < 0.01);                  // the edge still in the seal: no cut
        if (glass > seal + 0.02 && t - start > 0.1) RR_CHECK_NEAR(shownTravel, water - seal, 0.004); // its edge out of the seal
    }
    RR_CHECK(worst < 0.006);                    // the water within 6 mm of the glass, from its first tenth of a second
    RR_CHECK(worstStep < 0.2 * 2.0 * dt + 0.0021); // never a jump
    RR_CHECK_NEAR(water, 0.2, 0.003);
    RR_CHECK(!wm.Closed());
    // The samples stop (the window looked away from): the follower holds where they left the glass.
    const double held = wm.Shown();
    for (int i = 0; i < 60; ++i) {
        t += dt;
        wm.Advance(t, dt);
    }
    RR_CHECK(!wm.Driven());
    RR_CHECK_NEAR(wm.Shown(), held, 1e-9);
}
