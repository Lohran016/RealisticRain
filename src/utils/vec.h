#pragma once
// Double-precision CPU vector math for vehicle/world transforms.
//
// SCS conventions (scssdk_value.h): local space X right, Y up, Z backwards; world space X east, Y up,
// Z south. Euler angles are stored in "rotations" (1.0 = 360 deg) and applied roll -> pitch -> heading,
// exactly as the SDK's telemetry_position example does.

#include <cmath>

namespace rr {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;

struct Vec2 {
    double x = 0, y = 0;
    constexpr Vec2() = default;
    constexpr Vec2(double x_, double y_) : x(x_), y(y_) {}
    constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator*(double s) const { return {x * s, y * s}; }
    constexpr Vec2 operator/(double s) const { return {x / s, y / s}; }
    constexpr Vec2 operator-() const { return {-x, -y}; }
    Vec2& operator+=(Vec2 o) { x += o.x; y += o.y; return *this; }
    Vec2& operator-=(Vec2 o) { x -= o.x; y -= o.y; return *this; }
    Vec2& operator*=(double s) { x *= s; y *= s; return *this; }
};

struct Vec3 {
    double x = 0, y = 0, z = 0;
    constexpr Vec3() = default;
    constexpr Vec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}
    constexpr Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3 operator/(double s) const { return {x / s, y / s, z / s}; }
    constexpr Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3& operator+=(Vec3 o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(Vec3 o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3& operator*=(double s) { x *= s; y *= s; z *= s; return *this; }
};

constexpr Vec2 operator*(double s, Vec2 v) { return v * s; }
constexpr Vec3 operator*(double s, Vec3 v) { return v * s; }

inline double Dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline double Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double Length(Vec2 a) { return std::sqrt(Dot(a, a)); }
inline double Length(Vec3 a) { return std::sqrt(Dot(a, a)); }
inline Vec2 Normalize(Vec2 a, Vec2 fallback = {0, 0}) {
    const double l = Length(a);
    return l > 1e-12 ? a / l : fallback;
}
inline Vec3 Normalize(Vec3 a, Vec3 fallback = {0, 0, 0}) {
    const double l = Length(a);
    return l > 1e-12 ? a / l : fallback;
}
inline double Clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline double Saturate(double v) { return Clamp(v, 0.0, 1.0); }
inline double Lerp(double a, double b, double t) { return a + (b - a) * t; }
inline Vec2 Lerp(Vec2 a, Vec2 b, double t) { return a + (b - a) * t; }
inline Vec3 Lerp(Vec3 a, Vec3 b, double t) { return a + (b - a) * t; }
inline double SmoothStep(double e0, double e1, double x) {
    const double t = Saturate((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

// Orientation in SCS "rotations" units.
struct Euler {
    double heading = 0; // [0,1): 0 = forward/north, 0.25 = left/west (counter-clockwise seen from above)
    double pitch = 0;   // [-0.25,0.25]: positive = nose up
    double roll = 0;    // [-0.5,0.5]
};

// Local -> parent rotation (identical to the SDK telemetry_position example: roll, then pitch, then heading).
inline Vec3 Rotate(const Euler& e, Vec3 v) {
    const double h = e.heading * kTwoPi, p = e.pitch * kTwoPi, r = e.roll * kTwoPi;
    const double ch = std::cos(h), sh = std::sin(h), cp = std::cos(p), sp = std::sin(p), cr = std::cos(r), sr = std::sin(r);
    const double rx = v.x * cr - v.y * sr;
    const double ry = v.x * sr + v.y * cr;
    const double rz = v.z;
    const double px = rx;
    const double py = ry * cp - rz * sp;
    const double pz = ry * sp + rz * cp;
    return {px * ch + pz * sh, py, -px * sh + pz * ch};
}

// Parent -> local rotation (inverse of Rotate).
inline Vec3 RotateInverse(const Euler& e, Vec3 v) {
    const double h = e.heading * kTwoPi, p = e.pitch * kTwoPi, r = e.roll * kTwoPi;
    const double ch = std::cos(h), sh = std::sin(h), cp = std::cos(p), sp = std::sin(p), cr = std::cos(r), sr = std::sin(r);
    // inverse heading
    const double hx = v.x * ch - v.z * sh;
    const double hy = v.y;
    const double hz = v.x * sh + v.z * ch;
    // inverse pitch
    const double px = hx;
    const double py = hy * cp + hz * sp;
    const double pz = -hy * sp + hz * cp;
    // inverse roll
    return {px * cr + py * sr, -px * sr + py * cr, pz};
}

} // namespace rr
