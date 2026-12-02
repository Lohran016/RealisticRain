#include "simulation/cabin_fog.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rr::sim {

namespace {

// A fixed unevenness of the glass, cell by cell: condensation never forms as one even sheet (the glass is not equally clean or
// equally cold everywhere). +-12 %, the same for a cell in every session.
float Uneven(int pane, int x, int y) {
    std::uint32_t h = static_cast<std::uint32_t>(pane) * 0x9E3779B1u ^ static_cast<std::uint32_t>(x) * 0x85EBCA77u ^ static_cast<std::uint32_t>(y) * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return 0.88f + 0.24f * static_cast<float>(h & 0xFFFFu) / 65535.0f;
}

double Toward(double value, double target, double dt, double tau) { return target + (value - target) * std::exp(-dt / std::max(tau, 1e-3)); }

} // namespace

CabinFog::CabinFog(CabinFogParams p) : p_(p) { Reset(); }

void CabinFog::Reset() {
    blower_ = 0.0;
    level_ = levelSet_; // (the fan stands: the level it will run at is the one set)
    Clear();
}

bool CabinFog::SetFanLevel(double level) {
    level = std::isfinite(level) ? std::clamp(level, 0.05, 1.0) : 1.0;
    if (level == levelSet_) return false;
    levelSet_ = level;
    for (Pane& p : panes_) BuildJet(p); // a jet's reach is its flow's
    return true;
}

void CabinFog::Clear() {
    damp_ = 0.0;
    for (auto& f : fog_) f.fill(0.0f);
    mean_.fill(0.0);
    any_ = false;
}

double CabinFog::FromAir() const { return std::clamp((damp_ - p_.onset) / (1.0 - p_.onset), 0.0, 1.0); }

void CabinFog::Count() {
    any_ = false;
    for (int pane = 0; pane < kFogPanes; ++pane) {
        double s = 0.0;
        for (float f : fog_[pane]) s += f;
        mean_[pane] = s / (kFogW * kFogH);
        any_ = any_ || s > 0.0;
    }
}

void CabinFog::Settle() {
    const double fromAir = FromAir();
    for (int pane = 0; pane < kFogPanes; ++pane) {
        const Pane& p = panes_[pane];
        if (p.width <= 0.0 || p.height <= 0.0) continue;
        const double shift = std::clamp(p.drop, 0.0, 1.0) * kFogH;
        for (int y = 0; y < kFogH; ++y) {
            for (int x = 0; x < kFogW; ++x) {
                const double at = y + 0.5 - (x >= p.dropFrom && x < p.dropTo ? shift : 0.0); // where this row of the glass stands in the pane
                const size_t jy = static_cast<size_t>(std::clamp(static_cast<int>(at), 0, kFogH - 1));
                const size_t i = static_cast<size_t>(y) * kFogW + static_cast<size_t>(x);
                fog_[pane][i] = at < 0.0 ? 0.0f
                                         : static_cast<float>(std::clamp(fromAir * Uneven(pane, x, y) * (1.0 - blower_ * p.jet[jy * kFogW + static_cast<size_t>(x)]), 0.0, 1.0));
            }
        }
    }
    Count();
}

void CabinFog::SetPane(int pane, double width, double height, const FogVent* vents, int count) {
    if (pane < 0 || pane >= kFogPanes) return;
    Pane& p = panes_[pane];
    bool same = std::fabs(p.width - width) < 1e-3 && std::fabs(p.height - height) < 1e-3 && static_cast<int>(p.vents.size()) == count;
    for (int i = 0; same && i < count; ++i)
        same = std::fabs(p.vents[i].x - vents[i].x) < 1e-4 && std::fabs(p.vents[i].y - vents[i].y) < 1e-4 && std::fabs(p.vents[i].dirX - vents[i].dirX) < 1e-4 &&
               std::fabs(p.vents[i].dirY - vents[i].dirY) < 1e-4;
    if (same) return;
    if (width <= 0.0 || height <= 0.0) { // the pane is gone: so is what lay on it
        fog_[pane].fill(0.0f);
        Count();
    }
    p.width = width;
    p.height = height;
    p.vents.assign(vents, vents + std::max(count, 0));
    BuildJet(p);
}

// A jet along the glass: strongest at its outlet, weaker with the distance it has run (1/e at jetReach, at the fan's full speed; a
// slower fan's jet carries less far: reachPerFlow), and as wide as it has spread (a half width that grows with the distance). Behind
// the outlet only the little the air drags along beside it.
void CabinFog::BuildJet(Pane& p) const {
    p.jet.fill(0.0f);
    if (p.width <= 0.0 || p.height <= 0.0) return;
    const double reach = std::max(p_.jetReach * std::pow(levelSet_, p_.reachPerFlow), 1e-3); // (at full speed: jetReach itself)
    for (int y = 0; y < kFogH; ++y)
        for (int x = 0; x < kFogW; ++x) {
            const double px = (x + 0.5) / kFogW * p.width, py = (y + 0.5) / kFogH * p.height;
            double best = 0.0;
            for (const FogVent& v : p.vents) {
                const double dl = std::hypot(v.dirX * p.width, v.dirY * p.height);
                if (dl < 1e-6) continue;
                const double ux = v.dirX * p.width / dl, uy = v.dirY * p.height / dl; // the jet's way, in metres on the pane
                const double rx = px - v.x * p.width, ry = py - v.y * p.height;
                const double along = rx * ux + ry * uy, across = std::fabs(rx * uy - ry * ux);
                const double run = std::max(along, 0.0);
                const double half = p_.jetWidth + p_.jetSpread * run;
                const double behind = along < 0.0 ? std::exp(along / 0.04) : 1.0;
                best = std::max(best, behind * std::exp(-run / reach) * std::exp(-(across * across) / (half * half)));
            }
            p.jet[static_cast<size_t>(y) * kFogW + static_cast<size_t>(x)] = static_cast<float>(best);
        }
}

void CabinFog::SetGlassDrop(int pane, double share, double from, double to) {
    if (pane < 0 || pane >= kFogPanes) return;
    Pane& p = panes_[pane];
    p.drop = std::clamp(share, 0.0, 1.0);
    p.dropFrom = std::clamp(static_cast<int>(std::floor(std::clamp(from, 0.0, 1.0) * kFogW + 0.5)), 0, kFogW);
    p.dropTo = std::clamp(static_cast<int>(std::floor(std::clamp(to, 0.0, 1.0) * kFogW + 0.5)), p.dropFrom, kFogW);
}

void CabinFog::Remap(int pane, const double a[6]) {
    if (pane < 0 || pane >= kFogPanes) return;
    const std::array<float, kFogW * kFogH> old = fog_[pane];
    auto at = [&old](int x, int y) { return old[static_cast<size_t>(std::clamp(y, 0, kFogH - 1)) * kFogW + static_cast<size_t>(std::clamp(x, 0, kFogW - 1))]; };
    for (int y = 0; y < kFogH; ++y)
        for (int x = 0; x < kFogW; ++x) {
            const double u = (x + 0.5) / kFogW, v = (y + 0.5) / kFogH;
            const double fu = (a[0] * u + a[1] * v + a[2]) * kFogW - 0.5, fv = (a[3] * u + a[4] * v + a[5]) * kFogH - 0.5;
            const int x0 = static_cast<int>(std::floor(fu)), y0 = static_cast<int>(std::floor(fv));
            const double tx = std::clamp(fu - x0, 0.0, 1.0), ty = std::clamp(fv - y0, 0.0, 1.0);
            const double top = at(x0, y0) * (1.0 - tx) + at(x0 + 1, y0) * tx, bottom = at(x0, y0 + 1) * (1.0 - tx) + at(x0 + 1, y0 + 1) * tx;
            fog_[pane][static_cast<size_t>(y) * kFogW + static_cast<size_t>(x)] = static_cast<float>(top * (1.0 - ty) + bottom * ty);
        }
    Count();
}

double CabinFog::AiringRate(double openShare, double truckSpeed) const {
    return std::clamp(openShare, 0.0, 2.0) * (p_.airingStill + p_.airingPerMs * std::max(truckSpeed, 0.0));
}

void CabinFog::Step(double dt, double rain, bool acOn, double speed, double airing) {
    dt = std::clamp(dt, 0.0, 0.25);
    if (dt <= 0.0) return;
    const bool raining = rain > 0.02;
    blower_ = Toward(blower_, acOn ? 1.0 : 0.0, dt, p_.blowerS / 2.3); // 90 % of the way in blowerS
    level_ = Toward(level_, levelSet_, dt, p_.blowerS / 2.3);          // a new level: the fan changes speed as it spins up
    // How fast the air the fan blows takes up water, against the fan at full speed (1 there, exactly: the model as it always was).
    const double dry = std::pow(level_, p_.dryPerFlow);
    // The setting's speed is the clock of the air and of the condensation - how fast the glass fogs up and how fast it clears -,
    // not the blower's.
    dt = std::min(dt * std::clamp(speed, 0.05, 20.0), 1.0);
    // The cabin's air: damp in rain, the harder the rain the damper; the running blower dries it whatever the weather, the slower
    // the less air it moves.
    if (blower_ > 0.5) damp_ = Toward(damp_, 0.0, dt, p_.dampFallAcS / dry);
    else if (raining) damp_ = Toward(damp_, std::min(1.0, p_.dampBase + p_.dampPerRain * rain), dt, p_.dampRiseS);
    else damp_ = Toward(damp_, 0.0, dt, p_.dampFallDryS);
    // An open window: the outside air through the cabin carries the dampness off, rain or not.
    airing = std::clamp(airing, 0.0, 2.0);
    if (airing > 1e-4) damp_ = Toward(damp_, 0.0, dt, 1.0 / airing);
    if (damp_ < 1e-6) damp_ = 0.0;

    const double fromAir = FromAir();
    if (!any_ && fromAir <= 0.0) return; // clear glass and air too dry to fog it: nothing to do
    const double form = 1.0 - std::exp(-dt / p_.formS);
    for (int pane = 0; pane < kFogPanes; ++pane) {
        const Pane& p = panes_[pane];
        if (p.width <= 0.0 || p.height <= 0.0) continue;
        auto& fog = fog_[pane];
        // The cells are the glass's own: with the glass lowered, each row stands `shift` rows lower in the pane, where the jets and
        // the rising air are. A row under the pane's bottom is in the door, past the seal that wiped it.
        const double shift = std::clamp(p.drop, 0.0, 1.0) * kFogH;
        for (int y = 0; y < kFogH; ++y) {
            for (int x = 0; x < kFogW; ++x) {
                const size_t i = static_cast<size_t>(y) * kFogW + static_cast<size_t>(x);
                // (only the columns of the glass that goes down: glass beside it stands - SetGlassDrop)
                const double at = y + 0.5 - (x >= p.dropFrom && x < p.dropTo ? shift : 0.0);
                if (at < 0.0) {
                    fog[i] = 0.0f;
                    continue;
                }
                const size_t jy = static_cast<size_t>(std::min(static_cast<int>(at), kFogH - 1));
                // Into the cabin's air as far as it is dry - from the bottom up: that air comes from the dashboard and rises along the glass.
                // And into the air an open window sends through the cabin, however damp the cabin is.
                const double still = (1.0 - damp_) / p_.stillClearS * (1.4 - 0.8 * at / kFogH) + airing * p_.airingOnGlass;
                const double jet = blower_ * p.jet[jy * kFogW + static_cast<size_t>(x)];
                // What the air by this cell can lay on the glass: the cabin's dampness, less in a jet (that air is dry, at any speed of
                // the fan: a slower one's jet only carries less far - its map).
                const double target = std::clamp(fromAir * Uneven(pane, x, y) * (1.0 - jet), 0.0, 1.0);
                double f = fog[i];
                if (target > f) f += (target - f) * form;
                // Evaporation: into the cabin's air, and into a jet's however damp the cabin is - the slower the jet, the slower.
                const double rate = still + jet / p_.jetClearS * dry;
                if (f > target) f = target + (f - target) / (1.0 + dt * rate); // an implicit step: stable at any frame time, no exp per cell
                fog[i] = static_cast<float>(f < 1e-4 ? 0.0 : f);
            }
        }
    }
    Count();
}

float CabinFog::At(int pane, double fx, double fy) const {
    if (pane < 0 || pane >= kFogPanes) return 0.0f;
    const int x = std::clamp(static_cast<int>(fx * kFogW), 0, kFogW - 1);
    const bool down = x >= panes_[pane].dropFrom && x < panes_[pane].dropTo;
    const int y = static_cast<int>(std::floor(fy * kFogH + (down ? std::clamp(panes_[pane].drop, 0.0, 1.0) * kFogH : 0.0)));
    if (y >= kFogH) return 0.0f; // above the lowered glass's top: the opening
    return fog_[pane][static_cast<size_t>(std::max(y, 0)) * kFogW + static_cast<size_t>(x)];
}

double CabinFog::Jet(int pane, double fx, double fy) const {
    if (pane < 0 || pane >= kFogPanes) return 0.0;
    const int x = std::clamp(static_cast<int>(fx * kFogW), 0, kFogW - 1), y = std::clamp(static_cast<int>(fy * kFogH), 0, kFogH - 1);
    return panes_[pane].jet[static_cast<size_t>(y) * kFogW + static_cast<size_t>(x)];
}

} // namespace rr::sim
