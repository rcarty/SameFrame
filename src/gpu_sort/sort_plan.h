#pragma once

#include <cstdint>
#include <vector>

namespace sameframe {

enum class SortShader : uint8_t {
    RadixHistogram,
    RadixScatter,
    RadixScatterKeyValue,
    ScanBlocks,
    ScanAdd,
    BitonicLocal,
    BitonicGlobal,
};
constexpr uint32_t kSortShaderCount = 7;

// the caller's buffers come first, then scratch
constexpr uint32_t kSortKeys = 0;
constexpr uint32_t kSortTempKeys = 1;
constexpr uint32_t kSortValues = 2;
constexpr uint32_t kSortTempValues = 3;
constexpr uint32_t kSortScratch = 4;

// needs a ComputeWrite to ComputeWrite barrier after each step
struct SortStep {
    SortShader shader = SortShader::RadixHistogram;
    uint32_t constants[4] = {};  // binding 0
    uint32_t buffers[5] = {};    // bindings 1 and up
    uint32_t bufferCount = 0;
    uint32_t groupsX = 1;
    uint32_t groupsY = 1;
};

struct SortPlan {
    std::vector<uint32_t> bufferSizes;  // in uints, 0 if unused
    std::vector<SortStep> steps;
};

// all of these return false if the count isn't supported

// the result ends up back in the caller's buffers, keyBits is a multiple of 8
bool planRadixSort(uint32_t count, bool keyValue, uint32_t keyBits, SortPlan* out);

// count is a power of two, at least 512
bool planBitonicSort(uint32_t count, SortPlan* out);

// exclusive prefix sum in place, the total goes in the last buffer
bool planScan(uint32_t count, SortPlan* out);

}
