#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>

#include "image/compare.h"
#include "image/image.h"

namespace sf = sameframe;

namespace {

enum ExitCode { Passed = 0, Failed = 1, BadInput = 2 };

constexpr char kUsage[] =
    "usage: image_compare <a.png> <b.png> [options]\n"
    "  --tolerance <0-255>  biggest allowed difference in any channel (default 2)\n"
    "  --allow <pixels>     how many pixels can be over the tolerance (default 0)\n"
    "  --ignore-alpha       compare red, green and blue only\n"
    "  --heat-map <c.png>   save a picture of the differences\n"
    "exits with 0 for a pass, 1 for a fail and 2 if something went wrong\n";

struct Arguments {
    const char* images[2] = {};
    const char* heatMap = nullptr;
    sf::CompareOptions options;
};

template <typename T>
bool parseNumber(const char* text, T* out) {
    const char* end = text + std::strlen(text);
    const std::from_chars_result parsed = std::from_chars(text, end, *out);
    return parsed.ec == std::errc() && parsed.ptr == end;
}

bool parseArguments(int argc, char** argv, Arguments* out) {
    int imageCount = 0;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (std::strcmp(arg, "--ignore-alpha") == 0) {
            out->options.compareAlpha = false;
        } else if (std::strcmp(arg, "--tolerance") == 0) {
            if (!value || !parseNumber(value, &out->options.tolerance)) return false;
            ++i;
        } else if (std::strcmp(arg, "--allow") == 0) {
            if (!value || !parseNumber(value, &out->options.allowedOver)) return false;
            ++i;
        } else if (std::strcmp(arg, "--heat-map") == 0) {
            if (!value) return false;
            out->heatMap = value;
            ++i;
        } else if (std::strncmp(arg, "--", 2) == 0 || imageCount == 2) {
            return false;
        } else {
            out->images[imageCount++] = arg;
        }
    }
    return imageCount == 2;
}

void printReport(const sf::Image& image, const sf::CompareResult& result,
                 const sf::CompareOptions& options) {
    const double pixels = static_cast<double>(image.width) * image.height;
    const double percent = 100.0 * static_cast<double>(result.pixelsOver) / pixels;
    std::printf("%s\n", result.passed ? "PASS" : "FAIL");
    std::printf("size: %u x %u\n", image.width, image.height);
    std::printf("pixels over tolerance %d: %llu (%.4f%%), %llu allowed\n", options.tolerance,
                static_cast<unsigned long long>(result.pixelsOver), percent,
                static_cast<unsigned long long>(options.allowedOver));
    std::printf("pixels with any difference: %llu\n",
                static_cast<unsigned long long>(result.pixelsDifferent));
    std::printf("biggest difference: %d", result.maxDifference);
    if (result.maxDifference > 0) std::printf(" at (%u, %u)", result.worstX, result.worstY);
    std::printf("\nmean difference: %.6f\n", result.meanDifference);
}

}

int main(int argc, char** argv) {
    Arguments args;
    if (!parseArguments(argc, argv, &args)) {
        std::fputs(kUsage, stderr);
        return BadInput;
    }

    sf::Image a;
    sf::Image b;
    std::string error;
    if (!sf::loadPng(args.images[0], &a, &error) || !sf::loadPng(args.images[1], &b, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return BadInput;
    }

    sf::Image heatMap;
    const sf::CompareResult result =
        sf::compareImages(a, b, args.options, args.heatMap ? &heatMap : nullptr);
    if (!result.sameSize) {
        std::printf("FAIL\nsizes differ: %u x %u and %u x %u\n", a.width, a.height, b.width,
                    b.height);
        return Failed;
    }
    printReport(a, result, args.options);

    if (args.heatMap && !sf::savePng(args.heatMap, heatMap, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return BadInput;
    }
    return result.passed ? Passed : Failed;
}
