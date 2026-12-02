#include "simulation/window_reading.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

namespace {

constexpr std::uint32_t kMinSamples = 8; // per band; one pixel in 16 is sampled
// Closed glass meets the frame with nothing open between them: open samples between the top glass band and the frame worth
// this share of that band's samples (about 2 mm of a 26 mm band) are a window lowered by a few millimetres.
constexpr double kOpenShare = 0.08;

enum class Band { Unknown, Glass, Open, Frame };

std::uint32_t Samples(const WindowProfile& p, int b) { return p.glass[b] + p.open[b] + p.frame[b]; }

Band Classify(const WindowProfile& p, int b) {
    const std::uint32_t n = Samples(p, b);
    if (n < kMinSamples) return Band::Unknown;
    if (p.glass[b] * 2 >= n) return Band::Glass;
    return p.open[b] >= p.frame[b] ? Band::Open : Band::Frame;
}

// The covered share of the band's height that is glass: its samples are spread evenly over the band.
double GlassFraction(const WindowProfile& p, int b) {
    if (b < 0 || b >= kWindowBands) return 0.0;
    const std::uint32_t n = Samples(p, b);
    return n >= kMinSamples ? static_cast<double>(p.glass[b]) / n : 0.0;
}

} // namespace

WindowEdge WindowGlassEdge(const WindowProfile& p, double paneHeight) {
    WindowEdge out;
    Band s[kWindowBands];
    int lowest = -1, highest = -1;
    for (int b = 0; b < kWindowBands; ++b) {
        s[b] = Classify(p, b);
        if (s[b] == Band::Unknown) continue;
        if (lowest < 0) lowest = b;
        highest = b;
    }
    if (lowest < 0) return out;
    const double bandH = paneHeight / kWindowBands;
    auto glassRunBelow = [&](int top) {
        int b = top;
        while (b >= 0 && s[b] == Band::Glass) --b;
        return std::pair{top - b, b < lowest}; // its length, and whether it reaches down to the lowest band seen
    };
    // The edge crosses band e or e + 1: their glass fractions are the covered parts of their heights.
    auto topAt = [&](int e) { return std::clamp(bandH * (e + GlassFraction(p, e) + GlassFraction(p, e + 1)), bandH * e, bandH * (e + 2)); };
    // The edge: the highest glass band with an opening right above it, on top of a glass run at least three bands tall
    // or reaching down to the lowest band seen (the little left of a window that is nearly down). A strip at the top of
    // the frame has nothing open above it; the mirror's opening has no glass run under it.
    for (int e = kWindowBands - 2; e >= 0; --e) {
        if (s[e] != Band::Glass || s[e + 1] != Band::Open) continue;
        const auto [run, toBottom] = glassRunBelow(e);
        if (run < 3 && !toBottom) continue;
        out.kind = WindowEdgeKind::Edge;
        out.top = topAt(e);
        return out;
    }
    // Glass up to the frame: the window is closed and its top edge is where the frame begins - unless the samples between the
    // glass and the frame show an opening (a window lowered by less than a band: no band is open yet).
    for (int e = kWindowBands - 2; e >= 0; --e) {
        if (s[e] != Band::Glass || s[e + 1] != Band::Frame || glassRunBelow(e).first < 3) continue;
        const double open = static_cast<double>(p.open[e]) + p.open[e + 1];
        const bool opening = open >= std::max(static_cast<double>(kMinSamples), kOpenShare * Samples(p, e));
        out.kind = opening ? WindowEdgeKind::Edge : WindowEdgeKind::Closed;
        out.top = topAt(e);
        out.frame = !opening;
        return out;
    }
    // No edge in view: closed when glass runs up to the top of the pane (the closed glass may go on above it)...
    if (highest >= kWindowBands - 2 && s[highest] == Band::Glass && glassRunBelow(highest).first >= 3) {
        out.kind = WindowEdgeKind::Closed;
        out.top = bandH * (highest + GlassFraction(p, highest));
        return out;
    }
    // ...all the way down when the pane's lower half is seen open with no glass below the top strip: the glass's top edge is
    // at the bottom of the lowest band seen, or lower.
    int openLow = 0;
    for (int b = 0; b < kWindowBands - 3; ++b) {
        if (s[b] == Band::Glass) return out;
        if (s[b] == Band::Open && b < kWindowBands / 2) ++openLow;
    }
    if (openLow >= 4) {
        out.kind = WindowEdgeKind::Down;
        out.top = bandH * lowest;
    }
    return out;
}

std::optional<double> WindowGlassTop(const WindowProfile& p, double paneHeight) {
    const WindowEdge e = WindowGlassEdge(p, paneHeight);
    switch (e.kind) {
    case WindowEdgeKind::Edge: return e.top;
    case WindowEdgeKind::Closed: return paneHeight;
    case WindowEdgeKind::Down: return 0.0;
    case WindowEdgeKind::None: break;
    }
    return std::nullopt;
}

std::string WindowProfileText(const WindowProfile& p) {
    std::string t(kWindowBands, '.');
    for (int b = 0; b < kWindowBands; ++b) {
        const Band s = Classify(p, b);
        t[b] = s == Band::Glass ? 'G' : (s == Band::Open ? 'o' : (s == Band::Frame ? 'f' : '.'));
    }
    return t;
}

WindowProfile SyntheticWindowProfile(double paneHeight, double glassTop, double closedTop, int from, int to, std::uint32_t perBand) {
    WindowProfile p;
    const double bandH = paneHeight / kWindowBands;
    auto overlap = [](double a0, double a1, double b0, double b1) { return std::max(0.0, std::min(a1, b1) - std::max(a0, b0)); };
    for (int b = std::max(from, 0); b <= std::min(to, kWindowBands - 1); ++b) {
        const double y0 = b * bandH, y1 = y0 + bandH;
        const double g = overlap(y0, y1, 0.0, glassTop) / bandH;
        const double o = overlap(y0, y1, glassTop, std::max(glassTop, closedTop)) / bandH;
        p.glass[b] = static_cast<std::uint32_t>(std::lround(g * perBand));
        p.open[b] = std::min(perBand - p.glass[b], static_cast<std::uint32_t>(std::lround(o * perBand)));
        p.frame[b] = perBand - p.glass[b] - p.open[b];
    }
    return p;
}

void WindowGlassMap::Add(const WindowCells& cells) {
    for (size_t i = 0; i < glass_.size(); ++i) {
        const float g = static_cast<float>(cells.glass[i]), n = g + static_cast<float>(cells.other[i]);
        if (n <= 0.0f) continue; // not seen this frame: kept as it was
        glass_[i] = glass_[i] * kFade + g;
        seen_[i] = seen_[i] * kFade + n;
    }
}

void WindowGlassMap::Forget() {
    glass_.fill(0.0f);
    seen_.fill(0.0f);
}

double WindowGlassMap::Share(int u, int v) const {
    if (u < 0 || u >= kWindowMapU || v < 0 || v >= kWindowMapV) return -1.0;
    const size_t i = static_cast<size_t>(v) * kWindowMapU + static_cast<size_t>(u);
    return seen_[i] >= kMinSamples ? static_cast<double>(glass_[i] / seen_[i]) : -1.0;
}

bool WindowGlassMap::Glass(double fu, double fv, bool unknown) const {
    if (!(fu >= 0.0 && fu < 1.0 && fv >= 0.0 && fv < 1.0)) return unknown;
    const double s = Share(static_cast<int>(fu * kWindowMapU), static_cast<int>(fv * kWindowMapV));
    return s < 0.0 ? unknown : s >= kGlassShare;
}

int WindowGlassMap::KnownCells() const {
    int n = 0;
    for (float s : seen_) n += s >= kMinSamples ? 1 : 0;
    return n;
}

int WindowGlassMap::GlassCells() const { return GlassCellsAbove(-1.0); }

bool WindowGlassMap::ColumnTop(int u, double& fv) const {
    for (int v = kWindowMapV - 1; v >= 0; --v) {
        const double s = Share(u, v);
        if (s < 0.0) return false; // not seen: what lies below it says nothing about the top
        if (s >= 0.2) {
            fv = (v + std::min(1.0, s)) / kWindowMapV;
            return true;
        }
    }
    return false;
}

bool WindowGlassMap::TopShape(std::array<float, kWindowMapU>& shape) const {
    shape.fill(0.0f);
    std::array<double, kWindowMapU> top{};
    std::array<bool, kWindowMapU> ok{};
    std::array<double, kWindowMapU> sorted{};
    int n = 0;
    for (int u = 0; u < kWindowMapU; ++u) {
        ok[u] = ColumnTop(u, top[u]);
        if (ok[u]) sorted[n++] = top[u];
    }
    if (n * 4 < kWindowMapU * 3) return false;
    std::sort(sorted.begin(), sorted.begin() + n);
    const double median = sorted[n / 2];
    // Columns that cannot tell take the nearest one that can.
    for (int u = 0; u < kWindowMapU; ++u) {
        if (ok[u]) continue;
        for (int d = 1; d < kWindowMapU; ++d) {
            if (u - d >= 0 && ok[u - d]) { top[u] = top[u - d]; break; }
            if (u + d < kWindowMapU && ok[u + d]) { top[u] = top[u + d]; break; }
        }
    }
    for (int u = 0; u < kWindowMapU; ++u) {
        const double a = top[std::max(u - 1, 0)], b = top[u], c = top[std::min(u + 1, kWindowMapU - 1)];
        shape[u] = static_cast<float>((a + 2.0 * b + c) / 4.0 - median);
    }
    return true;
}

int WindowGlassMap::GlassCellsAbove(double fv) const {
    int n = 0;
    for (int v = 0; v < kWindowMapV; ++v) {
        if ((v + 0.5) / kWindowMapV <= fv) continue;
        for (int u = 0; u < kWindowMapU; ++u) n += Share(u, v) >= kGlassShare ? 1 : 0;
    }
    return n;
}

} // namespace rr::sim
