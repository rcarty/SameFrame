#include "strict/values.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr uint32_t kAwkward[] = {
    0,          1,          2,          3,          5,          7,          31,
    32,         255,        256,        32767,      32768,      65535,      65536,
    0x00ffffff, 0x01000001, 0x55555555, 0x7ffffffe, 0x7fffffff, 0x80000001, 0x80000002,
    0xaaaaaaaa, 0xfffffff9, 0xfffffffe, 0xffffffff,
};

constexpr int kSmallestHalf = -24;  // as a power of two

}

uint32_t Random::next() {
    state_ = state_ * 6364136223846793005u + 1442695040888963407u;
    return static_cast<uint32_t>(state_ >> 32);
}

float Random::range(float low, float high) {
    const float unit = static_cast<float>(next() >> 8) / 16777216.0f;
    return low + (high - low) * unit;
}

std::vector<uint32_t> testIntegers(size_t count) {
    std::vector<uint32_t> values(count);
    Random random;
    for (size_t i = 0; i < count; ++i) {
        const bool awkward = i < sizeof(kAwkward) / sizeof(kAwkward[0]);
        // the shift mixes in small numbers too
        values[i] = awkward ? kAwkward[i] : random.next() >> (random.next() % 32);
    }
    return values;
}

float halfToFloat(uint32_t half) {
    const int exponent = static_cast<int>(half >> 10 & 31);
    const auto fraction = static_cast<float>(half & 1023);
    float size = 0.0f;
    if (exponent == 31) {
        size = fraction == 0.0f ? INFINITY : NAN;
    } else if (exponent == 0) {
        size = std::ldexp(fraction, kSmallestHalf);
    } else {
        size = std::ldexp(fraction + 1024.0f, exponent - 1 + kSmallestHalf);
    }
    return (half & 0x8000) != 0 ? -size : size;
}

uint32_t halfBelow(float value) {
    const uint32_t sign = std::signbit(value) ? 0x8000 : 0;
    // halves are in order of size, so search for the last one that isn't too big
    uint32_t low = 0;
    uint32_t high = 0x7c00;
    while (high - low > 1) {
        const uint32_t middle = (low + high) / 2;
        (halfToFloat(middle) <= std::fabs(value) ? low : high) = middle;
    }
    return sign | low;
}
