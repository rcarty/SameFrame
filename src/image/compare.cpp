#include "image/compare.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <utility>

namespace sameframe {

namespace {

uint8_t toByte(float value) {
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

// faint grey copy of the image, blue within tolerance, then red to yellow to white
void writeHeat(const uint8_t* pixel, int difference, int tolerance, uint8_t* out) {
    out[3] = 255;
    if (difference == 0) {
        const int grey = (pixel[0] * 54 + pixel[1] * 183 + pixel[2] * 19) / 256;
        std::fill_n(out, 3, static_cast<uint8_t>(grey / 4));
        return;
    }
    if (difference <= tolerance) {
        out[0] = 30;
        out[1] = 80;
        out[2] = 220;
        return;
    }
    const float heat = std::sqrt(static_cast<float>(difference) / 255.0f);
    out[0] = toByte(0.7f + heat);
    out[1] = toByte(heat * 2.0f - 0.6f);
    out[2] = toByte(heat * 4.0f - 3.0f);
}

bool isValid(const Image& image) {
    return !image.rgba.empty() && image.rgba.size() == size_t{image.width} * image.height * 4;
}

}

CompareResult compareImages(const Image& a, const Image& b, const CompareOptions& options,
                            Image* heatMap) {
    CompareResult result;
    result.sameSize = a.width == b.width && a.height == b.height;
    if (!result.sameSize || !isValid(a) || !isValid(b)) return result;

    Image heat;
    if (heatMap) {
        heat.width = a.width;
        heat.height = a.height;
        heat.rgba.resize(a.rgba.size());
    }

    const int channels = options.compareAlpha ? 4 : 3;
    const size_t pixelCount = a.rgba.size() / 4;
    uint64_t total = 0;
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t* pa = &a.rgba[i * 4];
        const uint8_t* pb = &b.rgba[i * 4];
        int difference = 0;
        for (int c = 0; c < channels; ++c) {
            const int d = std::abs(pa[c] - pb[c]);
            difference = std::max(difference, d);
            total += static_cast<uint64_t>(d);
        }
        if (difference > 0) ++result.pixelsDifferent;
        if (difference > options.tolerance) ++result.pixelsOver;
        if (difference > result.maxDifference) {
            result.maxDifference = static_cast<uint8_t>(difference);
            result.worstX = static_cast<uint32_t>(i % a.width);
            result.worstY = static_cast<uint32_t>(i / a.width);
        }
        if (heatMap) writeHeat(pa, difference, options.tolerance, &heat.rgba[i * 4]);
    }

    const double samples = static_cast<double>(pixelCount) * channels;
    result.meanDifference = static_cast<double>(total) / samples;
    result.passed = result.pixelsOver <= options.allowedOver;
    if (heatMap) *heatMap = std::move(heat);
    return result;
}

}
