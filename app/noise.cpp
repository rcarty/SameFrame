#include "noise.h"

#include <cmath>

namespace sameframe {

uint32_t hash(uint32_t x, uint32_t y, uint32_t z) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h = (h ^ h >> 12) * 0x297a2d39u;
    return h ^ h >> 15;
}

float random(uint32_t x, uint32_t y, uint32_t z) {
    return static_cast<float>(hash(x, y, z) >> 8) / 16777216.0f;
}

float noise(Vec3 p, uint32_t seed) {
    int cell[3] = {};
    float t[3] = {};
    for (int i = 0; i < 3; ++i) {
        const float low = std::floor(p.Elements[i]);
        cell[i] = static_cast<int>(low);
        t[i] = smoothstep(0.0f, 1.0f, p.Elements[i] - low);
    }
    const auto edge = [&](int dy, int dz) {
        const auto y = static_cast<uint32_t>(cell[1] + dy);
        const auto z = static_cast<uint32_t>(cell[2] + dz) + seed * 101;
        return mix(random(static_cast<uint32_t>(cell[0]), y, z),
                   random(static_cast<uint32_t>(cell[0] + 1), y, z), t[0]);
    };
    return mix(mix(edge(0, 0), edge(1, 0), t[1]), mix(edge(0, 1), edge(1, 1), t[1]), t[2]);
}

}
