#include "simulation/lead_select.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

LeadKind LeadKindOfSize(double length, double height, bool hasTrailer) {
    if (height < 1.9) return LeadKind::Car;
    if (height < 2.7 && length < 7.5 && !hasTrailer) return LeadKind::Van;
    if (hasTrailer || length > 13.0) return LeadKind::Semi;
    return LeadKind::Bus;
}

bool LeadInMyFrame(const WorldVehicle& v, const MyVehicle& me, const LeadSelectTuning& t, LeadVehicle& out) {
    if (v.parked) return false;
    // Its centre and its way in my vehicle's frame (X right, Y up, Z backward).
    const Vec3 d = RotateInverse(me.orientation, v.position - me.position);
    const Vec3 f = RotateInverse(me.orientation, v.forward);
    const double fl = std::hypot(f.x, f.z);
    if (fl < 1e-6) return false;
    // Its heading against mine: my forward is -Z.
    const double headingCos = -f.z / fl;
    if (headingCos < t.minHeadingCos) return false;
    if (std::fabs(d.y - me.windshield.y) > t.maxHeightDiff + 0.5 * v.height) return false;
    // Its rear: the centre less half its length along its way (horizontal).
    const double rearX = d.x - 0.5 * v.length * f.x / fl, rearZ = d.z - 0.5 * v.length * f.z / fl;
    // The gap along my path: from my windshield (vehicle z) forward (-z) to its rear.
    const double gap = me.windshield.z - rearZ;
    if (!(gap > 0.0) || gap > t.maxGap) return false;
    // My path bends with my yaw rate: at a distance s ahead it lies 0.5 k s^2 to the side (k = yaw rate / speed, + left).
    const double k = me.speed > 1.0 ? me.yawRate / me.speed : 0.0;
    const double s = -d.z; // (its centre's distance ahead of my origin)
    const double pathX = -0.5 * k * s * std::fabs(s);
    const double lateral = d.x - pathX;
    (void)rearX;
    if (std::fabs(lateral) > t.corridor + 0.5 * v.width) return false;
    out.kind = LeadKindOfSize(v.length, v.height, v.hasTrailer);
    out.gap = gap;
    out.speed = std::max(v.speed, 0.0) * headingCos;
    out.lateral = lateral;
    out.weight = 1.0;
    return true;
}

void LeadSelector::Reset() {
    tracks_.clear();
    leads_.clear();
}

const std::vector<LeadVehicle>& LeadSelector::Update(double now, const std::vector<WorldVehicle>& world, const MyVehicle& me,
                                                     const std::vector<std::uint64_t>& mine, const LeadSelectTuning& t) {
    // Seen this reading.
    for (const WorldVehicle& v : world) {
        if (std::find(mine.begin(), mine.end(), v.id) != mine.end()) continue;
        LeadVehicle l;
        if (!LeadInMyFrame(v, me, t, l)) continue;
        auto it = std::find_if(tracks_.begin(), tracks_.end(), [&](const Track& tr) { return tr.id == v.id; });
        if (it == tracks_.end()) {
            Track tr;
            tr.id = v.id;
            tr.updatedAt = now;
            tracks_.push_back(tr);
            it = tracks_.end() - 1;
        }
        it->last = l;
        it->seenAt = now;
    }
    // Fade each track in while it is seen, hold it a while after, fade it out; drop the gone ones.
    for (Track& tr : tracks_) {
        const double dt = std::clamp(now - tr.updatedAt, 0.0, 0.5);
        tr.updatedAt = now;
        const bool seen = now - tr.seenAt <= 1e-9;
        const bool held = now - tr.seenAt <= t.hold;
        if (seen) tr.weight = std::min(1.0, tr.weight + dt / std::max(t.fadeIn, 1e-3));
        else if (!held) tr.weight = std::max(0.0, tr.weight - dt / std::max(t.fadeOut, 1e-3));
    }
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(), [&](const Track& tr) { return tr.weight <= 0.0 && now - tr.seenAt > t.hold; }),
                  tracks_.end());
    // The leads, nearest first.
    leads_.clear();
    for (const Track& tr : tracks_) {
        if (tr.weight <= 0.0) continue;
        LeadVehicle l = tr.last;
        l.weight = tr.weight;
        leads_.push_back(l);
    }
    std::sort(leads_.begin(), leads_.end(), [](const LeadVehicle& a, const LeadVehicle& b) { return a.gap < b.gap; });
    if (static_cast<int>(leads_.size()) > t.maxLeads) leads_.resize(static_cast<size_t>(std::max(t.maxLeads, 0)));
    return leads_;
}

} // namespace rr::sim
