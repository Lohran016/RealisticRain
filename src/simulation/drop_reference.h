#pragma once
// CPU reference implementation of the drop simulation.
// It runs the exact shared physics (shaders/common/drop_physics.hlsli) plus the same merge rules the GPU uses,
// so unit tests can validate behaviour (gravity, airflow, adhesion, coalescence, evaporation, time-step
// independence) without a GPU or the game.

#include <cstdint>
#include <vector>

#include "common/drop_physics.hlsli"
#include "common/sim_shared.hlsli"

namespace rr::sim {

using hlsl::float2;

hlsl::DropForceParams DefaultForceParams();

// The force parameters a pane's simulation constants give the GPU (mirrors LoadForces in shaders/sim.hlsl).
hlsl::DropForceParams ForcesFromConstants(const hlsl::SimConstants& c);

struct RefDrop {
    float2 pos;
    float2 vel;
    float volume = 0.0f; // uL
    bool alive = true;
    bool sliding = false;
};

struct RefSimSettings {
    hlsl::DropForceParams forces = DefaultForceParams();
    float evaporationPerMm = 0.0f; // uL / (s * mm of contact radius)
    float mergeDistanceFactor = 0.9f; // drops merge when centre distance < factor * (a1 + a2)
    float glassHalfWidth = 1.2f;
    float glassHeight = 1.0f;
    float minVolume = 0.002f;
};

class DropReferenceSim {
public:
    explicit DropReferenceSim(RefSimSettings s = {}) : settings_(s) {}

    void Add(float2 pos, float volume, float2 vel = float2(0.0f, 0.0f));
    // One step: physics for every drop, then coalescence (root-only merges, like the GPU), evaporation, boundary.
    void Step(float dt);
    // Runs `seconds` with fixed substeps of at most maxSubDt (mirrors the plugin's accumulator).
    void Run(float seconds, float maxSubDt);

    double TotalVolume() const;
    int AliveCount() const;
    std::vector<RefDrop>& Drops() { return drops_; }
    const std::vector<RefDrop>& Drops() const { return drops_; }
    RefSimSettings& Settings() { return settings_; }
    std::uint64_t MergeCount() const { return merges_; }

private:
    void Merge();
    RefSimSettings settings_;
    std::vector<RefDrop> drops_;
    std::uint64_t merges_ = 0;
};

} // namespace rr::sim
