#pragma once

#define HANDMADE_MATH_USE_RADIANS
#include <HandmadeMath/HandmadeMath.h>

#include <algorithm>

// right-handed, Y up, metres, radians, column-major
namespace sameframe {

using Vec2 = HMM_Vec2;
using Vec3 = HMM_Vec3;
using Vec4 = HMM_Vec4;
using Mat4 = HMM_Mat4;
using Quat = HMM_Quat;

constexpr float kPi = 3.14159265358979f;

constexpr float radians(float degrees) { return degrees * (kPi / 180.0f); }

constexpr float mix(float a, float b, float t) { return a + (b - a) * t; }

inline float smoothstep(float low, float high, float x) {
    const float t = std::clamp((x - low) / (high - low), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline Vec2 vec2(float x, float y) { return HMM_V2(x, y); }
inline Vec3 vec3(float x, float y, float z) { return HMM_V3(x, y, z); }
inline Vec4 vec4(Vec3 v, float w) { return HMM_V4V(v, w); }
inline Quat quat(float x, float y, float z, float w) { return HMM_Q(x, y, z, w); }

inline float dot(Vec3 a, Vec3 b) { return HMM_DotV3(a, b); }
inline Vec3 cross(Vec3 a, Vec3 b) { return HMM_Cross(a, b); }
inline float length(Vec3 v) { return HMM_LenV3(v); }
inline float length(Quat q) { return HMM_SqrtF(HMM_DotQ(q, q)); }
inline Vec3 normalize(Vec3 v) { return HMM_NormV3(v); }

inline Quat conjugate(Quat q) { return HMM_Q(-q.X, -q.Y, -q.Z, q.W); }
inline Quat axisAngle(Vec3 axis, float angle) { return HMM_QFromAxisAngle_RH(axis, angle); }
inline Vec3 rotate(Quat q, Vec3 v) { return HMM_RotateV3Q(v, q); }

inline Mat4 translation(Vec3 v) { return HMM_Translate(v); }
inline Mat4 toMat4(Quat q) { return HMM_QToM4(q); }

// near is 1, infinity is 0
inline Mat4 perspectiveReversedZ(float fovY, float aspect, float nearPlane) {
    const float scale = 1.0f / HMM_TanF(fovY * 0.5f);
    Mat4 m = HMM_M4();
    m.Elements[0][0] = scale / aspect;
    m.Elements[1][1] = scale;
    m.Elements[2][3] = -1.0f;
    m.Elements[3][2] = nearPlane;
    return m;
}

}
