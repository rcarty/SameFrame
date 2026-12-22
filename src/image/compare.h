#pragma once

#include <cstdint>

#include "image/image.h"

namespace sameframe {

struct CompareOptions {
    uint8_t tolerance = 2;     // biggest allowed difference in any channel, out of 255
    uint64_t allowedOver = 0;  // how many pixels can be over the tolerance
    bool compareAlpha = true;
};

struct CompareResult {
    bool passed = false;
    bool sameSize = false;
    uint64_t pixelsDifferent = 0;
    uint64_t pixelsOver = 0;
    uint8_t maxDifference = 0;
    double meanDifference = 0.0;  // average over every compared channel
    uint32_t worstX = 0;
    uint32_t worstY = 0;
};

// heatMap is optional and left alone if the sizes don't match
CompareResult compareImages(const Image& a, const Image& b, const CompareOptions& options = {},
                            Image* heatMap = nullptr);

}
