#pragma once

#include <cstdint>

#include "camera.h"
#include "maths.h"

// matches View in gpu_culling.slang
struct CullingView {
    sameframe::Mat4 clipFromWorld;
    sameframe::Vec4 rows[3];
    sameframe::Vec4 eye;
    float sides[4] = {};
    float projection[4] = {};
};

CullingView cullingView(const sameframe::Camera& camera, uint32_t width, uint32_t height,
                        float seconds);
