#include "simulation/sheet_reference.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "common/sheet_deposit.hlsli"

namespace rr::sim {

using hlsl::float2;
using hlsl::float4;
using hlsl::SheetFace;

SheetReference::SheetReference(const SheetRefConfig& cfg) : cfg_(cfg) {
    const size_t n = static_cast<size_t>(cfg_.nx) * cfg_.ny;
    h_.assign(n, 0.0f);
    film_.assign(n, 0.0f);
    turb_.assign(n, 0.0f);
    impact_.assign(n, 0.0f);
    dcos_.assign(n, cfg_.dcos);
    dirt_.assign(n, 0.0f);
    pinned_.assign(n, 0);
    shear_.assign(n, float2(0.0f, 0.0f));
    if (cfg_.pinMap) {
        // The glass's own maps, from glass-space hashes as the GPU builds them (positions from the bottom-left corner).
        for (int j = 0; j < cfg_.ny; ++j)
            for (int i = 0; i < cfg_.nx; ++i) {
                const float2 m = hlsl::SheetPinMap(float2((i + 0.5f) * cfg_.dx, (j + 0.5f) * cfg_.dy), cfg_.seed);
                const int c = Index(i, j);
                dcos_[c] = cfg_.dcos * m.x;
                dirt_[c] = m.y;
                pinned_[c] = hlsl::SheetPinned(m.y) ? 1 : 0;
            }
    }
    // Column and row of the inner cell under each padded position (wrapped when periodic, -1 off the glass).
    auto map = [&](int k, int n) { return cfg_.periodic ? (k % n + n) % n : (k >= 0 && k < n ? k : -1); };
    colMap_.resize(static_cast<size_t>(cfg_.nx) + 2 * kHalo);
    rowMap_.resize(static_cast<size_t>(cfg_.ny) + 2 * kHalo);
    for (int i = -kHalo; i < cfg_.nx + kHalo; ++i) colMap_[i + kHalo] = map(i, cfg_.nx);
    for (int j = -kHalo; j < cfg_.ny + kHalo; ++j) rowMap_[j + kHalo] = map(j, cfg_.ny);
    pw_ = cfg_.nx + 2 * kHalo;
    hp_.assign(static_cast<size_t>(pw_) * (cfg_.ny + 2 * kHalo), 0.0f);
    p_.assign(n, 0.0f);
    ret_.assign(n, float4(0.0f));
    lambda_.assign(n, 1.0f);
    courant_.assign(n, 1.0f);
    hole_.assign(n, hlsl::SheetHole{});
    strike_.assign(n, 0);
    strikeDepth_.assign(n, 0.0f);
    push_.assign(n, 1.0f);
    rimCell_.assign(n, 0);
    ridgeCell_.assign(n, 0);
    isolated_.assign(n, 0);
    fx_.assign(static_cast<size_t>(cfg_.nx + 1) * cfg_.ny, 0.0f);
    fy_.assign(static_cast<size_t>(cfg_.nx) * (cfg_.ny + 1), 0.0f);
}

void SheetReference::SetShear(float2 tau) {
    std::fill(shear_.begin(), shear_.end(), tau);
    shearDirty_ = true;
}

void SheetReference::SetGravity(float2 gravity, float gravityPerp) {
    cfg_.gravity = gravity;
    cfg_.gravityPerp = gravityPerp;
    shearDirty_ = true;
}

int SheetReference::Cell(int i, int j) const {
    const int ci = colMap_[i + kHalo], cj = rowMap_[j + kHalo];
    return (ci | cj) < 0 ? -1 : cj * cfg_.nx + ci;
}

bool SheetReference::WetOrFrame(int i, int j) const {
    return Cell(i, j) < 0 || hp_[static_cast<size_t>(j + kHalo) * pw_ + i + kHalo] >= hlsl::kSheetWetDepth;
}

void SheetReference::FillPadded() {
    for (int j = 0; j < cfg_.ny + 2 * kHalo; ++j) {
        float* row = &hp_[static_cast<size_t>(j) * pw_];
        const int cj = rowMap_[j];
        if (cj < 0) {
            std::fill(row, row + pw_, 0.0f);
            continue;
        }
        const float* src = &h_[static_cast<size_t>(cj) * cfg_.nx];
        for (int i = 0; i < pw_; ++i) row[i] = colMap_[i] >= 0 ? src[colMap_[i]] : 0.0f;
    }
}

void SheetReference::UpdateFaces() {
    const int nx = cfg_.nx, ny = cfg_.ny;
    // A glass-edge face takes its inner cell's shear.
    auto tauAt = [&](int i, int j) {
        int c = Cell(i, j);
        if (c < 0) c = Index(std::clamp(i, 0, nx - 1), std::clamp(j, 0, ny - 1));
        return shear_[c];
    };
    faceX_.resize(static_cast<size_t>(nx + 1) * ny);
    tauX_.resize(faceX_.size());
    faceY_.resize(static_cast<size_t>(nx) * (ny + 1));
    tauY_.resize(faceY_.size());
    cellX_.resize(static_cast<size_t>(nx) * ny);
    cellY_.resize(cellX_.size());
    for (int j = 0; j < ny; ++j)
        for (int f = 0; f <= nx; ++f) {
            const float tau = 0.5f * (tauAt(f - 1, j).x + tauAt(f, j).x);
            tauX_[j * (nx + 1) + f] = tau;
            faceX_[j * (nx + 1) + f] = hlsl::SheetFaceCoeffs(tau, cfg_.gravity.x, cfg_.hCap, cfg_.uMax);
        }
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const float tau = 0.5f * (tauAt(i, j - 1).y + tauAt(i, j).y);
            tauY_[j * nx + i] = tau;
            faceY_[j * nx + i] = hlsl::SheetFaceCoeffs(tau, cfg_.gravity.y, cfg_.hCap, cfg_.uMax);
        }
    for (size_t c = 0; c < cellX_.size(); ++c) {
        cellX_[c] = hlsl::SheetFaceCoeffs(shear_[c].x, cfg_.gravity.x, cfg_.hCap, cfg_.uMax);
        cellY_[c] = hlsl::SheetFaceCoeffs(shear_[c].y, cfg_.gravity.y, cfg_.hCap, cfg_.uMax);
    }
    shearDirty_ = false;
}

void SheetReference::Begin() {
    if (started_) return;
    initial_ = Volume();
    started_ = true;
}

void SheetReference::ResetLedger() {
    ledger_ = {};
    initial_ = Volume();
    started_ = true;
}

void SheetReference::Deposit(const std::vector<float>& dh, float splashShare) {
    Begin();
    if (shearDirty_) UpdateFaces();
    const double area = static_cast<double>(cfg_.dx) * cfg_.dy;
    const float invDx = 1.0f / cfg_.dx, invDy = 1.0f / cfg_.dy;
    double added = 0.0;
    lastDeposit_ = dh;
    const float splash = std::clamp(splashShare, 0.0f, 1.0f);
    for (size_t c = 0; c < h_.size(); ++c) {
        if (!(dh[c] > 0.0f)) continue;
        const float before = h_[c];
        h_[c] += dh[c];
        impact_[c] += dh[c] * splash; // the splash's drops strike the water; the mist's do not
        added += (static_cast<double>(h_[c]) - before) * area;
        // What the host knows of this frame's deposit: its rate bound (plan 4.5, R_dep) and its deepest layer.
        depositRateMax_ = std::max(depositRateMax_, hlsl::SheetCellRate(dh[c], cellX_[c], cellY_[c], invDx, invDy));
        depositDepthMax_ = std::max(depositDepthMax_, dh[c]);
    }
    ledger_.deposited += added;
}

std::uint32_t SheetReference::AbsorbDrop(float x, float y, float volumeUl, float theta) {
    return AbsorbOver(x, y, volumeUl, hlsl::SheetDropFootprintMm(volumeUl, theta));
}

std::uint32_t SheetReference::AbsorbOver(float x, float y, float volumeUl, float foot, std::vector<std::uint32_t>* frameNl, float boundNl) {
    Begin();
    const int nx = cfg_.nx, ny = cfg_.ny;
    const std::uint32_t nl = static_cast<std::uint32_t>(volumeUl * 1000.0f + 0.5f); // uL -> nL, as the GPU books it
    const float cellX = cfg_.dx * 1000.0f, cellY = cfg_.dy * 1000.0f; // mm
    const float hx = hlsl::SheetAbsorbHalfCells(foot, cellX), hy = hlsl::SheetAbsorbHalfCells(foot, cellY);
    const double area = static_cast<double>(cfg_.dx) * cfg_.dy;
    // The parts, in cells as the GPU's texture counts them: columns from the left edge, rows down from the top (row r is j = ny - 1 - r);
    // a cell off the glass is a part past that edge.
    struct Part {
        int i, r;
        std::uint32_t nl;
    };
    std::vector<Part> parts;
    std::uint32_t join = nl, given = 0;
    const bool square = std::max(hx, hy) <= 1.0f;
    if (square) {
        const float cx = hlsl::SheetAbsorbCentre(x / cfg_.dx, hx, static_cast<float>(nx));
        const float cy = hlsl::SheetAbsorbCentre(static_cast<float>(ny) - y / cfg_.dy, hy, static_cast<float>(ny));
        const int x0 = std::max(static_cast<int>(std::floor(cx - hx)), 0), x1 = std::min(static_cast<int>(std::ceil(cx + hx)) - 1, nx - 1);
        const int r0 = std::max(static_cast<int>(std::floor(cy - hy)), 0), r1 = std::min(static_cast<int>(std::ceil(cy + hy)) - 1, ny - 1);
        const float norm = 1.0f / (4.0f * hx * hy);
        for (int r = r0; r <= r1; ++r)
            for (int i = x0; i <= x1; ++i) {
                const float w = hlsl::SheetAbsorbCover(cx, hx, i) * hlsl::SheetAbsorbCover(cy, hy, r) * norm;
                const std::uint32_t part = (i == x1 && r == r1) ? nl - given : std::min(static_cast<std::uint32_t>(nl * w + 0.5f), nl - given);
                given += part;
                if (part > 0u) parts.push_back({i, r, part});
            }
    } else {
        // Wider than a cell: the smooth bump of the same peak (SheetJoinWeight), as the GPU's CSSheetAbsorb lays it: where the drop joins,
        // no wider than the reach (SheetJoinBumpMm), cut by the glass's edge; a drop that needs a wider one joins what it holds at the peak.
        const float radius = hlsl::SheetJoinBumpMm(foot, std::min(cellX, cellY)); // mm
        const float reachX = radius / cellX, reachY = radius / cellY;
        const float cx = x / cfg_.dx, cy = static_cast<float>(ny) - y / cfg_.dy;
        const int x0 = static_cast<int>(std::floor(cx - reachX)), x1 = static_cast<int>(std::ceil(cx + reachX)) - 1;
        const int r0 = static_cast<int>(std::floor(cy - reachY)), r1 = static_cast<int>(std::ceil(cy + reachY)) - 1;
        auto weight = [&](int i, int r) {
            const float ex = (static_cast<float>(i) + 0.5f - cx) * cellX, ey = (static_cast<float>(r) + 0.5f - cy) * cellY;
            return hlsl::SheetJoinWeight(std::sqrt(ex * ex + ey * ey), radius);
        };
        float sum = 0.0f;
        for (int r = r0; r <= r1; ++r)
            for (int i = x0; i <= x1; ++i) sum += weight(i, r);
        if (radius < hlsl::kSheetJoinSmooth * foot) {
            join = hlsl::SheetJoinFitNl(nl, sum, volumeUl / (3.14159265f * foot * foot) * static_cast<float>(area * 1e9));
            if (nl - join < 4u) join = nl; // (the GPU's smallest drop: 4 nL in the lab)
        }
        // The frame's joins see each other where they would stack: the drop reserves its peak in its centre cell's share of the frame's
        // joins, and waits (lays nothing) where other drops of the frame already raised that cell past the bound - as the GPU does.
        if (frameNl) {
            const int mi = std::clamp(static_cast<int>(std::floor(cx)), 0, nx - 1), mr = std::clamp(static_cast<int>(std::floor(cy)), 0, ny - 1);
            const std::uint32_t reserved = static_cast<std::uint32_t>(static_cast<float>(join) * weight(mi, mr) / std::max(sum, 1e-20f));
            const std::uint32_t was = (*frameNl)[static_cast<size_t>(Index(mi, ny - 1 - mr))];
            if (was > 0u && static_cast<float>(was + reserved) > std::max(boundNl, static_cast<float>(reserved))) return 0u;
        }
        for (int r = r0; r <= r1; ++r)
            for (int i = x0; i <= x1; ++i) {
                const std::uint32_t part = std::min(static_cast<std::uint32_t>(join * (weight(i, r) / std::max(sum, 1e-20f))), join - given);
                given += part;
                if (part > 0u) parts.push_back({i, r, part});
            }
        if (join > given) { // the rounding's rest into the centre cell (with its own part: a cell's parts count together)
            const int mi = std::clamp(static_cast<int>(std::floor(cx)), 0, nx - 1), mr = std::clamp(static_cast<int>(std::floor(cy)), 0, ny - 1);
            auto it = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return p.i == mi && p.r == mr; });
            if (it != parts.end()) it->nl += join - given;
            else parts.push_back({mi, mr, join - given});
        }
    }
    auto onGlass = [&](const Part& p) { return p.i >= 0 && p.i < nx && p.r >= 0 && p.r < ny; };
    // Every joining drop's parts count in the frame's tally (the GPU's impacts); a drop no wider than a cell does not reserve.
    if (frameNl)
        for (const Part& p : parts)
            if (onGlass(p)) (*frameNl)[static_cast<size_t>(Index(p.i, ny - 1 - p.r))] += p.nl;
    for (const Part& p : parts) {
        if (!onGlass(p)) {
            // Past the glass's edge: out over it (the left and right with the height of the edge cell's centre, m).
            const double v = p.nl * 1e-12;
            ledger_.absorbed += v;
            ledger_.out += v;
            const int edge = static_cast<int>(hlsl::SheetCellEdgePast(p.i, p.r, nx, ny));
            const double height = (static_cast<double>(ny - 1 - std::clamp(p.r, 0, ny - 1)) + 0.5) * cfg_.dy;
            if (edge == 0) {
                ledger_.outLeft += v;
                ledger_.outLeftMoment += v * height;
            } else if (edge == 1) {
                ledger_.outRight += v;
                ledger_.outRightMoment += v * height;
            } else if (edge == 2) {
                ledger_.outTop += v;
            } else {
                ledger_.outBottom += v;
            }
            continue;
        }
        // Into the cell: its depth and its impact (the GPU's impacts texture, in nL there).
        const int c = Index(p.i, ny - 1 - p.r);
        const float before = h_[c];
        h_[c] = static_cast<float>(before + p.nl * 1e-12 / area);
        impact_[c] += static_cast<float>(p.nl * 1e-12 / area);
        ledger_.absorbed += (static_cast<double>(h_[c]) - before) * area;
    }
    ++ledger_.absorbedDrops;
    return join;
}

float SheetReference::SampleDepth(float x, float y) const {
    const int nx = cfg_.nx, ny = cfg_.ny;
    // Texture coordinates of the GPU's sheet: columns from the left edge, rows down from the top; texel centres at + 0.5.
    const float tx = x / cfg_.dx - 0.5f, ty = (static_cast<float>(ny) - y / cfg_.dy) - 0.5f;
    const int x0 = static_cast<int>(std::floor(tx)), r0 = static_cast<int>(std::floor(ty));
    const float fx = tx - static_cast<float>(x0), fy = ty - static_cast<float>(r0);
    auto at = [&](int i, int r) { // clamped to the edge texels, as the linear-clamp sampler is
        i = std::clamp(i, 0, nx - 1);
        r = std::clamp(r, 0, ny - 1);
        return h_[Index(i, ny - 1 - r)];
    };
    const float top = at(x0, r0) + (at(x0 + 1, r0) - at(x0, r0)) * fx;
    const float bottom = at(x0, r0 + 1) + (at(x0 + 1, r0 + 1) - at(x0, r0 + 1)) * fx;
    return top + (bottom - top) * fy;
}

float SheetReference::JoinFootprint(const SheetRefDrop& d, float stepMm) const {
    if (!hlsl::SheetDropMayJoinAt(d.carried, d.madeBySheet, d.age, hlsl::SheetJoinAge(d.blade, d.seed))) return -1.0f;
    const float gw = cfg_.nx * cfg_.dx, gh = cfg_.ny * cfg_.dy;
    if (d.x < 0.0f || d.y < 0.0f || d.x > gw || d.y > gh) return -1.0f;
    const float hC = SampleDepth(d.x, d.y);
    if (!(hC >= hlsl::kSheetJoinDepth)) return -1.0f;
    const float r = hlsl::ContactRadiusMm(d.volumeUl, d.theta) * 1e-3f; // m
    if (!hlsl::SheetDropJoins(hC, SampleDepth(d.x + r, d.y), SampleDepth(d.x - r, d.y), SampleDepth(d.x, d.y + r), SampleDepth(d.x, d.y - r)))
        return -1.0f;
    return hlsl::SheetJoinFootprintMm(d.volumeUl, d.theta, hC * 1000.0f, stepMm, cfg_.shedDepth * 1000.0f);
}

std::uint32_t SheetReference::JoinDrops(const std::vector<SheetRefDrop>& drops, bool feeds, float stepMm, std::vector<std::uint32_t>* each) {
    // Every drop reads the sheet as the frame found it (the GPU's absorb pass samples the state texture and adds into the source, which
    // the events pass lays afterwards); then the joined water is laid, the frame's joins reserving their parts per cell (the GPU's impacts
    // texture holds what joined each cell this frame).
    std::vector<float> foot(drops.size()), bound(drops.size(), 0.0f);
    const double nlPerMm = static_cast<double>(cfg_.dx) * cfg_.dy * 1e9;
    for (size_t k = 0; k < drops.size(); ++k) {
        foot[k] = JoinFootprint(drops[k], stepMm);
        if (foot[k] >= 0.0f)
            bound[k] = static_cast<float>(hlsl::SheetJoinGainMm(SampleDepth(drops[k].x, drops[k].y) * 1000.0f, stepMm, cfg_.shedDepth * 1000.0f) * nlPerMm);
        // A raindrop that has just landed, striking the sheet where it is thinner than kSheetStrikeDepth, marks the cell under it (the
        // GPU's kSheetStrikeBit): the next Events may open a hole there.
        if (foot[k] >= 0.0f && drops[k].strike && SampleDepth(drops[k].x, drops[k].y) < hlsl::kSheetStrikeDepth) Strike(drops[k].x, drops[k].y);
    }
    std::vector<std::uint32_t> frameNl(h_.size(), 0u);
    std::uint32_t given = 0;
    if (each) each->assign(drops.size(), 0u);
    for (size_t k = 0; k < drops.size(); ++k)
        if (foot[k] >= 0.0f) {
            const std::uint32_t g = JoinOver(drops[k], foot[k], feeds, &frameNl, bound[k]);
            given += g;
            if (each) (*each)[k] = g;
        }
    return given;
}

std::uint32_t SheetReference::JoinDrop(float x, float y, float volumeUl, float theta, bool carried, bool madeBySheet, float age, bool feeds,
                                       float stepMm, bool strike) {
    return JoinDrops({SheetRefDrop{x, y, volumeUl, theta, carried, madeBySheet, age, strike}}, feeds, stepMm);
}

bool SheetReference::Covered(int i, int j) const { return hlsl::SheetHoleCovers(hole_[Index(i, j)], CellCentre(i, j)); }

void SheetReference::Strike(float x, float y, bool always) {
    const int i = std::clamp(static_cast<int>(std::floor(x / cfg_.dx)), 0, cfg_.nx - 1);
    const int j = std::clamp(static_cast<int>(std::floor(y / cfg_.dy)), 0, cfg_.ny - 1);
    const int c = Index(i, j);
    // The odds go on the film the drop struck (the GPU's: the sheet before the frame's water, at the cell).
    strikeDepth_[c] = always ? 0.0f : (strike_[c] ? std::min(strikeDepth_[c], h_[c]) : h_[c]);
    strike_[c] = std::uint8_t{1};
}

std::uint32_t SheetReference::JoinOver(const SheetRefDrop& d, float foot, bool feeds, std::vector<std::uint32_t>* frameNl, float boundNl) {
    const float x = d.x, y = d.y, volumeUl = d.volumeUl;
    if (feeds) return AbsorbOver(x, y, volumeUl, foot, frameNl, boundNl);
    // Nothing laid on the sheet: the drop's water runs off with it at once, its impact churning the cells under its footprint as the
    // GPU's impacts texture takes it (the absorb's split, the depths unchanged). All of it runs off (no part over an edge followed).
    const std::vector<float> keep = h_;
    const SheetRefLedger before = ledger_;
    const std::uint32_t given = AbsorbOver(x, y, volumeUl, foot);
    h_ = keep;
    const long long drops = ledger_.absorbedDrops;
    ledger_ = before;
    ledger_.absorbedDrops = drops;
    ledger_.absorbed += given * 1e-12;
    ledger_.joinRunOff += given * 1e-12;
    return given;
}

void SheetReference::Flush(float largestBeadUl) {
    Begin();
    const int nx = cfg_.nx, ny = cfg_.ny;
    const double area = static_cast<double>(cfg_.dx) * cfg_.dy;
    const int b = hlsl::kSheetBlockCells, tile = 2 * b;
    // Each wet cell's water over the trail film is loose; film-level cells keep theirs for the film.
    std::vector<float> loose(h_.size(), 0.0f);
    for (size_t c = 0; c < h_.size(); ++c) loose[c] = h_[c] >= hlsl::kSheetWetDepth ? h_[c] - hlsl::kSheetTrailDepth : 0.0f;
    auto forBlock = [&](int bx, int by, auto&& f) { // blocks counted from the top-left corner, as the GPU's tiles run
        for (int r = by * b; r < std::min((by + 1) * b, ny); ++r)
            for (int i = bx * b; i < std::min((bx + 1) * b, nx); ++i) f(Index(i, ny - 1 - r));
    };
    // One bead of the blocks' loose water (sum: its depth summed over the cells, m), at most largestBeadUl of it.
    auto bead = [&](const std::vector<std::pair<int, int>>& list, double sum) {
        const float took = static_cast<float>(std::min(1.0, largestBeadUl / (sum * area * 1e9)));
        for (const auto& [bx, by] : list)
            forBlock(bx, by, [&](int c) {
                if (!(loose[c] > 0.0f)) return;
                const float before = h_[c];
                h_[c] = before - loose[c] * took;
                ledger_.beadVolume += (static_cast<double>(before) - h_[c]) * area;
            });
        ++ledger_.beads;
    };
    for (int ty = 0; ty * tile < ny; ++ty)
        for (int tx = 0; tx * tile < nx; ++tx) {
            double pool = 0.0;
            std::vector<std::pair<int, int>> thin;
            for (int by = 2 * ty; by < 2 * ty + 2 && by * b < ny; ++by)
                for (int bx = 2 * tx; bx < 2 * tx + 2 && bx * b < nx; ++bx) {
                    double sum = 0.0;
                    forBlock(bx, by, [&](int c) { sum += loose[c]; });
                    if (sum * area >= hlsl::kSheetBlockBead) bead({{bx, by}}, sum);
                    else {
                        thin.push_back({bx, by});
                        pool += sum;
                    }
                }
            if (pool * area >= hlsl::kSheetBlockBead) bead(thin, pool);
        }
    // The rest goes to the film: the sheet is empty (and clear, as the GPU's flush leaves it, with no hole).
    std::fill(turb_.begin(), turb_.end(), 0.0f);
    std::fill(impact_.begin(), impact_.end(), 0.0f);
    std::fill(hole_.begin(), hole_.end(), hlsl::SheetHole{});
    std::fill(push_.begin(), push_.end(), 1.0f);
    for (size_t c = 0; c < h_.size(); ++c) {
        if (!(h_[c] > 0.0f)) continue;
        ledger_.film += static_cast<double>(h_[c]) * area;
        if (cfg_.filmFeedback) film_[c] += h_[c];
        h_[c] = 0.0f;
    }
}

void SheetReference::Substep(float dt) {
    Begin();
    if (shearDirty_) UpdateFaces();
    const int nx = cfg_.nx, ny = cfg_.ny;
    const float wet = hlsl::kSheetWetDepth;
    const float invDx = 1.0f / cfg_.dx, invDy = 1.0f / cfg_.dy;
    const float invDx2 = invDx * invDx, invDy2 = invDy * invDy;
    const float gx = cfg_.gravity.x, gy = cfg_.gravity.y;
    FillPadded();
    auto H = [&](int i, int j) { return hp_[static_cast<size_t>(j + kHalo) * pw_ + i + kHalo]; };

    // Per cell: the pressure of wet cells (Neumann at dry neighbours), the retraction of thin edges and hole sites. The frame holds
    // the line: a neighbour off the glass counts as wet for the retraction, and the hole test averages the cells on the glass.
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = Index(i, j);
            const float h = h_[c];
            const float hE = H(i + 1, j), hW = H(i - 1, j), hN = H(i, j + 1), hS = H(i, j - 1);
            p_[c] = cfg_.capillary && h >= wet
                        ? hlsl::SheetPressure(h, hE, hW, hN, hS, invDx2, invDy2, cfg_.sigma, cfg_.gravityPerp, cfg_.hCap)
                        : 0.0f;
            float4 r(0.0f);
            if (hlsl::SheetHolePacked(push_[c])) {
                // A cell a dewetting hole covers pushes its water out, away from the nucleus, into the rim (SheetDewetPush).
                r = hlsl::SheetDewetPush(h, hlsl::SheetHoleOutward(push_[c]), hlsl::SheetDewetSpeed(cfg_.sigma));
            } else if (cfg_.retract && h > hlsl::kSheetTrailDepth && h < hlsl::kSheetPuddleDepth) {
                float mean = h;
                if (cfg_.holeMean) {
                    mean = 0.0f;
                    float cells = 0.0f;
                    for (int b = -1; b <= 1; ++b)
                        for (int a = -1; a <= 1; ++a)
                            if (Cell(i + a, j + b) >= 0) {
                                mean += H(i + a, j + b);
                                cells += 1.0f;
                            }
                    mean /= cells;
                }
                const bool hole = cfg_.holeDepth > 0.0f ? mean < cfg_.holeDepth * dirt_[c]
                                                        : hlsl::SheetHoleSite(mean, hlsl::length(shear_[c]), dirt_[c]);
                // (a neighbour off the glass reads 0: wet for the frame rule, with no water along a line)
                bool wE = WetOrFrame(i + 1, j), wW = WetOrFrame(i - 1, j), wN = WetOrFrame(i, j + 1), wS = WetOrFrame(i, j - 1);
                if (h < wet && !cfg_.filmPullsThin) { // film-level water recedes only into the sheet proper (SheetFilmPulls)
                    wE = Cell(i + 1, j) < 0 || hlsl::SheetFilmPulls(hE, H(i + 2, j));
                    wW = Cell(i - 1, j) < 0 || hlsl::SheetFilmPulls(hW, H(i - 2, j));
                    wN = Cell(i, j + 1) < 0 || hlsl::SheetFilmPulls(hN, H(i, j + 2));
                    wS = Cell(i, j - 1) < 0 || hlsl::SheetFilmPulls(hS, H(i, j - 2));
                }
                r = hlsl::SheetRetraction(h, hE, hW, hN, hS, wE, wW, wN, wS, pinned_[c] != 0, hole, cfg_.gravity);
            }
            ret_[c] = r;
        }

    // The depth from which water flows (a film from kSheetPrewetSheetDepth on; the fix3a step's rules: the wet depth).
    const float flows = cfg_.filmFlows ? hlsl::kSheetPrewetSheetDepth : wet;
    const float still = flows;
    // The gate on a kinematic flux F (m^2/s) from donor cell (di, dj) into receiver (ri, rj); `along` steps along the face. The donor
    // flows: wet, or a film of kSheetPrewetSheetDepth or more.
    auto gateFlux = [&](float F, float hDonor, float hRecv, int di, int dj, int ri, int rj, int alongI, int alongJ, float gOut,
                        float tauOut) {
        const int rc = Cell(ri, rj);
        if (rc < 0 || !(hRecv < wet) || !(hDonor >= flows)) return F; // off the glass water leaves freely
        float mean = hDonor;
        if (cfg_.gateAlong) {
            // Weighted along the face over the cells on the glass (the frame is not a dry receiver's neighbour).
            mean = 0.0f;
            float weights = 0.0f;
            for (int k = -hlsl::kSheetGateReach; k <= hlsl::kSheetGateReach; ++k) {
                const float w = Cell(di + k * alongI, dj + k * alongJ) >= 0 ? hlsl::SheetGateWeight(k) : 0.0f;
                mean += w * H(di + k * alongI, dj + k * alongJ);
                weights += w;
            }
            mean /= weights;
        }
        const float drive = hlsl::SheetFrontDrive(mean, gOut, tauOut);
        // (a covered receiver is the dry glass a receding line left: its trail film does not prewet it)
        const float resist = hlsl::SheetFrontResistance(cfg_.sigma, dcos_[rc], hlsl::SheetHolePacked(push_[rc]) ? 0.0f : hRecv, film_[rc]);
        return F * hlsl::SheetGate(hDonor, hRecv, drive, resist);
    };

    // The Courant cap's factor per cell (SheetCourantFactor: its characteristic rate over the substep held to kSheetCourantCap); the GPU
    // works it out only for cells deeper than the host's safe depth (SheetCourantSafeDepth), under which every factor is 1.
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = Index(i, j);
            courant_[c] = cfg_.courantCap ? hlsl::SheetCourantFactor(hlsl::SheetCellRate(h_[c], cellX_[c], cellY_[c], invDx, invDy), dt) : 1.0f;
        }
    auto capOf = [&](int c) { return c >= 0 ? courant_[c] : 1.0f; };

    // A face between two cells under kSheetPrewetSheetDepth carries nothing: thinner water does not flow (its kinematic flux is zeroed,
    // the capillary flux needs two wet cells and a cell retracts only toward a wet neighbour). Skipping it is exact (and most of a
    // glass is dry). Film-level water from that depth on flows by its kinematic flux.
    // Faces normal to x: face f of row j lies between cells f - 1 and f.
    for (int j = 0; j < ny; ++j)
        for (int f = 0; f <= nx; ++f) {
            const int k = j * (nx + 1) + f;
            const float hL = H(f - 1, j), hR = H(f, j);
            if (cfg_.dryDryZero && hL < still && hR < still) {
                fx_[k] = 0.0f;
                continue;
            }
            const float2 st = hlsl::SheetFaceStates(H(f - 2, j), hL, hR, H(f + 1, j));
            float F = hlsl::SheetFluxEO(st.x, st.y, faceX_[k]);
            if (cfg_.gate && F != 0.0f) {
                const float s = F > 0.0f ? 1.0f : -1.0f;
                F = F > 0.0f ? gateFlux(F, hL, hR, f - 1, j, f, j, 0, 1, s * gx, s * tauX_[k])
                             : gateFlux(F, hR, hL, f, j, f - 1, j, 0, 1, s * gx, s * tauX_[k]);
            }
            const int cl = Cell(f - 1, j), cr = Cell(f, j);
            // Not along a line one cell wide (SheetCapillaryFlux; a covered cell has no line of its own, as the GPU's marks it none).
            if (cfg_.capillary && cl >= 0 && cr >= 0 &&
                (hlsl::SheetHolePacked(push_[cl]) || hlsl::SheetHolePacked(push_[cr]) ||
                 !hlsl::SheetAlongOneCellLine(WetOrFrame(f - 1, j + 1), WetOrFrame(f - 1, j - 1), WetOrFrame(f, j + 1), WetOrFrame(f, j - 1))))
                F += hlsl::SheetCapillaryFlux(hL, hR, p_[cl], p_[cr], invDx, cfg_.hCap);
            if (cfg_.retract) {
                if (cl >= 0) F += ret_[cl].x; // east of the left cell
                if (cr >= 0) F -= ret_[cr].y; // west of the right cell
            }
            fx_[k] = F * std::min(capOf(cl), capOf(cr)); // the Courant cap: the smaller factor of the face's two cells
        }
    // Faces normal to y: face j of column i lies between cells (i, j - 1) below and (i, j) above.
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int k = j * nx + i;
            const float hL = H(i, j - 1), hR = H(i, j);
            if (cfg_.dryDryZero && hL < still && hR < still) {
                fy_[k] = 0.0f;
                continue;
            }
            const float2 st = hlsl::SheetFaceStates(H(i, j - 2), hL, hR, H(i, j + 1));
            float F = hlsl::SheetFluxEO(st.x, st.y, faceY_[k]);
            if (cfg_.gate && F != 0.0f) {
                const float s = F > 0.0f ? 1.0f : -1.0f;
                F = F > 0.0f ? gateFlux(F, hL, hR, i, j - 1, i, j, 1, 0, s * gy, s * tauY_[k])
                             : gateFlux(F, hR, hL, i, j, i, j - 1, 1, 0, s * gy, s * tauY_[k]);
            }
            const int cl = Cell(i, j - 1), cr = Cell(i, j);
            if (cfg_.capillary && cl >= 0 && cr >= 0 &&
                (hlsl::SheetHolePacked(push_[cl]) || hlsl::SheetHolePacked(push_[cr]) ||
                 !hlsl::SheetAlongOneCellLine(WetOrFrame(i + 1, j - 1), WetOrFrame(i - 1, j - 1), WetOrFrame(i + 1, j), WetOrFrame(i - 1, j))))
                F += hlsl::SheetCapillaryFlux(hL, hR, p_[cl], p_[cr], invDy, cfg_.hCap);
            if (cfg_.retract) {
                if (cl >= 0) F += ret_[cl].z; // north of the cell below
                if (cr >= 0) F -= ret_[cr].w; // south of the cell above
            }
            fy_[k] = F * std::min(capOf(cl), capOf(cr));
        }

    // The positivity limiter: every flux is scaled by its donor's factor (an off-glass donor never gives: factor 1).
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = Index(i, j);
            const float out = (std::max(fx_[j * (nx + 1) + i + 1], 0.0f) + std::max(-fx_[j * (nx + 1) + i], 0.0f)) * invDx +
                              (std::max(fy_[(j + 1) * nx + i], 0.0f) + std::max(-fy_[j * nx + i], 0.0f)) * invDy;
            lambda_[c] = hlsl::SheetLimiter(h_[c], out, dt);
            if (out > 0.0f && lambda_[c] < 1.0f) ++ledger_.limitedCells;
        }
    for (int j = 0; j < ny; ++j)
        for (int f = 0; f <= nx; ++f) {
            float& F = fx_[j * (nx + 1) + f];
            const int donor = F > 0.0f ? Cell(f - 1, j) : Cell(f, j);
            if (donor >= 0) F *= lambda_[donor];
        }
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i < nx; ++i) {
            float& F = fy_[j * nx + i];
            const int donor = F > 0.0f ? Cell(i, j - 1) : Cell(i, j);
            if (donor >= 0) F *= lambda_[donor];
        }

    // The update. What crosses the glass edges is booked from the same face fluxes.
    const double area = static_cast<double>(cfg_.dx) * cfg_.dy;
    float rateMax = 0.0f, realizedMax = 0.0f;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = Index(i, j);
            const float net = (fx_[j * (nx + 1) + i + 1] - fx_[j * (nx + 1) + i]) * invDx + (fy_[(j + 1) * nx + i] - fy_[j * nx + i]) * invDy;
            float hNew = h_[c] - dt * net;
            ledger_.minRaw = std::min(ledger_.minRaw, static_cast<double>(hNew));
            if (hNew < 0.0f) {
                ledger_.clamped -= hNew * area;
                hNew = 0.0f;
            }
            h_[c] = hNew;
            // The rate the next substep moves the cell at: its characteristic rate, held to the cap over the substep where the cap works.
            const float rate = hlsl::SheetCellRate(hNew, cellX_[c], cellY_[c], invDx, invDy);
            const bool capped = cfg_.courantCap && rate * dt > hlsl::kSheetCourantCap;
            rateMax = std::max(rateMax, rate);
            realizedMax = std::max(realizedMax, capped ? hlsl::kSheetCourantCap / dt : rate);
            if (capped) ++ledger_.courantCapped;
        }
    if (!cfg_.periodic) {
        double out = 0.0;
        for (int j = 0; j < ny; ++j) {
            const double east = static_cast<double>(fx_[j * (nx + 1) + nx]) * cfg_.dy * dt, west = -static_cast<double>(fx_[j * (nx + 1)]) * cfg_.dy * dt;
            const double y = (j + 0.5) * cfg_.dy; // height of the row's centre, up from the glass's bottom
            ledger_.outRight += east;
            ledger_.outLeft += west;
            ledger_.outRightMoment += east * y;
            ledger_.outLeftMoment += west * y;
            out += east + west;
        }
        for (int i = 0; i < nx; ++i) {
            const double top = static_cast<double>(fy_[ny * nx + i]) * cfg_.dx * dt, bottom = -static_cast<double>(fy_[i]) * cfg_.dx * dt;
            ledger_.outTop += top;
            ledger_.outBottom += bottom;
            out += top + bottom;
        }
        ledger_.out += out;
    }
    substepMaxRate_ = std::max(substepMaxRate_, rateMax);
    substepRealizedRate_ = std::max(substepRealizedRate_, realizedMax);
    ++ledger_.substeps;
    ledger_.simulated += dt;
}

void SheetReference::Gather(bool bodies) {
    const int nx = cfg_.nx, ny = cfg_.ny;
    const float wet = hlsl::kSheetWetDepth;
    FillPadded();
    auto H = [&](int i, int j) { return hp_[static_cast<size_t>(j + kHalo) * pw_ + i + kHalo]; };
    auto isWet = [&](int i, int j) { return Cell(i, j) >= 0 && H(i, j) >= wet; };
    // The GPU's key: the cell's texture coordinates (rows down the glass).
    auto key = [&](int i, int j) {
        const int c = Cell(i, j);
        return c < 0 ? 0u : hlsl::SheetCellKey(c % nx, ny - 1 - c / nx);
    };
    // Windows that hold a whole compact body: the cell wet, every cell two away dry.
    std::vector<std::uint8_t> holds(h_.size(), 0);
    for (int j = 0; j < ny && bodies; ++j)
        for (int i = 0; i < nx; ++i) {
            bool ok = isWet(i, j);
            for (int b = -2; b <= 2 && ok; ++b)
                for (int a = -2; a <= 2; ++a)
                    if ((std::abs(a) == 2 || std::abs(b) == 2) && isWet(i + a, j + b)) {
                        ok = false;
                        break;
                    }
            holds[Index(i, j)] = ok ? 1 : 0;
        }
    // The anchor (inner index) of the body a wet cell belongs to, or -1: the highest-ranked cell within one of it whose window holds
    // a whole body.
    auto anchorOf = [&](int i, int j) {
        int best = -1;
        if (!isWet(i, j)) return best;
        float bestH = 0.0f;
        std::uint32_t bestKey = 0u;
        for (int b = -1; b <= 1; ++b)
            for (int a = -1; a <= 1; ++a) {
                const int c = Cell(i + a, j + b);
                if (c < 0 || !holds[c]) continue;
                if (best < 0 || hlsl::SheetRanksAbove(H(i + a, j + b), key(i + a, j + b), bestH, bestKey)) {
                    best = c;
                    bestH = H(i + a, j + b);
                    bestKey = key(i + a, j + b);
                }
            }
        return best;
    };
    // The diagonal neighbour a wet cell with no wet 4-neighbour gives its water to (its inner index), or -1.
    auto cornerTarget = [&](int i, int j) {
        if (!isWet(i, j) || isWet(i + 1, j) || isWet(i - 1, j) || isWet(i, j + 1) || isWet(i, j - 1)) return -1;
        float bestH = H(i, j);
        std::uint32_t bestKey = key(i, j);
        int best = -1;
        for (int b = -1; b <= 1; b += 2)
            for (int a = -1; a <= 1; a += 2)
                if (isWet(i + a, j + b) && hlsl::SheetRanksAbove(H(i + a, j + b), key(i + a, j + b), bestH, bestKey)) {
                    bestH = H(i + a, j + b);
                    bestKey = key(i + a, j + b);
                    best = Cell(i + a, j + b);
                }
        return best;
    };
    std::vector<float> after(h_.size());
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = Index(i, j);
            const float h = h_[c];
            const int anchor = anchorOf(i, j);
            if (anchor == c) {
                float sum = 0.0f;
                int cells = 0;
                for (int b = -1; b <= 1; ++b)
                    for (int a = -1; a <= 1; ++a)
                        if (isWet(i + a, j + b)) {
                            sum += H(i + a, j + b);
                            ++cells;
                        }
                after[c] = sum;
                if (cells > 1) ++ledger_.bodies;
                continue;
            }
            if (anchor >= 0) { // a wet cell of a body: it gives the anchor all
                after[c] = 0.0f;
                continue;
            }
            float kept = cornerTarget(i, j) >= 0 ? 0.0f : h;
            if (cornerTarget(i, j) >= 0) ++ledger_.cornerGifts;
            for (int b = -1; b <= 1; b += 2)
                for (int a = -1; a <= 1; a += 2)
                    if (cornerTarget(i + a, j + b) == c) kept += H(i + a, j + b);
            after[c] = kept;
        }
    h_.swap(after);
}

void SheetReference::HoleStep(float dt) {
    const int nx = cfg_.nx, ny = cfg_.ny;
    const float wet = hlsl::kSheetWetDepth;
    const float cell = std::max(cfg_.dx, cfg_.dy), area = cfg_.dx * cfg_.dy;
    const std::uint32_t frameSeed = hlsl::rr_hash(static_cast<std::uint32_t>(ledger_.frames) ^ 0x51ED270Bu);
    const std::vector<hlsl::SheetHole> was = hole_;
    // Whether cell (i, j) was covered last frame (off the glass: no).
    auto coveredWas = [&](int i, int j) {
        const int c = Cell(i, j);
        return c >= 0 && hlsl::SheetHoleCovers(was[c], CellCentre(i, j));
    };
    long long covered = 0;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = Index(i, j);
            const float h = h_[c];
            const float2 x = CellCentre(i, j);
            rimCell_[c] = ridgeCell_[c] = 0;
            push_[c] = 1.0f;
            if (!cfg_.dewet) {
                hole_[c] = hlsl::SheetHole{};
                continue;
            }
            const bool fed = lastDeposit_.size() == h_.size() && lastDeposit_[c] > hlsl::kSheetDewetFedFlux * dt;
            // A line between dry or covered glass along an axis (off the glass: dry); where a hole lies on one side, the rims' ridge.
            bool dry[4], hole[4];
            const int oi[4] = {1, -1, 0, 0}, oj[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                const int cn = Cell(i + oi[k], j + oj[k]);
                hole[k] = coveredWas(i + oi[k], j + oj[k]);
                dry[k] = cn < 0 || h_[cn] < wet || hole[k];
            }
            const bool ridge = (dry[0] && dry[1]) || (dry[2] && dry[3]);
            ridgeCell_[c] = h >= wet && ((dry[0] && dry[1] && (hole[0] || hole[1])) || (dry[2] && dry[3] && (hole[2] || hole[3]))) ? 1 : 0;
            bool eligible = false;
            float score = 0.0f;
            const hlsl::SheetHole kept = hlsl::SheetHoleBegin(was[c], x, h, fed, ridge, cell, dt, eligible, score);
            hlsl::SheetHole best = kept;
            bool nucleate = false;
            float2 nucleus = x;
            if (eligible) {
                for (int b = -1; b <= 1; ++b)
                    for (int a = -1; a <= 1; ++a) {
                        const int cn = Cell(i + a, j + b);
                        if ((a || b) && cn >= 0) hlsl::SheetHoleOffer(best, score, kept, was[cn], CellCentre(i + a, j + b), x, 0.5f * cell);
                    }
                if (!hlsl::SheetHoleCovers(best, x)) {
                    const std::uint32_t hs = hlsl::rr_hash3(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j), frameSeed ^ 0x1B873593u);
                    const float odds = strike_[c] ? hlsl::SheetStrikeOdds(strikeDepth_[c]) : 0.0f;
                    // (the defects at the reference's own rate: the GPU's kSheetDefectRate scaled)
                    const float defects = hlsl::kSheetDefectRate > 0.0f ? cfg_.defectRate / hlsl::kSheetDefectRate : 0.0f;
                    nucleate = (strike_[c] && hlsl::rr_unorm(hs) < odds) || hlsl::rr_unorm(hlsl::rr_hash(hs + 1u)) < hlsl::SheetDefectOdds(dirt_[c], h, area, dt) * defects;
                    nucleus = x + (float2(hlsl::rr_unorm(hlsl::rr_hash(hs + 2u)), hlsl::rr_unorm(hlsl::rr_hash(hs + 3u))) - 0.5f) * 0.8f *
                                      float2(cfg_.dx, cfg_.dy);
                }
            }
            hole_[c] = hlsl::SheetHoleEnd(best, score, x, eligible, nucleate, nucleus, hlsl::SheetDewetSpeed(cfg_.sigma) * dt);
            const bool now = hlsl::SheetHoleCovers(hole_[c], x);
            if (nucleate && hole_[c].c.x == nucleus.x && hole_[c].c.y == nucleus.y) ++ledger_.holeNuclei;
            if (now) {
                push_[c] = hlsl::SheetHolePack(x, hole_[c].c);
                ++covered;
            }
            rimCell_[c] = !now && !fed && (hole[0] || hole[1] || hole[2] || hole[3]) ? 1 : 0;
        }
    std::fill(strike_.begin(), strike_.end(), std::uint8_t{0});
    ledger_.holeCells = covered;
}

bool SheetReference::BodiesGather(const std::vector<float>* deposit, float dt) const {
    if (!deposit || deposit->empty()) return true;
    double mean = 0.0;
    for (float v : *deposit) mean += std::max(v, 0.0f);
    return !(mean / static_cast<double>(deposit->size()) > hlsl::kSheetFedFlux * dt);
}

void SheetReference::Events(float dt) {
    Begin();
    const int nx = cfg_.nx, ny = cfg_.ny;
    const float wet = hlsl::kSheetWetDepth;
    // The gathering first, as the GPU's events pass does (Frame has done it already, before the deposit, as the GPU reads the depths
    // before the frame's deposit); compact bodies not while the deposit averages more than the fed flux. The reference has no spawn
    // budget, so they always may bead.
    if (cfg_.gather && !gathered_) Gather(BodiesGather(lastDeposit_.empty() ? nullptr : &lastDeposit_, dt));
    gathered_ = false;
    // The dewetting holes, on the depths after the gathering and the deposit (the GPU's events pass, 4b).
    HoleStep(dt);
    FillPadded();
    auto H = [&](int i, int j) { return hp_[static_cast<size_t>(j + kHalo) * pw_ + i + kHalo]; };
    // Isolation from the state before any bead is made.
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            bool any = false;
            for (int b = -1; b <= 1 && !any; ++b)
                for (int a = -1; a <= 1; ++a)
                    if ((a || b) && H(i + a, j + b) >= wet) {
                        any = true;
                        break;
                    }
            isolated_[Index(i, j)] = any ? 0 : 1;
        }
    const float area = cfg_.dx * cfg_.dy;
    // The downslope neighbour of a ridge (along the in-plane gravity, the dominant axis), as the GPU's events pass takes it.
    const float gx = cfg_.gravity.x, gy = cfg_.gravity.y;
    const bool downY = std::fabs(gy) >= std::fabs(gx);
    const int downI = downY ? 0 : (gx > 0.0f ? 1 : -1), downJ = downY ? (gy < 0.0f ? -1 : 1) : 0;
    const bool slope = gx * gx + gy * gy > 1e-6f;
    // A head one cell wide that its trail no longer feeds (SheetHeadStarves), decided on the depths before any bead or shed, as the
    // GPU's events pass decides each cell from the tile's values. The supply: the kinematic flux of the upslope cell's depth toward
    // the head with that cell's shear (the reference has no waves' gain).
    std::vector<std::uint8_t> starves(h_.size(), 0);
    if (cfg_.headShed && slope && gatherFrame_) {
        const float2 axis(static_cast<float>(downI), static_cast<float>(downJ)); // glass x right, y up: the way down the slope
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const int c = Index(i, j);
                const int below = Cell(i + downI, j + downJ), up = Cell(i - downI, j - downJ);
                if (below < 0 || H(i + downI, j + downJ) >= wet) continue;
                const bool aside = downJ != 0 ? WetOrFrame(i + 1, j) || WetOrFrame(i - 1, j) : WetOrFrame(i, j + 1) || WetOrFrame(i, j - 1);
                if (aside) continue;
                const float hUp = up >= 0 ? H(i - downI, j - downJ) : 0.0f;
                const hlsl::SheetFace toward = hlsl::SheetFaceCoeffs(hlsl::dot(shear_[up >= 0 ? up : c], axis), hlsl::dot(cfg_.gravity, axis), cfg_.hCap, cfg_.uMax);
                const float qIn = hUp >= wet ? hlsl::SheetQ(hUp, toward) : 0.0f;
                // (beside a dewetting hole the head is what its rim left: it runs off at once)
                starves[c] = (rimCell_[c] && h_[c] >= hlsl::kSheetPuddleDepth) ||
                                     hlsl::SheetHeadStarves(h_[c], true, true, qIn, downJ != 0 ? cfg_.dy : cfg_.dx)
                                 ? 1
                                 : 0;
            }
    }
    // While the blocks bead, a lone cell too small for a block's bead joins its block's loose water instead of beading alone, and
    // beads alone only if its block neither beads nor waits (the GPU's events pass, 5 and 5d).
    std::vector<std::uint8_t> waits(h_.size(), 0);
    for (size_t c = 0; c < h_.size(); ++c) {
        const bool iso = isolated_[c] != 0;
        const float bv = hlsl::SheetBeadVolume(h_[c], iso, area);
        waits[c] = cfg_.blockBeads && bv > 0.0f && bv < hlsl::kSheetBlockBead ? 1 : 0;
        if (waits[c]) continue;
        if (bv > 0.0f) {
            const float before = h_[c];
            h_[c] = hlsl::kSheetTrailDepth;
            ++ledger_.beads;
            ledger_.beadVolume += (static_cast<double>(before) - h_[c]) * area;
        } else if (cfg_.shed && slope && h_[c] > cfg_.shedDepth) {
            // Water deeper than a head holds sheds the excess (not at the glass's downslope edge, where it leaves anyway).
            const int i = static_cast<int>(c % static_cast<size_t>(nx)), j = static_cast<int>(c / static_cast<size_t>(nx));
            if (Cell(i + downI, j + downJ) >= 0) {
                const float before = h_[c];
                h_[c] = cfg_.shedKeep;
                ++ledger_.sheds;
                ledger_.shedVolume += (static_cast<double>(before) - h_[c]) * area;
            }
        } else if (starves[c]) {
            // The starving head runs off as a drop and keeps the trail film.
            const float before = h_[c];
            h_[c] = hlsl::kSheetTrailDepth;
            ++ledger_.heads;
            ledger_.shedVolume += (static_cast<double>(before) - h_[c]) * area;
        }
    }
    // The blocks' loose water (SheetLooseWater: film-level water, thin lines across the slope that no face moves) into one bead
    // each, as the GPU's events pass makes them: a block that holds kSheetBlockBead beads at kSheetDewetRate (the odds from a hash of
    // the block and the frame) once no cell of its tile (2 x 2 blocks, the GPU's group) was fed this frame; the blocks of a tile too
    // thin to bead alone pool their water into one bead the same way. Until then, and while the tile is fed, its film-level water
    // waits instead of going to the film. The reference has no spawn budget. Blocks of kSheetBlockCells counted from the top-left
    // corner, as the GPU's tiles run (texture rows down the glass).
    std::vector<std::uint8_t> hold(h_.size(), 0), taken(h_.size(), 0);
    if (cfg_.blockBeads) {
        const int b = hlsl::kSheetBlockCells, tile = 2 * b;
        // The tiles a dewetting hole covers a cell of (the GPU's gsDewetZone), by texture rows down the glass.
        const int tilesX = (nx + tile - 1) / tile, tilesY = (ny + tile - 1) / tile;
        std::vector<std::uint8_t> zoneOf(static_cast<size_t>(tilesX) * tilesY, 0);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                if (hlsl::SheetHolePacked(push_[Index(i, j)])) zoneOf[static_cast<size_t>((ny - 1 - j) / tile) * tilesX + i / tile] = 1;
        std::vector<float> loose(h_.size(), 0.0f), rim(h_.size(), 0.0f);
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const int c = Index(i, j);
                loose[c] = waits[c] ? h_[c]
                                    : hlsl::SheetLooseWater(h_[c], WetOrFrame(i + 1, j), WetOrFrame(i - 1, j), WetOrFrame(i, j + 1), WetOrFrame(i, j - 1),
                                                            isolated_[c] != 0, downY);
                // The rim's water over kSheetRimKeep and a ridge between holes, all of it over the trail film, for the block's rim bead;
                // and, in a tile a hole has opened in, a cell over the mobility cap that no hole covers and nothing feeds (the rims' heap
                // between holes), its water over kSheetRimKeep too.
                const bool fedHere = lastDeposit_.size() == h_.size() && lastDeposit_[c] > hlsl::kSheetDewetFedFlux * dt;
                const bool heaped = zoneOf[static_cast<size_t>((ny - 1 - j) / tile) * tilesX + i / tile] && !hlsl::SheetHolePacked(push_[c]) &&
                                    !fedHere && h_[c] > hlsl::kSheetMobilityCap;
                if (ridgeCell_[c]) {
                    rim[c] = std::max(h_[c] - hlsl::kSheetTrailDepth, 0.0f);
                    loose[c] = 0.0f;
                } else if ((rimCell_[c] || heaped) && !(loose[c] > 0.0f)) {
                    rim[c] = std::max(h_[c] - hlsl::kSheetRimKeep, 0.0f);
                }
            }
        const float odds = hlsl::SheetDewetOdds(dt);
        // Cells of block (bx, by) in texture rows r (down the glass) and columns i; f(c) for each.
        auto forBlock = [&](int bx, int by, auto&& f) {
            for (int r = by * b; r < std::min((by + 1) * b, ny); ++r)
                for (int i = bx * b; i < std::min((bx + 1) * b, nx); ++i) f(Index(i, ny - 1 - r));
        };
        auto bead = [&](const std::vector<std::pair<int, int>>& list) {
            for (const auto& [bx, by] : list)
                forBlock(bx, by, [&](int c) {
                    if (!(loose[c] > 0.0f)) return;
                    h_[c] -= loose[c];
                    taken[c] = 1;
                    ledger_.beadVolume += static_cast<double>(loose[c]) * area;
                });
            ++ledger_.beads;
        };
        for (int ty = 0; ty * tile < ny; ++ty)
            for (int tx = 0; tx * tile < nx; ++tx) {
                bool fed = false;
                double pool = 0.0;
                std::vector<std::pair<int, int>> thin;
                std::vector<std::pair<std::pair<int, int>, double>> alone;
                // A tile with a dewetting hole counts as fed only from kSheetDewetFedFlux on (the GPU's gsDewetZone).
                const bool zone = zoneOf[static_cast<size_t>(ty) * tilesX + tx] != 0;
                const float fedFlux = zone ? hlsl::kSheetDewetFedFlux : hlsl::kSheetFedFlux;
                for (int by = 2 * ty; by < 2 * ty + 2 && by * b < ny; ++by)
                    for (int bx = 2 * tx; bx < 2 * tx + 2 && bx * b < nx; ++bx) {
                        double sum = 0.0, rimSum = 0.0;
                        forBlock(bx, by, [&](int c) {
                            sum += loose[c];
                            rimSum += rim[c];
                            fed = fed || (lastDeposit_.size() == h_.size() && lastDeposit_[c] > fedFlux * dt);
                        });
                        // The block's rim bead (kSheetRimBead): its rim cells' water, at once, whatever the tile is fed with.
                        if (rimSum * area >= hlsl::kSheetRimBead) {
                            const float took = static_cast<float>(std::min(1.0, 120e-9 / (rimSum * area)));
                            forBlock(bx, by, [&](int c) {
                                if (!(rim[c] > 0.0f)) return;
                                const float before = h_[c];
                                h_[c] = before - rim[c] * took;
                                ledger_.beadVolume += (static_cast<double>(before) - h_[c]) * area;
                            });
                            ++ledger_.beads;
                            ++ledger_.rimBeads;
                        }
                        if (sum * area >= hlsl::kSheetBlockBead) alone.push_back({{bx, by}, sum});
                        else {
                            thin.push_back({bx, by});
                            pool += sum;
                        }
                    }
                const bool poolBeads = pool * area >= hlsl::kSheetBlockBead;
                for (const auto& [blk, sum] : alone) {
                    forBlock(blk.first, blk.second, [&](int c) { hold[c] = 1; });
                    const std::uint32_t seed = hlsl::rr_hash3(static_cast<std::uint32_t>(blk.first * b), static_cast<std::uint32_t>(blk.second * b),
                                                              static_cast<std::uint32_t>(ledger_.frames) ^ 0x2C1B3C6Du);
                    if (!fed && hlsl::rr_unorm(seed) < odds) bead({blk});
                }
                if (fed || poolBeads)
                    for (const auto& blk : thin) forBlock(blk.first, blk.second, [&](int c) { hold[c] = 1; });
                const std::uint32_t seed = hlsl::rr_hash3(static_cast<std::uint32_t>(tx * tile), static_cast<std::uint32_t>(ty * tile),
                                                          static_cast<std::uint32_t>(ledger_.frames) ^ 0x7F4A7C15u);
                if (poolBeads && !fed && hlsl::rr_unorm(seed) < odds) bead(thin);
            }
        // A lone cell whose block neither beaded nor waits beads on its own after all.
        for (size_t c = 0; c < h_.size(); ++c) {
            if (!waits[c] || taken[c] || hold[c]) continue;
            const float before = h_[c];
            h_[c] = hlsl::kSheetTrailDepth;
            ++ledger_.beads;
            ledger_.beadVolume += (static_cast<double>(before) - h_[c]) * area;
        }
    }
    // The rain's film that falls on the drawn sheet (kSheetJoinDepth or more, no hole; the GPU's events pass, 7a): into it while the frame
    // lays more than the fed flux on average, else run off at once; booked as absorbed (of it rainFilm, and joinRunOff when it ran off). Its
    // share that strikes as drops churns the water (the turbidity below).
    if (cfg_.rainUmPerS > 0.0f) {
        double laid = 0.0;
        for (float v : lastDeposit_) laid += std::max(v, 0.0f);
        const bool feeds = !lastDeposit_.empty() && laid / static_cast<double>(lastDeposit_.size()) > hlsl::kSheetFedFlux * dt;
        const float rain = cfg_.rainUmPerS * 1e-6f * dt;
        for (size_t c = 0; c < h_.size(); ++c) {
            if (!(h_[c] >= hlsl::kSheetJoinDepth) || hlsl::SheetHolePacked(push_[c])) continue;
            double booked = static_cast<double>(rain) * area;
            if (feeds) {
                const float before = h_[c];
                h_[c] = before + rain;
                booked = (static_cast<double>(h_[c]) - before) * area;
            } else {
                ledger_.joinRunOff += booked;
            }
            ledger_.absorbed += booked;
            ledger_.rainFilm += booked;
            impact_[c] += rain * cfg_.rainImpactShare;
        }
    }
    for (size_t c = 0; c < h_.size(); ++c) {
        const bool iso = isolated_[c] != 0;
        if ((cfg_.handOverAll || iso) && !(hold[c] && h_[c] < wet)) {
            const float give = hlsl::SheetHandOver(h_[c], dt);
            if (give > 0.0f) {
                const float before = h_[c];
                h_[c] = before - give;
                ledger_.film += (static_cast<double>(before) - h_[c]) * area;
                if (cfg_.filmFeedback) film_[c] += before - h_[c];
            }
        }
    }
    // The turbidity, as the GPU's events pass works it out: the frame's impacts (the splash's share of the deposit, the drops that
    // joined) churn the water, the air of the last ones leaves.
    for (size_t c = 0; c < h_.size(); ++c) {
        turb_[c] = hlsl::SprayTurbidity(turb_[c], impact_[c] * 1e6f, 0.0f, dt);
        impact_[c] = 0.0f;
    }
    gatherFrame_ = true; // (a later Events of its own looks for heads)
}

int SheetReference::Frame(float dt, const std::vector<float>* deposit) {
    Begin();
    if (shearDirty_) UpdateFaces();
    depositRateMax_ = 0.0f;
    depositDepthMax_ = 0.0f;
    lastDeposit_.clear();
    if (cfg_.eventsFirst && cfg_.gather) {
        // About gatherHz times a second, on the depths before the deposit, as the GPU's events pass gathers.
        bool now = true;
        if (cfg_.gatherHz > 0.0f) {
            const double period = 1.0 / cfg_.gatherHz;
            gatherClock_ += dt;
            now = gatherClock_ + 1e-6 >= period;
            if (now) gatherClock_ = std::clamp(gatherClock_ - period, 0.0, period);
        }
        if (now) Gather(BodiesGather(deposit, dt));
        gathered_ = true;
        gatherFrame_ = now;
    }
    if (deposit) Deposit(*deposit);
    if (cfg_.eventsFirst) Events(dt);

    // The rate and the deepest water this frame steps with.
    float rate = 0.0f, hMax = 0.0f;
    switch (cfg_.rate) {
    case SheetRefConfig::Rate::Now:
        rate = std::max(std::max(substepMaxRate_, StateRate()), 1e-9f);
        hMax = MaxDepth();
        break;
    case SheetRefConfig::Rate::Previous:
        rate = std::max(substepMaxRate_, 1e-9f);
        hMax = MaxDepth();
        break;
    case SheetRefConfig::Rate::Host: {
        // The ledger of `hostLag` frames ago: its greatest R_i and depth; the deposit's own bound on top.
        const long long k = static_cast<long long>(rateHistory_.size()) - cfg_.hostLag;
        const float ledgerRate = k >= 0 ? rateHistory_[static_cast<size_t>(k)] : 0.0f;
        const float ledgerDepth = k >= 0 ? depthHistory_[static_cast<size_t>(k)] : 0.0f;
        rate = hlsl::SheetStepRate(ledgerRate, lastRate_, dt, depositRateMax_);
        hMax = ledgerDepth + depositDepthMax_;
        break;
    }
    }
    const float invDx = 1.0f / cfg_.dx, invDy = 1.0f / cfg_.dy;
    const float dtCap = hlsl::SheetCapillaryStep(hMax, cfg_.hCap, cfg_.sigma, invDx * invDx, invDy * invDy);
    float dtSub = dt;
    const int n = hlsl::SheetSubstepsAt(dt, rate, dtCap, cfg_.courant, cfg_.maxSteps, dtSub);
    lastRate_ = rate;
    // The first substep moves the water from the state the events left (the deposit, the drops that joined): its rate counts too, held to
    // the Courant cap as that substep holds the cell (the GPU's first substep books it in ledger words 3 and 33; the review's R4S-7).
    substepMaxRate_ = 0.0f;
    substepRealizedRate_ = 0.0f;
    if (n > 0)
        for (size_t c = 0; c < h_.size(); ++c) {
            const float r = hlsl::SheetCellRate(h_[c], cellX_[c], cellY_[c], invDx, invDy);
            substepMaxRate_ = std::max(substepMaxRate_, r);
            substepRealizedRate_ = std::max(substepRealizedRate_, cfg_.courantCap && r * dtSub > hlsl::kSheetCourantCap ? hlsl::kSheetCourantCap / dtSub : r);
        }
    for (int s = 0; s < n; ++s) Substep(dtSub);
    if (!cfg_.eventsFirst) Events(dt);
    rateHistory_.push_back(substepMaxRate_);
    depthHistory_.push_back(MaxDepth());
    ++ledger_.frames;
    lastSteps_ = n;
    lastDtSub_ = dtSub;
    // The Courant numbers the frame met, as the host reads them back (ledger words 33 and 3 times the substep).
    lastCflSeen_ = n > 0 ? substepRealizedRate_ * dtSub : 0.0f;
    lastCflWanted_ = n > 0 ? substepMaxRate_ * dtSub : 0.0f;
    return n;
}

float SheetReference::StateRate() {
    if (shearDirty_) UpdateFaces();
    const float invDx = 1.0f / cfg_.dx, invDy = 1.0f / cfg_.dy;
    float r = 0.0f;
    for (size_t c = 0; c < h_.size(); ++c) r = std::max(r, hlsl::SheetCellRate(h_[c], cellX_[c], cellY_[c], invDx, invDy));
    return r;
}

float SheetReference::MaxDepth() const {
    float m = 0.0f;
    for (float v : h_) m = std::max(m, v);
    return m;
}

double SheetReference::Volume() const {
    double v = 0.0;
    for (float x : h_) v += x;
    return v * cfg_.dx * cfg_.dy;
}

double SheetReference::Balance() const {
    return Volume() + ledger_.out + ledger_.joinRunOff + ledger_.film + ledger_.beadVolume + ledger_.shedVolume - ledger_.deposited - ledger_.absorbed -
           initial_;
}

} // namespace rr::sim
