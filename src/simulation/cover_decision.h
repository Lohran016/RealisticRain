#pragma once
// The cover probe's decision (shaders/cover.hlsl samples the depth where the rain comes from): covered or open.
//
// Covered past 65 % of the samples near, open below 35 %, each only after three readings in a row: at a hard 50 % the
// decision flipped several times a second where half the samples saw trees about 6.3 m off, just inside the probe's
// 6 m reach, and the rain came and went with it (the user's log, 2026-11-04, 23:40). A reading needs 16 samples; without
// one for 3 s (the head down, the zoom, the rain's way out of view) there is no evidence of a cover any more and the
// decision goes back to open - held, "covered" stood for 27 s in the open after a zoom, and the glass stayed dry.

#include <cstdint>

namespace rr::sim {

struct CoverDecision {
    static constexpr std::uint32_t kMinSamples = 16;
    static constexpr double kCoverShare = 0.65, kOpenShare = 0.35, kForgetAfter = 3.0; // s
    static constexpr int kVotes = 3;

    bool covered = false;
    double seenAt = -1e9; // time of the last reading with enough samples
    int votes = 0;        // readings in a row against the decision

    // One reading: `nearCount` of `total` samples saw the world near enough to cover the truck. True when the decision
    // changed.
    bool Step(std::uint32_t nearCount, std::uint32_t total, double time) {
        const bool was = covered;
        if (total >= kMinSamples) {
            seenAt = time;
            const double share = static_cast<double>(nearCount) / total;
            const bool against = covered ? share < kOpenShare : share > kCoverShare;
            votes = against ? votes + 1 : 0;
            if (votes >= kVotes) {
                covered = !covered;
                votes = 0;
            }
        } else if (covered && time - seenAt > kForgetAfter) {
            covered = false;
            votes = 0;
        }
        return covered != was;
    }
};

} // namespace rr::sim
