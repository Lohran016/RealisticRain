#include "game/city_hash.h"

#include <cstring>
#include <utility>

namespace rr::game {
namespace {

constexpr std::uint64_t k0 = 0xc3a5c85c97cb3127ull;
constexpr std::uint64_t k1 = 0xb492b66fbe98f273ull;
constexpr std::uint64_t k2 = 0x9ae16a3b2f90404full;
constexpr std::uint64_t k3 = 0xc949d7c7509e6557ull;

std::uint64_t Fetch64(const std::uint8_t* p) {
    std::uint64_t v;
    std::memcpy(&v, p, 8); // little-endian, as the game's x64 build reads it
    return v;
}

std::uint32_t Fetch32(const std::uint8_t* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::uint64_t Rotate(std::uint64_t v, int shift) { return shift == 0 ? v : ((v >> shift) | (v << (64 - shift))); }
std::uint64_t ShiftMix(std::uint64_t v) { return v ^ (v >> 47); }

std::uint64_t HashLen16(std::uint64_t u, std::uint64_t v) {
    constexpr std::uint64_t kMul = 0x9ddfea08eb382d69ull;
    std::uint64_t a = (u ^ v) * kMul;
    a ^= (a >> 47);
    std::uint64_t b = (v ^ a) * kMul;
    b ^= (b >> 47);
    return b * kMul;
}

std::uint64_t HashLen0to16(const std::uint8_t* s, std::size_t len) {
    if (len > 8) {
        const std::uint64_t a = Fetch64(s);
        const std::uint64_t b = Fetch64(s + len - 8);
        return HashLen16(a, Rotate(b + len, static_cast<int>(len))) ^ b;
    }
    if (len >= 4) {
        const std::uint64_t a = Fetch32(s);
        return HashLen16(len + (a << 3), Fetch32(s + len - 4));
    }
    if (len > 0) {
        const std::uint8_t a = s[0], b = s[len >> 1], c = s[len - 1];
        const std::uint32_t y = static_cast<std::uint32_t>(a) + (static_cast<std::uint32_t>(b) << 8);
        const std::uint32_t z = static_cast<std::uint32_t>(len) + (static_cast<std::uint32_t>(c) << 2);
        return ShiftMix(y * k2 ^ z * k3) * k2;
    }
    return k2;
}

std::uint64_t HashLen17to32(const std::uint8_t* s, std::size_t len) {
    const std::uint64_t a = Fetch64(s) * k1;
    const std::uint64_t b = Fetch64(s + 8);
    const std::uint64_t c = Fetch64(s + len - 8) * k2;
    const std::uint64_t d = Fetch64(s + len - 16) * k0;
    return HashLen16(Rotate(a - b, 43) + Rotate(c, 30) + d, a + Rotate(b ^ k3, 20) - c + len);
}

std::uint64_t HashLen33to64(const std::uint8_t* s, std::size_t len) {
    std::uint64_t z = Fetch64(s + 24);
    std::uint64_t a = Fetch64(s) + (len + Fetch64(s + len - 16)) * k0;
    std::uint64_t b = Rotate(a + z, 52);
    std::uint64_t c = Rotate(a, 37);
    a += Fetch64(s + 8);
    c += Rotate(a, 7);
    a += Fetch64(s + 16);
    const std::uint64_t vf = a + z;
    const std::uint64_t vs = b + Rotate(a, 31) + c;
    a = Fetch64(s + 16) + Fetch64(s + len - 32);
    z = Fetch64(s + len - 8);
    b = Rotate(a + z, 52);
    c = Rotate(a, 37);
    a += Fetch64(s + len - 24);
    c += Rotate(a, 7);
    a += Fetch64(s + len - 16);
    const std::uint64_t wf = a + z;
    const std::uint64_t ws = b + Rotate(a, 31) + c;
    const std::uint64_t r = ShiftMix((vf + ws) * k2 + (wf + vs) * k0);
    return ShiftMix(r * k0 + vs) * k2;
}

std::pair<std::uint64_t, std::uint64_t> WeakHashLen32WithSeeds(const std::uint8_t* s, std::uint64_t a, std::uint64_t b) {
    const std::uint64_t w = Fetch64(s), x = Fetch64(s + 8), y = Fetch64(s + 16), z = Fetch64(s + 24);
    a += w;
    b = Rotate(b + a + z, 21);
    const std::uint64_t c = a;
    a += x;
    a += y;
    b += Rotate(a, 44);
    return {a + z, b + c};
}

} // namespace

std::uint64_t CityHash64(const void* data, std::size_t size) {
    const auto* s = static_cast<const std::uint8_t*>(data);
    std::size_t len = size;
    if (len <= 16) return HashLen0to16(s, len);
    if (len <= 32) return HashLen17to32(s, len);
    if (len <= 64) return HashLen33to64(s, len);

    std::uint64_t x = Fetch64(s + len - 40);
    std::uint64_t y = Fetch64(s + len - 16) + Fetch64(s + len - 56);
    std::uint64_t z = HashLen16(Fetch64(s + len - 48) + len, Fetch64(s + len - 24));
    auto v = WeakHashLen32WithSeeds(s + len - 64, len, z);
    auto w = WeakHashLen32WithSeeds(s + len - 32, y + k1, x);
    x = x * k1 + Fetch64(s);
    len = (len - 1) & ~static_cast<std::size_t>(63);
    do {
        x = Rotate(x + y + v.first + Fetch64(s + 8), 37) * k1;
        y = Rotate(y + v.second + Fetch64(s + 48), 42) * k1;
        x ^= w.second;
        y += v.first + Fetch64(s + 40);
        z = Rotate(z + w.first, 33) * k1;
        v = WeakHashLen32WithSeeds(s, v.second * k1, x + w.first);
        w = WeakHashLen32WithSeeds(s + 32, z + w.second, y + Fetch64(s + 16));
        std::swap(z, x);
        s += 64;
        len -= 64;
    } while (len != 0);
    return HashLen16(HashLen16(v.first, w.first) + ShiftMix(y) * k1 + z, HashLen16(v.second, w.second) + x);
}

} // namespace rr::game
