#include "simulation/drop_reference.h"

#include <cmath>

namespace rr::sim {

hlsl::DropForceParams DefaultForceParams() {
    // Defaults follow the calibration in docs/PHYSICS.md (weathered truck windshield, 10 deg rake).
    hlsl::DropForceParams p{};
    const float rake = 10.0f * 3.14159265f / 180.0f;
    p.gravity = float2(0.0f, -9.81f * std::cos(rake));
    p.inertial = float2(0.0f, 0.0f);
    p.glassSize = float2(2.4f, 1.0f);
    p.stagnation = float2(0.0f, -0.1f);   // near the glass base: the cab face continues over the grille
    p.faceExtent = float2(1.08f, 1.6f);   // cab sides just beyond the glass, roof/deflector well above it
    p.airTangential = float2(0.0f, 0.0f);
    p.airSpeed = 0.0f;
    p.edgeSpeedMax = 1.2f;
    p.blFactor = 0.8f;
    p.attachedBlend = 0.0f;
    p.surfaceTension = 0.0728f;
    p.retentionK = 0.8f;                  // Li et al. 2023: 0.59-0.99 for water
    p.hysteresis = 0.33f;                 // weathered glass: theta_a 55 deg, theta_r 25 deg
    p.windDragK = 0.8f / 14.5f;           // keeps We_crit = 14.5 dcos (White & Schmucker 2021)
    p.frictionBeta = 200.0f;              // Li et al. 2023: 56-216 for water
    p.stopRatio = 0.8f;
    p.rewetGain = 0.5f;
    p.vibration = 0.0f;
    p.contactAngle = 45.0f * 3.14159265f / 180.0f;
    p.relaxTime = 0.02f;
    p.maxSpeed = 1.0f;
    return p;
}

hlsl::DropForceParams ForcesFromConstants(const hlsl::SimConstants& c) {
    hlsl::DropForceParams f{};
    f.gravity = float2(c.force0.x, c.force0.y);
    f.inertial = float2(c.force0.z, c.force0.w);
    f.glassSize = float2(c.force1.x, c.force1.y);
    f.stagnation = float2(c.force1.z, c.force1.w);
    f.faceExtent = float2(c.force2.x, c.force2.y);
    f.airTangential = float2(c.force2.z, c.force2.w);
    f.airSpeed = c.force3.x;
    f.edgeSpeedMax = c.force3.y;
    f.blFactor = c.force3.z;
    f.attachedBlend = c.force3.w;
    f.surfaceTension = c.force4.x;
    f.retentionK = c.force4.y;
    f.hysteresis = c.force4.z;
    f.windDragK = c.force4.w;
    f.frictionBeta = c.force5.x;
    f.stopRatio = c.force5.y;
    f.rewetGain = c.force5.z;
    f.vibration = c.force5.w;
    f.contactAngle = c.force6.x;
    f.relaxTime = c.force6.y;
    f.maxSpeed = c.force6.z;
    return f;
}

void DropReferenceSim::Add(float2 pos, float volume, float2 vel) { drops_.push_back({pos, vel, volume, true, false}); }

void DropReferenceSim::Step(float dt) {
    const auto& fp = settings_.forces;
    for (auto& d : drops_) {
        if (!d.alive) continue;
        hlsl::DropStepInput in{};
        in.position = d.pos;
        in.velocity = d.vel;
        in.volumeUl = d.volume;
        in.pinNoise = 1.0f;
        in.wetness = 0.0f;
        in.extraForce = float2(0.0f, 0.0f);
        in.sliding = d.sliding;
        const auto r = hlsl::StepDrop(in, fp, dt);
        d.vel = r.velocity;
        d.sliding = r.sliding;
        d.pos += d.vel * dt;
        if (settings_.evaporationPerMm > 0.0f)
            d.volume = hlsl::EvaporateVolume(d.volume, fp.contactAngle, settings_.evaporationPerMm, dt);
        if (d.volume < settings_.minVolume || d.pos.y < 0.0f || d.pos.y > settings_.glassHeight ||
            std::fabs(d.pos.x) > settings_.glassHalfWidth)
            d.alive = false;
    }
    Merge();
}

void DropReferenceSim::Run(float seconds, float maxSubDt) {
    int steps = static_cast<int>(std::ceil(seconds / maxSubDt));
    if (steps < 1) steps = 1;
    const float dt = seconds / static_cast<float>(steps);
    for (int i = 0; i < steps; ++i) Step(dt);
}

void DropReferenceSim::Merge() {
    // Same rule as the GPU: every drop points at the largest overlapping neighbour that dominates it
    // (bigger volume, ties broken by lower index). Only merges whose target is itself not merging this step
    // are applied; chains resolve over the following steps. Volume and momentum are conserved exactly.
    const size_t n = drops_.size();
    std::vector<int> target(n, -1);
    const float theta = settings_.forces.contactAngle;
    for (size_t i = 0; i < n; ++i) {
        if (!drops_[i].alive) continue;
        const float ai = hlsl::ContactRadiusMm(drops_[i].volume, theta) * 1e-3f;
        float best = -1.0f;
        for (size_t j = 0; j < n; ++j) {
            if (j == i || !drops_[j].alive) continue;
            const bool dominates = drops_[j].volume > drops_[i].volume || (drops_[j].volume == drops_[i].volume && j < i);
            if (!dominates) continue;
            const float aj = hlsl::ContactRadiusMm(drops_[j].volume, theta) * 1e-3f;
            const float dist = hlsl::length(drops_[i].pos - drops_[j].pos);
            if (dist < settings_.mergeDistanceFactor * (ai + aj) && drops_[j].volume > best) {
                best = drops_[j].volume;
                target[i] = static_cast<int>(j);
            }
        }
    }
    for (size_t i = 0; i < n; ++i) {
        const int t = target[i];
        if (t < 0 || target[static_cast<size_t>(t)] >= 0) continue; // target is merging away itself: wait
        RefDrop& dst = drops_[static_cast<size_t>(t)];
        RefDrop& src = drops_[i];
        const float v = dst.volume + src.volume;
        dst.pos = (dst.pos * dst.volume + src.pos * src.volume) / v;
        dst.vel = (dst.vel * dst.volume + src.vel * src.volume) / v;
        dst.volume = v;
        src.alive = false;
        src.volume = 0.0f;
        ++merges_;
    }
}

double DropReferenceSim::TotalVolume() const {
    double v = 0.0;
    for (const auto& d : drops_)
        if (d.alive) v += d.volume;
    return v;
}

int DropReferenceSim::AliveCount() const {
    int c = 0;
    for (const auto& d : drops_)
        if (d.alive) ++c;
    return c;
}

} // namespace rr::sim
