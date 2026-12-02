#ifndef RR_RANDOM_HLSLI
#define RR_RANDOM_HLSLI
// Stateless hashing / random helpers identical on GPU and CPU (bit-exact integer math).
#include "common/compat.hlsli"

RR_NAMESPACE_BEGIN

// PCG-based integer hash (Jarzynski & Olano, "Hash Functions for GPU Rendering", JCGT 2020).
RR_FN uint rr_hash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

RR_FN uint rr_hash2(uint a, uint b) { return rr_hash(a ^ rr_hash(b + 0x9E3779B9u)); }
RR_FN uint rr_hash3(uint a, uint b, uint c) { return rr_hash(a ^ rr_hash(b ^ rr_hash(c + 0x7F4A7C15u))); }

// Uniform float in [0, 1) from the top 24 bits.
RR_FN float rr_unorm(uint h) { return float(h >> 8u) * (1.0f / 16777216.0f); }

// Advances a 32-bit seed and returns a uniform float in [0, 1).
RR_FN float rr_next(RR_INOUT(uint) seed) {
    seed = rr_hash(seed);
    return rr_unorm(seed);
}

RR_NAMESPACE_END

#endif
