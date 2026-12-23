#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// the same numbers on every machine
class Random {
public:
    uint32_t next();
    float range(float low, float high);

private:
    uint64_t state_ = 1;
};

// awkward ones first, then random ones
std::vector<uint32_t> testIntegers(size_t count);

float halfToFloat(uint32_t half);
uint32_t halfBelow(float value);  // the nearest half towards zero, for up to 65504
