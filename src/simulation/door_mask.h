#pragma once
// The glass of a door window that slides inside fixed glass, learnt from where the game's own raindrops live on its pane.
//
// A bus's driver window (the DLC's MAN Lion's Coach: l_op_w, 0.58 x 0.81 m, inside the fixed l_st_w) is a pane with a mask of the
// vehicle's definition (mask_texture): the sliding glass's front edge is curved, and the game lays no raindrop outside it. The mask is
// not bound when the game draws the pane's drops (session sw15, 2026-11-12: the draw's pixel shader has one texture, every pane's; its
// vertex shader three 128 x 128 float textures of the pane's own - the drops' state, render targets of the game's simulation). The state
// holds each drop's place on the pane (x, y in metres from its centre; a dead drop's x is 65504), and the live drops lie inside the mask
// only (session sw16: 4884 live drops of 16384 drew the curved edge). A few snapshots of it, a cell counted as glass when drops lived
// in it in a third of them, give the mask at kCell.
//
// The user, 2026-11-12: "o outro pedaço da janela tá mal identificado ... o mapeamento do outro vidro que não desce tá errado" - the
// window's rectangle held the tip of the fixed glass in front of the curved edge, and its water went down with the sliding glass.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rr::sim {

class DoorMaskGrid {
public:
    static constexpr double kCell = 0.02;   // m
    // Snapshots with drops before the mask is built, and refined after: with 8, in a moderate rain on another bus, a third of its cells
    // had seen no drop - the mask's edge in steps, holes in it, and the glass there without water (the user's picture, 2026-11-13).
    static constexpr int kSnapshots = 24;
    static constexpr int kRebuildEvery = 24; // snapshots between two builds while refining
    static constexpr int kMaxSnapshots = 96; // refined no further
    static constexpr int kMinLive = 300;    // live drops for a snapshot to count (no rain in the game: none)
    static constexpr double kSlack = 0.03;  // m past the pane's rectangle a live drop may lie

    void Reset(double halfX, double halfY) {
        *this = DoorMaskGrid{};
        hx_ = halfX;
        hy_ = halfY;
        gx_ = std::clamp(static_cast<int>(std::ceil(2.0 * halfX / kCell)), 1, 128);
        gy_ = std::clamp(static_cast<int>(std::ceil(2.0 * halfY / kCell)), 1, 128);
        seen_.assign(static_cast<size_t>(gx_) * gy_, 0);
    }

    // One snapshot of the drops' state: `count` texels of four floats, x and y first. False: the texels are no such state (live drops
    // outside the pane) - the grid has failed for good.
    bool Add(const float* texels, size_t count) {
        if (failed_ || seen_.empty()) return false;
        std::vector<std::uint8_t> now(seen_.size(), 0);
        size_t live = 0, outside = 0;
        for (size_t i = 0; i < count; ++i) {
            const double x = texels[i * 4], y = texels[i * 4 + 1];
            if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 50.0 || std::fabs(y) > 50.0) continue; // dead
            if (x == 0.0 && y == 0.0) continue;                                                                  // never used
            ++live;
            if (std::fabs(x) > hx_ + kSlack || std::fabs(y) > hy_ + kSlack) {
                ++outside;
                continue;
            }
            const int cx = std::clamp(static_cast<int>((x + hx_) / kCell), 0, gx_ - 1);
            const int cy = std::clamp(static_cast<int>((hy_ - y) / kCell), 0, gy_ - 1); // row 0: the pane's +y end
            now[static_cast<size_t>(cy) * gx_ + cx] = 1;
        }
        lastLive_ = live;
        if (live < static_cast<size_t>(kMinLive)) return true; // no rain to speak of: not counted
        if (outside * 20 > live) {
            failed_ = true;
            return false;
        }
        for (size_t c = 0; c < seen_.size(); ++c) seen_[c] = static_cast<std::uint16_t>(seen_[c] + now[c]);
        ++snapshots_;
        return true;
    }

    bool Ready() const { return !failed_ && snapshots_ >= kSnapshots; }
    bool Refining() const { return !failed_ && snapshots_ < kMaxSnapshots; }
    // The mask handed on (Build ORs it in: a cell once glass stays glass while the mask is refined).
    void Commit(const std::vector<std::uint8_t>& mask) { committed_ = mask; }
    bool Failed() const { return failed_; }
    int Snapshots() const { return snapshots_; }
    size_t LastLive() const { return lastLive_; }
    int Width() const { return gx_; }
    int Height() const { return gy_; }

    // The mask: Width() x Height() cells, row 0 the pane's +y end, column 0 its -x end; 255 glass, 0 none. A cell is glass when drops
    // lived in it in an eighth of the snapshots (two at least); a lone empty cell among glass is glass (no drop happened to be there);
    // and the sliding glass is one piece, each row and each column of it one run (its curved edge cuts a corner, never a notch): the
    // cells between a row's or a column's first and last glass are glass. With what was handed on before (Commit).
    std::vector<std::uint8_t> Build() const {
        std::vector<std::uint8_t> m(seen_.size(), 0);
        const int need = std::max(2, snapshots_ / 8);
        for (size_t c = 0; c < seen_.size(); ++c) m[c] = seen_[c] >= need ? 255 : 0;
        std::vector<std::uint8_t> out = m;
        for (int y = 0; y < gy_; ++y)
            for (int x = 0; x < gx_; ++x) {
                if (m[static_cast<size_t>(y) * gx_ + x]) continue;
                int around = 0;
                if (x > 0 && m[static_cast<size_t>(y) * gx_ + x - 1]) ++around;
                if (x + 1 < gx_ && m[static_cast<size_t>(y) * gx_ + x + 1]) ++around;
                if (y > 0 && m[static_cast<size_t>(y - 1) * gx_ + x]) ++around;
                if (y + 1 < gy_ && m[static_cast<size_t>(y + 1) * gx_ + x]) ++around;
                if (around >= 3) out[static_cast<size_t>(y) * gx_ + x] = 255;
            }
        for (int pass = 0; pass < 2; ++pass) {
            for (int y = 0; y < gy_; ++y) {
                int a = -1, b = -1;
                for (int x = 0; x < gx_; ++x)
                    if (out[static_cast<size_t>(y) * gx_ + x]) { if (a < 0) a = x; b = x; }
                for (int x = a; a >= 0 && x <= b; ++x) out[static_cast<size_t>(y) * gx_ + x] = 255;
            }
            for (int x = 0; x < gx_; ++x) {
                int a = -1, b = -1;
                for (int y = 0; y < gy_; ++y)
                    if (out[static_cast<size_t>(y) * gx_ + x]) { if (a < 0) a = y; b = y; }
                for (int y = a; a >= 0 && y <= b; ++y) out[static_cast<size_t>(y) * gx_ + x] = 255;
            }
        }
        if (committed_.size() == out.size())
            for (size_t c = 0; c < out.size(); ++c) out[c] = std::max(out[c], committed_[c]);
        return out;
    }

    // Share of the cells that are glass (0..1), for the log.
    double Cover() const {
        const std::vector<std::uint8_t> m = Build();
        size_t n = 0;
        for (const std::uint8_t v : m) n += v ? 1 : 0;
        return m.empty() ? 0.0 : static_cast<double>(n) / static_cast<double>(m.size());
    }

private:
    double hx_ = 0.0, hy_ = 0.0;
    int gx_ = 0, gy_ = 0, snapshots_ = 0;
    size_t lastLive_ = 0;
    bool failed_ = false;
    std::vector<std::uint16_t> seen_;
    std::vector<std::uint8_t> committed_;
};

// The mask as the shaders read it: `scale` texels a cell, each the cells round it weighted by a Gaussian of `sigma` cells (the grid's
// edge carried on outward). Read at 0.5 with bilinear filtering, the 2 cm cells left a slanted or curved edge in steps - the sliding
// glass's top in teeth a cell high, its water and veil cut along them (the Volvo 9700's driver window, the user's picture of
// 2026-11-13: "outro ônibus que ficou bugado"); the 0.5 line of this field runs along the edge itself.
inline std::vector<std::uint8_t> SmoothMask(const std::vector<std::uint8_t>& cells, int w, int h, int scale, double sigma) {
    std::vector<std::uint8_t> out;
    if (w <= 0 || h <= 0 || scale <= 0 || cells.size() < static_cast<std::size_t>(w) * h) return out;
    const int fw = w * scale, fh = h * scale;
    out.resize(static_cast<std::size_t>(fw) * fh);
    const int reach = static_cast<int>(std::ceil(3.0 * sigma));
    for (int fy = 0; fy < fh; ++fy)
        for (int fx = 0; fx < fw; ++fx) {
            const double cx = (fx + 0.5) / scale - 0.5, cy = (fy + 0.5) / scale - 0.5; // in cell units, cell centres at integers
            const int x0 = static_cast<int>(std::floor(cx)), y0 = static_cast<int>(std::floor(cy));
            double sum = 0.0, wsum = 0.0;
            for (int y = y0 - reach; y <= y0 + reach + 1; ++y)
                for (int x = x0 - reach; x <= x0 + reach + 1; ++x) {
                    const double dx = x - cx, dy = y - cy;
                    const double wgt = std::exp(-(dx * dx + dy * dy) / (2.0 * sigma * sigma));
                    const int sx = std::clamp(x, 0, w - 1), sy = std::clamp(y, 0, h - 1);
                    sum += wgt * cells[static_cast<std::size_t>(sy) * w + sx];
                    wsum += wgt;
                }
            out[static_cast<std::size_t>(fy) * fw + fx] = static_cast<std::uint8_t>(std::clamp(sum / std::max(wsum, 1e-9) + 0.5, 0.0, 255.0));
        }
    return out;
}

} // namespace rr::sim
