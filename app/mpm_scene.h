#pragma once

#include <cstdint>
#include <vector>

// matches StartParticle in mpm_common.slang, with positions in grid cells
struct MpmStart {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32_t color = 0;  // RGBA, red in the low byte
};

// a solid marble knot, with this many particles on its surface and more inside
std::vector<MpmStart> makeMarbleKnot(uint32_t surfaceCount);
