#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gpu_sort/sort_plan.h"

namespace sameframe {

struct SortCase {
    std::string name;
    SortPlan plan;
    std::vector<uint32_t> keys;
    std::vector<uint32_t> values;
    std::vector<uint32_t> expectedKeys;
    std::vector<uint32_t> expectedValues;
    uint32_t expectedTotal = 0;
    bool isScan = false;
};

// xorshift32, the same keys as rc-gpu-sort
std::vector<uint32_t> randomKeys(uint32_t count, uint32_t seed, uint32_t mask = 0xffffffff);

// empty if the CPU side doesn't match its saved results
std::vector<SortCase> makeSortCases();

}
