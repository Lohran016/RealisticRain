#pragma once
// How far the windshield's simulated rectangle reaches past the engine's own pane (2026-11-15; RainSystem::Impl::ReadGlassMargins,
// shaders/composite.hlsl). With the windshield's water on the flat of its pane (composite.hlsl FlatWater) a pixel shows the water of
// the point where its view ray meets the pane's plane, and where the game's rectangle ends before the glass does - the top of the
// MAN TGX Euro 6's and the Scania Streamline's windshields, the far end of the Mercedes New Actros's seen from the driver's seat -
// that point lies past the rectangle: no water there (session e368: 1 to 3 % of those windshields' glass dry; the user, watching:
// "faltando um pedacinho ... na parte de cima"). The game's own drops end there as well; another rain mod measures how far its glass goes on and
// lays its water that far (the design notes, section 12: grow-only, in steps, capped). So here: the composite counts
// the windshield's own glass pixels by how far their point lies past the rectangle's sides, top and bottom (2.5 cm bins), and the
// rectangle grows by the same margin on both sides and at its top - its bottom centre, and with it every pane coordinate, stays.
// Plain arithmetic, tested in tests/test_glass_margins.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rr::sim {

// One read-back of the composite's counts (the layout of the buffer it writes: shaders/composite.hlsl kMargin*).
struct MarginCounts {
    static constexpr int kSide = 24, kTop = 16, kBottom = 8; // bins
    static constexpr double kBin = 0.025;                    // m a bin
    std::uint32_t total = 0;       // the windshield's own glass pixels counted (one in four)
    std::uint32_t side[kSide] = {}; // ... whose point lies this far past either side of the rectangle (the last bin: and beyond)
    std::uint32_t top[kTop] = {};
    std::uint32_t bottom[kBottom] = {}; // (told in the log only: the rectangle's bottom stays, the composite carries its water down)
};
static_assert(sizeof(MarginCounts) == 4 * (1 + MarginCounts::kSide + MarginCounts::kTop + MarginCounts::kBottom), "49 words, as the composite writes them");

class GlassMargins {
public:
    static constexpr double kStep = 0.05;     // m: a margin grows in steps of this
    static constexpr double kSlack = 0.01;    // m past the farthest glass counted
    static constexpr double kSideMost = 0.45; // m (another rain mod's own limits)
    static constexpr double kTopMost = 0.25;
    // A bin counts when it holds this share of the glass counted, and this many pixels at least: a few pixels of a silhouette
    // or of a frame taken in the middle of a turn of the head grow nothing.
    static constexpr double kShare = 3e-4;
    static constexpr std::uint32_t kLeast = 12;
    static constexpr int kFrames = 6;                 // read-backs in one estimate
    static constexpr std::uint32_t kEnough = 20000;   // ... and glass pixels counted in them at least (the windshield in view)
    static constexpr int kAgree = 2;                  // estimates in a row asking for more before it grows (the smaller ask is taken)

    void Reset() { *this = GlassMargins{}; }
    double Side() const { return side_; }
    double Top() const { return top_; }
    double BottomSeen() const { return bottomSeen_; } // m of glass seen below the rectangle (the farthest, for the log)
    int Generation() const { return generation_; }    // counts taken with other margins than these are another generation's: dropped

    // One read-back taken with the margins in force. sideRoom, topRoom: how far the margins may go for this pane (its simulation's
    // grids, and kSideMost/kTopMost). True when a margin grew.
    bool Add(const MarginCounts& c, double sideRoom, double topRoom) {
        sum_.total += c.total;
        for (int i = 0; i < MarginCounts::kSide; ++i) sum_.side[i] += c.side[i];
        for (int i = 0; i < MarginCounts::kTop; ++i) sum_.top[i] += c.top[i];
        for (int i = 0; i < MarginCounts::kBottom; ++i) sum_.bottom[i] += c.bottom[i];
        if (++frames_ < kFrames) return false;
        const MarginCounts s = sum_;
        sum_ = MarginCounts{};
        frames_ = 0;
        if (s.total < kEnough) return false; // (the windshield barely in view: no telling)
        const double needSide = Need(s.side, MarginCounts::kSide, s.total), needTop = Need(s.top, MarginCounts::kTop, s.total);
        bottomSeen_ = std::max(bottomSeen_, Need(s.bottom, MarginCounts::kBottom, s.total));
        const bool asks = (needSide > 0.0 && side_ < Limit(sideRoom, kSideMost) - 1e-9) || (needTop > 0.0 && top_ < Limit(topRoom, kTopMost) - 1e-9);
        if (!asks) {
            agree_ = 0;
            return false;
        }
        askSide_ = agree_ == 0 ? needSide : std::min(askSide_, needSide);
        askTop_ = agree_ == 0 ? needTop : std::min(askTop_, needTop);
        if (++agree_ < kAgree) return false;
        agree_ = 0;
        const double side = Grown(side_, askSide_, Limit(sideRoom, kSideMost)), top = Grown(top_, askTop_, Limit(topRoom, kTopMost));
        if (side <= side_ + 1e-9 && top <= top_ + 1e-9) return false;
        side_ = side;
        top_ = top;
        ++generation_;
        return true;
    }

    // How far past the rectangle the farthest bin that counts lies (m; 0: none).
    static double Need(const std::uint32_t* bins, int n, std::uint32_t total) {
        const double least = std::max(static_cast<double>(kLeast), kShare * static_cast<double>(total));
        for (int i = n - 1; i >= 0; --i)
            if (static_cast<double>(bins[i]) >= least) return (i + 1) * MarginCounts::kBin;
        return 0.0;
    }

private:
    static double Limit(double room, double most) { return std::max(0.0, std::floor((std::min(room, most) + 1e-9) / kStep) * kStep); }
    // The margin grown to hold `need` more (never smaller, whole steps, `limit` at most).
    static double Grown(double now, double need, double limit) {
        if (need <= 0.0) return now;
        return std::max(now, std::min(limit, std::ceil((now + need + kSlack - 1e-9) / kStep) * kStep));
    }

    double side_ = 0.0, top_ = 0.0, bottomSeen_ = 0.0;
    double askSide_ = 0.0, askTop_ = 0.0;
    MarginCounts sum_;
    int frames_ = 0, agree_ = 0, generation_ = 0;
};

} // namespace rr::sim
