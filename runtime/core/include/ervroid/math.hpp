#pragma once
// Minimal 3D math for the runtime: vectors, unit quaternions, rigid transforms with uniform scale.
#include <cmath>
#include <algorithm>

namespace ervroid {

struct Vec3 {
    float x = 0, y = 0, z = 0;
    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
};

inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(const Vec3& v) { return std::sqrt(dot(v, v)); }
inline Vec3 normalize(const Vec3& v, const Vec3& fallback = {0, 1, 0}) {
    float l = length(v);
    return l > 1e-8f ? v / l : fallback;
}
inline Vec3 lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
    constexpr Quat() = default;
    constexpr Quat(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}

    static Quat axisAngle(const Vec3& axis, float angle) {
        Vec3 a = normalize(axis);
        float s = std::sin(angle * 0.5f);
        return {a.x * s, a.y * s, a.z * s, std::cos(angle * 0.5f)};
    }
    // Shortest rotation taking unit vector `from` onto unit vector `to`.
    static Quat fromTo(const Vec3& from, const Vec3& to) {
        float d = dot(from, to);
        if (d < -0.999999f) {
            Vec3 axis = cross({1, 0, 0}, from);
            if (length(axis) < 1e-6f) axis = cross({0, 1, 0}, from);
            return axisAngle(axis, 3.14159265358979f);
        }
        Vec3 c = cross(from, to);
        Quat q{c.x, c.y, c.z, 1.0f + d};
        return q.normalized();
    }
    // Rotation whose +Y axis is `primary` and whose +Z axis is as close as possible to `secondary`.
    static Quat fromBasis(const Vec3& primary, const Vec3& secondary);

    Quat operator*(const Quat& b) const {
        return {w * b.x + x * b.w + y * b.z - z * b.y,
                w * b.y - x * b.z + y * b.w + z * b.x,
                w * b.z + x * b.y - y * b.x + z * b.w,
                w * b.w - x * b.x - y * b.y - z * b.z};
    }
    Vec3 operator*(const Vec3& v) const {
        Vec3 u{x, y, z};
        Vec3 t = cross(u, v) * 2.0f;
        return v + t * w + cross(u, t);
    }
    Quat conjugate() const { return {-x, -y, -z, w}; }
    Quat inverse() const { return conjugate(); }  // unit quaternions only
    Quat normalized() const {
        float l = std::sqrt(x * x + y * y + z * z + w * w);
        return l > 1e-12f ? Quat{x / l, y / l, z / l, w / l} : Quat{};
    }
};

inline float dot(const Quat& a, const Quat& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

inline Quat nlerp(const Quat& a, Quat b, float t) {
    if (dot(a, b) < 0) b = {-b.x, -b.y, -b.z, -b.w};
    return Quat{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t}.normalized();
}

// Angle between two rotations, radians.
inline float angleBetween(const Quat& a, const Quat& b) {
    float d = std::fabs(dot(a, b));
    return 2.0f * std::acos(std::min(1.0f, d));
}

inline Quat Quat::fromBasis(const Vec3& primary, const Vec3& secondary) {
    Vec3 y = normalize(primary);
    Vec3 z = secondary - y * dot(secondary, y);
    if (length(z) < 1e-5f) z = std::fabs(y.y) < 0.9f ? cross(Vec3{0, 1, 0}, y) : cross(Vec3{1, 0, 0}, y);
    z = normalize(z);
    Vec3 x = cross(y, z);
    // rotation matrix columns x, y, z -> quaternion
    float m00 = x.x, m01 = y.x, m02 = z.x;
    float m10 = x.y, m11 = y.y, m12 = z.y;
    float m20 = x.z, m21 = y.z, m22 = z.z;
    float tr = m00 + m11 + m22;
    Quat q;
    if (tr > 0) {
        float s = std::sqrt(tr + 1.0f) * 2;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.0f + m00 - m11 - m22) * 2;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        float s = std::sqrt(1.0f + m11 - m00 - m22) * 2;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        float s = std::sqrt(1.0f + m22 - m00 - m11) * 2;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    return q.normalized();
}

// Rigid transform with uniform scale. Uniform only: the mod never applies non-uniform scale to bones.
struct Transform {
    Vec3 t;
    Quat r;
    float s = 1.0f;

    Transform operator*(const Transform& c) const {  // parent * child
        return {t + r * (c.t * s), r * c.r, s * c.s};
    }
    Vec3 apply(const Vec3& p) const { return t + r * (p * s); }
    Transform inverse() const {
        Quat ri = r.inverse();
        float si = 1.0f / s;
        return {ri * (-t) * si, ri, si};
    }
};

// Column-major 4x4 (D3D/HLSL-friendly when transposed on upload; FLVER skinning expects row-major).
struct Mat4 {
    float m[16];
    static Mat4 fromTransform(const Transform& x) {
        const Quat& q = x.r;
        float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
        float s = x.s;
        return Mat4{{(1 - 2 * (yy + zz)) * s, 2 * (xy + wz) * s, 2 * (xz - wy) * s, 0,
                     2 * (xy - wz) * s, (1 - 2 * (xx + zz)) * s, 2 * (yz + wx) * s, 0,
                     2 * (xz + wy) * s, 2 * (yz - wx) * s, (1 - 2 * (xx + yy)) * s, 0,
                     x.t.x, x.t.y, x.t.z, 1}};
    }
};

}  // namespace ervroid
