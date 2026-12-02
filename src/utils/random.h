#pragma once
// CPU random number generation: PCG32 generator, Poisson sampling, seeds.

#include <cmath>
#include <cstdint>

namespace rr {

// PCG32 (O'Neill 2014), XSH-RR variant. Small, fast, statistically solid, reproducible across runs.
class Pcg32 {
public:
    explicit Pcg32(std::uint64_t seed = 0x853c49e6748fea9bULL, std::uint64_t stream = 0xda3e39cb94b95bdbULL) { Seed(seed, stream); }

    void Seed(std::uint64_t seed, std::uint64_t stream = 0xda3e39cb94b95bdbULL) {
        state_ = 0;
        inc_ = (stream << 1u) | 1u;
        NextU32();
        state_ += seed;
        NextU32();
    }

    std::uint32_t NextU32() {
        const std::uint64_t old = state_;
        state_ = old * 6364136223846793005ULL + inc_;
        const auto xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
        const auto rot = static_cast<std::uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((~rot + 1u) & 31u));
    }

    // Uniform in [0, 1) with 53 bits of precision.
    double NextDouble01() {
        const std::uint64_t hi = NextU32() >> 6; // 26 bits
        const std::uint64_t lo = NextU32() >> 5; // 27 bits
        return static_cast<double>((hi << 27) | lo) * (1.0 / 9007199254740992.0);
    }
    float NextFloat() { return static_cast<float>(NextU32() >> 8) * (1.0f / 16777216.0f); }
    double Uniform(double lo, double hi) { return lo + (hi - lo) * NextDouble01(); }
    // Standard normal via Box-Muller.
    double Normal() {
        double u1 = NextDouble01();
        if (u1 < 1e-300) u1 = 1e-300;
        const double u2 = NextDouble01();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
    }

private:
    std::uint64_t state_ = 0;
    std::uint64_t inc_ = 1;
};

// Poisson-distributed count with mean `lambda`. Exact (Knuth) for small means, PTRS-free normal
// approximation with continuity correction for large means (lambda > 30), which is plenty for spawning.
inline std::uint32_t SamplePoisson(double lambda, Pcg32& rng) {
    if (!(lambda > 0.0)) return 0;
    if (lambda < 30.0) {
        const double limit = std::exp(-lambda);
        double p = 1.0;
        std::uint32_t k = 0;
        do {
            ++k;
            p *= rng.NextDouble01();
        } while (p > limit);
        return k - 1;
    }
    const double v = lambda + std::sqrt(lambda) * rng.Normal() + 0.5;
    return v <= 0.0 ? 0u : static_cast<std::uint32_t>(v);
}

} // namespace rr
