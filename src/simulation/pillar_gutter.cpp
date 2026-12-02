#include "simulation/pillar_gutter.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

namespace {
double Smooth(double a, double b, double x) {
    const double t = std::clamp((x - a) / std::max(1e-9, b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
} // namespace

PillarGutterParams PillarGutterFor(double rakeDeg) {
    // Upright glass (up to 15 deg from the vertical: trucks, coaches) to a car's (45 deg and more).
    const double car = Smooth(15.0, 45.0, rakeDeg);
    PillarGutterParams p;
    p.carryUlPerS = 1500.0 + (600.0 - 1500.0) * car;
    p.holdUl = 250.0 + (120.0 - 250.0) * car;
    p.maxShare = 0.35 + (0.85 - 0.35) * car;
    return p;
}

void PillarGutter::Add(int side, double volumeUl, double meanHeightM) {
    if (!(volumeUl > 0.0)) return;
    const int s = side & 1;
    in_[s] += volumeUl;
    hold_[s] += volumeUl;
    holdMoment_[s] += volumeUl * meanHeightM;
}

double PillarGutter::Share(double airBack, double towardSide) const {
    // At no yaw the two pillars share alike; a cross wind of about 15 deg gives the lee side all of its share and leaves the
    // windward one little (the windward pillar's vortex is compact and close to the glass, the lee side's large: Murad et al.).
    const double yaw = std::clamp(0.5 + 2.0 * towardSide, 0.15, 1.0);
    return p_.maxShare * Smooth(p_.airFrom, p_.airFull, airBack) * yaw;
}

PillarGutter::Crossing PillarGutter::Step(int side, double dt, double airBack, double towardSide) {
    const int s = side & 1;
    Crossing out;
    if (!(dt > 0.0)) return out;
    clock_[s] += dt;
    const double meanHeight = hold_[s] > 0.0 ? holdMoment_[s] / hold_[s] : 0.0;
    // Down the channel first: up to what it carries in this step.
    const double drained = std::min(hold_[s], p_.carryUlPerS * dt);
    hold_[s] -= drained;
    down_[s] += drained;
    // What it cannot hold runs over: the air's share on its way round the pillar, the rest off the pillar's foot.
    const double surplus = std::max(0.0, hold_[s] - p_.holdUl);
    if (surplus > 0.0) {
        const double taken = surplus * Share(airBack, towardSide);
        hold_[s] -= surplus;
        down_[s] += surplus - taken;
        if (taken > 0.0) way_[s].push_back({clock_[s] + p_.delayS, taken, meanHeight});
    }
    holdMoment_[s] = hold_[s] * meanHeight;
    // What the air took a while ago arrives.
    double moment = 0.0;
    while (!way_[s].empty() && way_[s].front().due <= clock_[s]) {
        out.volumeUl += way_[s].front().volumeUl;
        moment += way_[s].front().volumeUl * way_[s].front().heightM;
        way_[s].pop_front();
    }
    if (out.volumeUl > 0.0) {
        out.heightM = moment / out.volumeUl;
        crossed_[s] += out.volumeUl;
    }
    return out;
}

double PillarGutter::Travelling(int side) const {
    double sum = 0.0;
    for (const Parcel& parcel : way_[side & 1]) sum += parcel.volumeUl;
    return sum;
}

void PillarGutter::Clear() {
    for (int s = 0; s < 2; ++s) {
        cleared_ += hold_[s] + Travelling(s);
        hold_[s] = holdMoment_[s] = 0.0;
        way_[s].clear();
    }
}

double PillarGutter::Balance() const {
    double b = -cleared_;
    for (int s = 0; s < 2; ++s) b += in_[s] - down_[s] - crossed_[s] - hold_[s] - Travelling(s);
    return b;
}

} // namespace rr::sim
