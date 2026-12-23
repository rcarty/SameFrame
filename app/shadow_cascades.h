#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "camera.h"
#include "maths.h"

constexpr size_t kCascades = 3;
constexpr uint32_t kShadowSize = 2048;

struct Cascade {
    sameframe::Mat4 clipFromWorld;  // nearest the light is 1, furthest is 0
    float texel = 0.0f;             // the size of one in the world
};

struct SceneSphere {
    sameframe::Vec3 center;
    float radius = 1.0f;
};

// each one covers more of the view than the last, and light points towards the light
std::array<Cascade, kCascades> fitCascades(const sameframe::Camera& camera, float aspect,
                                           sameframe::Vec3 light, const SceneSphere& scene);
