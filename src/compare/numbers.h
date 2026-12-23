#pragma once

#include <cstdint>

namespace sameframe {

// passes if either limit is met, and the default means exact
struct Tolerance {
    uint32_t ulps = 0;  // steps between neighbouring floats
    float absolute = 0.0f;
};

constexpr uint32_t kNeverClose = UINT32_MAX;

// NaN only matches NaN, infinity only matches itself, and -0 matches +0
uint32_t ulpDistance(float a, float b);
bool matches(float a, float b, const Tolerance& tolerance = {});

}
