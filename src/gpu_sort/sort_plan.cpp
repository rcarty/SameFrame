#include "gpu_sort/sort_plan.h"

#include <initializer_list>

namespace sameframe {
namespace {

// these match the shaders
constexpr uint32_t kRadixTile = 1024;
constexpr uint32_t kRadixDigits = 16;
constexpr uint32_t kRadixBits = 4;
constexpr uint32_t kScanBlock = 256;
constexpr uint32_t kBitonicTile = 512;
constexpr uint32_t kThreads = 256;

constexpr uint32_t kMaxGroups = 65535;

uint32_t divideUp(uint32_t a, uint32_t b) { return a / b + (a % b != 0 ? 1 : 0); }

void setGroups(SortStep* step, uint32_t groups) {
    // even rows, because spare groups still cost time
    step->groupsY = divideUp(groups, kMaxGroups);
    step->groupsX = divideUp(groups, step->groupsY);
}

SortStep makeStep(SortShader shader, std::initializer_list<uint32_t> buffers) {
    SortStep step;
    step.shader = shader;
    for (uint32_t buffer : buffers) {
        step.buffers[step.bufferCount++] = buffer;
    }
    return step;
}

SortStep makeScanStep(SortShader shader, uint32_t count, uint32_t data, uint32_t sums) {
    SortStep step = makeStep(shader, {data, sums});
    setGroups(&step, divideUp(count, kScanBlock));
    step.constants[0] = count;
    step.constants[1] = step.groupsX;
    return step;
}

// adds a buffer of totals for each level
std::vector<SortStep> makeScan(uint32_t count, uint32_t data, std::vector<uint32_t>* bufferSizes) {
    std::vector<SortStep> up;
    std::vector<SortStep> down;
    while (true) {
        const uint32_t blocks = divideUp(count, kScanBlock);
        const auto sums = static_cast<uint32_t>(bufferSizes->size());
        bufferSizes->push_back(blocks);
        up.push_back(makeScanStep(SortShader::ScanBlocks, count, data, sums));
        if (blocks == 1) {
            break;
        }
        down.push_back(makeScanStep(SortShader::ScanAdd, count, data, sums));
        count = blocks;
        data = sums;
    }
    up.insert(up.end(), down.rbegin(), down.rend());
    return up;
}

}

bool planRadixSort(uint32_t count, bool keyValue, uint32_t keyBits, SortPlan* out) {
    *out = {};
    const uint32_t tiles = divideUp(count, kRadixTile);
    if (keyBits == 0 || keyBits > 32 || keyBits % 8 != 0 || tiles > kMaxGroups) {
        return false;
    }
    const uint32_t values = keyValue ? count : 0;
    out->bufferSizes = {count, count, values, values};
    if (count == 0) {
        return true;
    }

    const uint32_t histogram = kSortScratch;
    out->bufferSizes.push_back(tiles * kRadixDigits);
    const std::vector<SortStep> scan = makeScan(tiles * kRadixDigits, histogram, &out->bufferSizes);

    for (uint32_t shift = 0; shift < keyBits; shift += kRadixBits) {
        const bool swapped = shift / kRadixBits % 2 != 0;
        const uint32_t keysIn = swapped ? kSortTempKeys : kSortKeys;
        const uint32_t keysOut = swapped ? kSortKeys : kSortTempKeys;
        const uint32_t valuesIn = swapped ? kSortTempValues : kSortValues;
        const uint32_t valuesOut = swapped ? kSortValues : kSortTempValues;

        SortStep histogramStep = makeStep(SortShader::RadixHistogram, {keysIn, histogram});
        SortStep scatterStep =
            keyValue ? makeStep(SortShader::RadixScatterKeyValue,
                                {keysIn, keysOut, histogram, valuesIn, valuesOut})
                     : makeStep(SortShader::RadixScatter, {keysIn, keysOut, histogram});
        for (SortStep* step : {&histogramStep, &scatterStep}) {
            step->constants[0] = count;
            step->constants[1] = shift;
            step->constants[2] = tiles;
            step->groupsX = tiles;
        }
        out->steps.push_back(histogramStep);
        out->steps.insert(out->steps.end(), scan.begin(), scan.end());
        out->steps.push_back(scatterStep);
    }
    return true;
}

bool planBitonicSort(uint32_t count, SortPlan* out) {
    *out = {};
    if (count < kBitonicTile || (count & (count - 1)) != 0) {
        return false;
    }
    out->bufferSizes = {count, 0, 0, 0};

    const auto addStep = [&](SortShader shader, uint32_t groups, uint32_t mergeSize,
                             uint32_t stride) {
        SortStep step = makeStep(shader, {kSortKeys});
        setGroups(&step, groups);
        step.constants[0] = count;
        step.constants[1] = step.groupsX;
        step.constants[2] = mergeSize;
        step.constants[3] = stride;
        out->steps.push_back(step);
    };

    addStep(SortShader::BitonicLocal, count / kBitonicTile, 0, 0);
    // 64-bit so doubling can't wrap
    for (uint64_t size = uint64_t{2} * kBitonicTile; size <= count; size *= 2) {
        const auto mergeSize = static_cast<uint32_t>(size);
        for (uint32_t stride = mergeSize / 2; stride >= kBitonicTile; stride /= 2) {
            addStep(SortShader::BitonicGlobal, count / 2 / kThreads, mergeSize, stride);
        }
        addStep(SortShader::BitonicLocal, count / kBitonicTile, mergeSize, 0);
    }
    return true;
}

bool planScan(uint32_t count, SortPlan* out) {
    *out = {};
    if (count == 0) {
        return false;
    }
    out->bufferSizes = {count, 0, 0, 0};
    out->steps = makeScan(count, kSortKeys, &out->bufferSizes);
    return true;
}

}
