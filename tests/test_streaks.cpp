#include "test_framework.h"

#include "common/streaks.hlsli"

using namespace rr;
using hlsl::BladeDefect;
using hlsl::float4;

namespace {

constexpr int kBladeSites = 135; // a 0.54 m blade in 4 mm sites (DAF XF, measured on the game's blades)

// The lines one blade leaves on one pass: sites with a defect that shows going this way.
int LinesOnPass(std::uint32_t arm, std::uint32_t stroke, std::uint32_t dir, float wear, std::uint32_t truck) {
    int n = 0;
    for (int c = 0; c < kBladeSites; ++c) n += hlsl::StreakDefectAt(arm, c, stroke, dir, wear, truck).kind > 0.0f ? 1 : 0;
    return n;
}

} // namespace

RR_TEST(Streaks_WipeRecordPacking) {
    const std::uint32_t p = hlsl::PackWipe(3u, 1u, 300u, 0.6f, 1500u);
    RR_CHECK((p & hlsl::kWipeValid) != 0u);
    RR_CHECK((p & hlsl::kWipeCrossed) == 0u);
    RR_CHECK_EQ(hlsl::WipeArm(p), 3u);
    RR_CHECK_EQ(hlsl::WipeDir(p), 1u);
    RR_CHECK_EQ(hlsl::WipeStroke(p), 300u & 255u);
    RR_CHECK_NEAR(hlsl::WipeWater(p), 0.6, 0.5 / 255.0);
    RR_CHECK_EQ(hlsl::WipeSeed(p), 1500u & 1023u);
    const std::uint32_t q = hlsl::PackWipe(0u, 0u, 0u, 2.0f, 0u);
    RR_CHECK_EQ(hlsl::WipeDir(q), 0u);
    RR_CHECK_NEAR(hlsl::WipeWater(q), 1.0, 1e-6);
}

RR_TEST(Streaks_SameBladeSameLines) {
    for (std::uint32_t truck = 1; truck < 20; ++truck)
        for (int c = 0; c < kBladeSites; ++c) {
            const BladeDefect a = hlsl::StreakDefectAt(1u, c, 7u, 1u, 0.5f, truck);
            const BladeDefect b = hlsl::StreakDefectAt(1u, c, 7u, 1u, 0.5f, truck);
            RR_CHECK(a.kind == b.kind && a.s == b.s && a.width == b.width && a.depth == b.depth);
        }
}

// More wear adds nicks and never moves one: each nick at a lower wear is the same nick at a higher one.
RR_TEST(Streaks_WearOnlyAddsNicks) {
    const float wears[] = {0.1f, 0.25f, 0.5f, 0.75f, 1.0f};
    int nicks = 0, kept = 0;
    for (std::uint32_t truck = 1; truck <= 60; ++truck)
        for (std::uint32_t arm = 0; arm < 2; ++arm)
            for (int c = 0; c < kBladeSites; ++c)
                for (std::uint32_t dir = 0; dir < 2; ++dir)
                    for (int w = 0; w + 1 < 5; ++w) {
                        const BladeDefect lo = hlsl::StreakDefectAt(arm, c, 3u, dir, wears[w], truck);
                        if (lo.kind != 1.0f) continue;
                        ++nicks;
                        const BladeDefect hi = hlsl::StreakDefectAt(arm, c, 3u, dir, wears[w + 1], truck);
                        kept += hi.kind == 1.0f && hi.s == lo.s && hi.width == lo.width && hi.depth == lo.depth ? 1 : 0;
                    }
    RR_CHECK(nicks > 100);
    RR_CHECK_EQ(kept, nicks);
}

// A new blade leaves almost nothing, a used one (the default wear) 3 to 6 lines per pass, a worn one many more.
RR_TEST(Streaks_LinesPerPassFollowWear) {
    double newBlade = 0.0, used = 0.0, worn = 0.0;
    int passes = 0;
    for (std::uint32_t truck = 1; truck <= 200; ++truck)
        for (std::uint32_t stroke = 0; stroke < 4; ++stroke) {
            newBlade += LinesOnPass(0u, stroke, stroke & 1u, 0.0f, truck);
            used += LinesOnPass(0u, stroke, stroke & 1u, 0.5f, truck);
            worn += LinesOnPass(0u, stroke, stroke & 1u, 1.0f, truck);
            ++passes;
        }
    newBlade /= passes;
    used /= passes;
    worn /= passes;
    RR_CHECK_RANGE(newBlade, 0.0, 1.0);
    RR_CHECK_RANGE(used, 3.0, 6.0);
    RR_CHECK(worn > 2.0 * used);
}

// Nicks repeat on every pass the same way; some show one way only (rubber set to one side); grit comes and goes.
RR_TEST(Streaks_NicksRepeatGritMoves) {
    int nickPasses = 0, nickRepeats = 0, oneWay = 0, bothWays = 0;
    int gritSites = 0, gritNext = 0, gritLater = 0;
    for (std::uint32_t truck = 1; truck <= 200; ++truck)
        for (int c = 0; c < kBladeSites; ++c) {
            const BladeDefect up = hlsl::StreakDefectAt(0u, c, 10u, 1u, 0.5f, truck);
            const BladeDefect down = hlsl::StreakDefectAt(0u, c, 11u, 0u, 0.5f, truck);
            if (up.kind == 1.0f) {
                ++nickPasses;
                const BladeDefect again = hlsl::StreakDefectAt(0u, c, 12u, 1u, 0.5f, truck);
                nickRepeats += again.kind == 1.0f && again.s == up.s ? 1 : 0;
            }
            if ((up.kind == 1.0f) != (down.kind == 1.0f)) ++oneWay;
            if (up.kind == 1.0f && down.kind == 1.0f) ++bothWays;
            if (up.kind == 2.0f) {
                ++gritSites;
                gritNext += hlsl::StreakDefectAt(0u, c, 11u, 0u, 0.5f, truck).kind == 2.0f ? 1 : 0;
                gritLater += hlsl::StreakDefectAt(0u, c, 30u, 0u, 0.5f, truck).kind == 2.0f ? 1 : 0;
            }
        }
    RR_CHECK(nickPasses > 100);
    RR_CHECK_EQ(nickRepeats, nickPasses);
    RR_CHECK(oneWay > 0 && bothWays > 0);
    RR_CHECK(gritSites > 100);
    RR_CHECK(static_cast<double>(gritNext) / gritSites > 0.4); // a grain stays 2 to 6 strokes
    RR_CHECK(static_cast<double>(gritLater) / gritSites <= 0.3);
}

RR_TEST(Streaks_StrokeCount) {
    float4 st(0.0f, 0.0f, 0.0f, 0.0f);
    st = hlsl::CountStroke(st, 0.02f); // the first stroke
    RR_CHECK_EQ(st.x, 0.0f);
    RR_CHECK_EQ(st.y, 1.0f);
    st = hlsl::CountStroke(st, 0.03f);
    st = hlsl::CountStroke(st, 0.0f); // standing at the reversal: no stroke
    RR_CHECK_EQ(st.x, 0.0f);
    st = hlsl::CountStroke(st, -0.02f);
    RR_CHECK_EQ(st.x, 1.0f);
    RR_CHECK_EQ(st.y, -1.0f);
    st = hlsl::CountStroke(st, -0.02f);
    st = hlsl::CountStroke(st, 0.01f);
    RR_CHECK_EQ(st.x, 2.0f);
    st = hlsl::CountStroke(st, 5e-5f); // noise below a step
    RR_CHECK_EQ(st.x, 2.0f);
}

// A damp glass floods only the deep defects; the bow wave fills them all.
RR_TEST(Streaks_WaterAtTheEdge) {
    RR_CHECK_EQ(hlsl::WaterAhead(0.0f, 0.0f), 0.0f);
    RR_CHECK(hlsl::WaterAhead(1.0f, 0.0f) < hlsl::WaterAhead(6.0f, 0.0f));
    RR_CHECK(hlsl::WaterAhead(1.0f, 0.5f) > 0.85f);
    RR_CHECK(hlsl::WaterAhead(100.0f, 10.0f) <= 1.0f);
    BladeDefect shallow{0.1f, 3e-4f, 0.35f, 1.0f}, deep{0.1f, 3e-4f, 0.95f, 1.0f}, none{0.1f, 3e-4f, 0.95f, 0.0f};
    const float damp = hlsl::WaterAhead(0.15f, 0.0f); // a glass a drizzle barely wets, the rubber dry
    RR_CHECK_EQ(hlsl::StreakStrength(shallow, damp), 0.0f);
    RR_CHECK(hlsl::StreakStrength(deep, damp) > 0.0f);
    RR_CHECK(hlsl::StreakStrength(shallow, 1.0f) > hlsl::StreakStrength(shallow, damp));
    RR_CHECK_EQ(hlsl::StreakStrength(none, 1.0f), 0.0f);
}
