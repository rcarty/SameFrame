#pragma once

#include <cstdint>
#include <vector>

// matches StartParticle in mpm_common.slang, with positions in grid cells
struct MpmStart {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32_t color = 0;        // RGBA, red in the low byte
    float covariance[6] = {};  // of its Gaussian: xx, xy, xz, yy, yz, zz
    uint32_t splatColor = 0;   // with the light baked in, and opacity
    uint32_t unused = 0;
};
static_assert(sizeof(MpmStart) == 48, "must match the shader");

// a solid marble knot, with this many particles on its surface and more inside
std::vector<MpmStart> makeMarbleKnot(uint32_t surfaceCount);
