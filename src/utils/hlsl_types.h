#pragma once
// HLSL-style vector types and intrinsics for C++.
// Shared headers under shaders/common/*.hlsli are compiled both by fxc (GPU) and by the C++ compiler
// (CPU reference + unit tests). This file supplies the subset of HLSL they use, with HLSL semantics
// (component-wise operators, saturate, lerp, smoothstep, frac...).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace rr::hlsl {

using uint = std::uint32_t;

struct float2 {
    float x = 0, y = 0;
    constexpr float2() = default;
    constexpr float2(float s) : x(s), y(s) {}
    constexpr float2(float x_, float y_) : x(x_), y(y_) {}
};
struct float3 {
    float x = 0, y = 0, z = 0;
    constexpr float3() = default;
    constexpr float3(float s) : x(s), y(s), z(s) {}
    constexpr float3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    constexpr float3(float2 v, float z_) : x(v.x), y(v.y), z(z_) {}
    constexpr float2 xy() const { return {x, y}; }
};
struct float4 {
    float x = 0, y = 0, z = 0, w = 0;
    constexpr float4() = default;
    constexpr float4(float s) : x(s), y(s), z(s), w(s) {}
    constexpr float4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    constexpr float4(float3 v, float w_) : x(v.x), y(v.y), z(v.z), w(w_) {}
    constexpr float3 xyz() const { return {x, y, z}; }
    constexpr float2 xy() const { return {x, y}; }
};
struct uint2 {
    uint x = 0, y = 0;
};
struct uint4 {
    uint x = 0, y = 0, z = 0, w = 0;
};
struct int4 {
    std::int32_t x = 0, y = 0, z = 0, w = 0;
};

#define RR_VEC_OPS(T, ...)                                                                                        \
    constexpr T operator+(T a, T b) { return T{__VA_ARGS__(+)}; }                                                \
    constexpr T operator-(T a, T b) { return T{__VA_ARGS__(-)}; }                                                \
    constexpr T operator*(T a, T b) { return T{__VA_ARGS__(*)}; }                                                \
    constexpr T operator/(T a, T b) { return T{__VA_ARGS__(/)}; }                                                \
    constexpr T operator*(T a, float s) { return a * T(s); }                                                     \
    constexpr T operator*(float s, T a) { return T(s) * a; }                                                     \
    constexpr T operator/(T a, float s) { return a / T(s); }                                                     \
    constexpr T operator+(T a, float s) { return a + T(s); }                                                     \
    constexpr T operator-(T a, float s) { return a - T(s); }                                                     \
    constexpr T& operator+=(T& a, T b) { return a = a + b; }                                                     \
    constexpr T& operator-=(T& a, T b) { return a = a - b; }                                                     \
    constexpr T& operator*=(T& a, T b) { return a = a * b; }                                                     \
    constexpr T& operator*=(T& a, float s) { return a = a * s; }                                                 \
    constexpr T& operator/=(T& a, float s) { return a = a / s; }

#define RR_OP2(op) a.x op b.x, a.y op b.y
#define RR_OP3(op) a.x op b.x, a.y op b.y, a.z op b.z
#define RR_OP4(op) a.x op b.x, a.y op b.y, a.z op b.z, a.w op b.w
RR_VEC_OPS(float2, RR_OP2)
RR_VEC_OPS(float3, RR_OP3)
RR_VEC_OPS(float4, RR_OP4)
#undef RR_OP2
#undef RR_OP3
#undef RR_OP4
#undef RR_VEC_OPS

constexpr float2 operator-(float2 a) { return {-a.x, -a.y}; }
constexpr float3 operator-(float3 a) { return {-a.x, -a.y, -a.z}; }

inline float dot(float2 a, float2 b) { return a.x * b.x + a.y * b.y; }
inline float dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float3 cross(float3 a, float3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(float2 a) { return std::sqrt(dot(a, a)); }
inline float length(float3 a) { return std::sqrt(dot(a, a)); }
inline float2 normalize(float2 a) { return a / length(a); }
inline float3 normalize(float3 a) { return a / length(a); }

inline float saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float clamp(float v, float lo, float hi) { return std::clamp(v, lo, hi); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float2 lerp(float2 a, float2 b, float t) { return a + (b - a) * t; }
inline float3 lerp(float3 a, float3 b, float t) { return a + (b - a) * t; }
inline float smoothstep(float e0, float e1, float x) {
    const float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}
inline float step(float edge, float x) { return x >= edge ? 1.0f : 0.0f; }
inline float frac(float v) { return v - std::floor(v); }
inline float sign(float v) { return v > 0.0f ? 1.0f : (v < 0.0f ? -1.0f : 0.0f); }
inline float rcp(float v) { return 1.0f / v; }
inline float rsqrt(float v) { return 1.0f / std::sqrt(v); }
inline float2 abs(float2 a) { return {std::fabs(a.x), std::fabs(a.y)}; }
inline float2 max(float2 a, float2 b) { return {std::max(a.x, b.x), std::max(a.y, b.y)}; }
inline float2 min(float2 a, float2 b) { return {std::min(a.x, b.x), std::min(a.y, b.y)}; }
inline float2 floor(float2 a) { return {std::floor(a.x), std::floor(a.y)}; }
inline float2 frac(float2 a) { return {frac(a.x), frac(a.y)}; }
using std::abs;
using std::ceil;
using std::cos;
using std::exp;
using std::floor;
using std::log;
using std::max;
using std::min;
using std::pow;
using std::sin;
using std::sqrt;
using std::tan;
using std::atan2;
using std::asin;
inline float mad(float a, float b, float c) { return a * b + c; }
inline uint asuint(float f) { uint u; static_assert(sizeof(u) == sizeof(f)); std::memcpy(&u, &f, sizeof(u)); return u; }
inline float asfloat(uint u) { float f; std::memcpy(&f, &u, sizeof(f)); return f; }
inline float cbrt_pos(float v) { return std::cbrt(v); }

} // namespace rr::hlsl
