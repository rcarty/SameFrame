#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "image/compare.h"
#include "image/image.h"

namespace sf = sameframe;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("failed: %s\n", what);
    ++failures;
}

sf::Image gradient(uint32_t width, uint32_t height) {
    sf::Image image;
    image.width = width;
    image.height = height;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t rgba[] = {x * 3, y * 5, x + y, 255 - x};
            for (const uint32_t channel : rgba) image.rgba.push_back(static_cast<uint8_t>(channel));
        }
    }
    return image;
}

uint8_t& channel(sf::Image& image, uint32_t x, uint32_t y, uint32_t c) {
    return image.rgba[(size_t{y} * image.width + x) * 4 + c];
}

void writeFile(const char* path, const std::vector<uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    check(file.good(), "test file was written");
}

std::vector<uint8_t> readFile(const char* path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void testTolerance() {
    const sf::Image a = gradient(40, 30);
    sf::Image b = a;
    sf::CompareResult result = sf::compareImages(a, b);
    check(result.passed && result.pixelsDifferent == 0 && result.maxDifference == 0, "same image");

    channel(b, 7, 9, 1) += 2;
    result = sf::compareImages(a, b);
    check(result.passed && result.pixelsDifferent == 1 && result.pixelsOver == 0, "at tolerance");
    sf::CompareOptions exact;
    exact.tolerance = 0;
    check(!sf::compareImages(a, b, exact).passed, "exact match wanted");

    channel(b, 7, 9, 1) += 1;
    channel(b, 31, 20, 2) += 100;
    result = sf::compareImages(a, b);
    check(!result.passed && result.pixelsOver == 2, "over tolerance");
    check(result.maxDifference == 100 && result.worstX == 31 && result.worstY == 20, "worst pixel");
    check(result.meanDifference == 103.0 / (40 * 30 * 4), "mean difference");

    const sf::CompareResult swapped = sf::compareImages(b, a);
    check(swapped.pixelsOver == 2 && swapped.maxDifference == 100, "order doesn't matter");

    sf::CompareOptions allow;
    allow.allowedOver = 1;
    check(!sf::compareImages(a, b, allow).passed, "one too many pixels");
    allow.allowedOver = 2;
    check(sf::compareImages(a, b, allow).passed, "just enough pixels");
}

void testAlpha() {
    const sf::Image a = gradient(8, 8);
    sf::Image b = a;
    channel(b, 3, 3, 3) = 0;
    sf::CompareOptions options;
    check(!sf::compareImages(a, b, options).passed, "alpha counts");
    options.compareAlpha = false;
    check(sf::compareImages(a, b, options).passed, "alpha ignored");
}

void testBadImages() {
    const sf::Image a = gradient(8, 4);
    const sf::CompareResult result = sf::compareImages(a, gradient(4, 8));
    check(!result.passed && !result.sameSize, "different sizes");
    check(!sf::compareImages({}, {}).passed, "empty images don't pass");
    sf::Image cut = a;
    cut.rgba.pop_back();
    check(!sf::compareImages(a, cut).passed, "missing pixels don't pass");
    std::string error;
    check(!sf::savePng("bad.png", cut, &error) && !error.empty(), "won't save missing pixels");
}

void testHeatMap() {
    const sf::Image a = gradient(16, 16);
    sf::Image b = a;
    channel(b, 1, 1, 0) += 1;
    channel(b, 2, 2, 0) += 50;
    sf::Image heat;
    sf::compareImages(a, b, {}, &heat);
    check(heat.width == 16 && heat.height == 16 && heat.rgba.size() == a.rgba.size(), "heat size");
    check(channel(heat, 0, 0, 0) == channel(heat, 0, 0, 2), "unchanged pixels are grey");
    check(channel(heat, 1, 1, 2) > channel(heat, 1, 1, 0), "small differences are blue");
    check(channel(heat, 2, 2, 0) > channel(heat, 2, 2, 2), "big differences are red");
}

void testRowPitch() {
    const sf::Image tight = gradient(5, 3);
    std::vector<uint8_t> padded(size_t{256} * 3, 0xcd);
    for (size_t y = 0; y < 3; ++y)
        for (size_t i = 0; i < 20; ++i) padded[y * 256 + i] = tight.rgba[y * 20 + i];
    check(sf::makeImage(padded.data(), 5, 3, 256).rgba == tight.rgba, "row padding is dropped");
}

void testFiles() {
    sf::Image a = gradient(64, 48);
    channel(a, 5, 5, 3) = 0;
    std::string error;
    check(sf::savePng("a.png", a, &error), "save");
    sf::Image loaded;
    check(sf::loadPng("a.png", &loaded, &error), "load");
    check(loaded.width == 64 && loaded.height == 48 && loaded.rgba == a.rgba, "round trip");

    check(!sf::loadPng("missing.png", &loaded, &error) && !error.empty(), "missing file");
    check(!sf::savePng("missing_folder/a.png", a, &error), "folder doesn't exist");

    std::vector<uint8_t> bytes = readFile("a.png");
    bytes[bytes.size() / 2] ^= 0xff;
    writeFile("corrupt.png", bytes);
    check(!sf::loadPng("corrupt.png", &loaded, &error), "corrupt file");
    bytes = readFile("a.png");
    bytes.resize(bytes.size() / 2);
    writeFile("cut.png", bytes);
    check(!sf::loadPng("cut.png", &loaded, &error), "cut off file");
    writeFile("empty.png", {});
    check(!sf::loadPng("empty.png", &loaded, &error), "empty file");

    sf::Image b = a;
    channel(b, 10, 10, 0) += 80;
    check(sf::savePng("b.png", b, &error), "save changed image");
    check(sf::savePng("small.png", gradient(8, 8), &error), "save small image");
}

}

int main() {
    testTolerance();
    testAlpha();
    testBadImages();
    testHeatMap();
    testRowPitch();
    testFiles();
    if (failures == 0) std::printf("all passed\n");
    return failures == 0 ? 0 : 1;
}
