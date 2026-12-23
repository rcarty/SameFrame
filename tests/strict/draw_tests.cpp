#include <algorithm>
#include <cmath>

#include "strict/tests.h"
#include "strict/values.h"

namespace sf = sameframe;

namespace {

sf::DrawArgs vertices(uint32_t count, uint32_t instances = 1) {
    sf::DrawArgs args;
    args.vertexCount = count;
    args.instanceCount = instances;
    return args;
}

Draw fullScreen(const char* fragment, sf::Format format, uint32_t texelBytes, uint32_t size) {
    Draw draw;
    draw.vertex = "fullScreen";
    draw.fragment = fragment;
    draw.format = format;
    draw.texelBytes = texelBytes;
    draw.size = size;
    draw.draws = {vertices(3)};
    return draw;
}

void pixelCentres(Gpu& gpu, Check& check) {
    constexpr uint32_t kSize = 16;
    const Words out = gpu.draw(fullScreen("pixelCentres", sf::Format::RGBA32Float, 16, kSize));
    // corners snap to 1/256 of a pixel, and blending between them rounds a little
    const sf::Tolerance limit = {0, 1.0f / 256 / kSize};
    for (size_t i = 0; i < size_t{kSize} * kSize; ++i) {
        const float x = static_cast<float>(i % kSize) + 0.5f;
        const size_t row = i / kSize;
        const float y = static_cast<float>(row) + 0.5f;
        check.exact("x", i, asFloat(out[i * 4]), x);
        check.exact("y", i, asFloat(out[i * 4 + 1]), y);
        check.close("u", i, asFloat(out[i * 4 + 2]), x / kSize, limit);
        check.close("v", i, asFloat(out[i * 4 + 3]), y / kSize, limit);
    }
}

// a pixel on an edge that two triangles share belongs to just one of them
void sharedEdges(Gpu& gpu, Check& check) {
    constexpr uint32_t kSize = 64;
    constexpr uint32_t kCorners = 8;
    // the second one runs its edges right through the middle of pixels
    const float centres[][2] = {{0.137f, -0.211f}, {1.0f / kSize, 1.0f / kSize}};
    const float corners[kCorners][2] = {{3, 0},  {3, 3},   {0, 3},  {-3, 3},
                                        {-3, 0}, {-3, -3}, {0, -3}, {3, -3}};
    const char* const names[] = {"slanted edges", "edges on pixel centres"};
    for (size_t pass = 0; pass < 2; ++pass) {
        Draw draw = fullScreen("countLayers", sf::Format::RGBA8Unorm, 4, kSize);
        draw.vertex = "fan";
        draw.blend = sf::BlendMode::Additive;
        draw.draws = {vertices(kCorners * 3)};
        draw.input = {kCorners, asUint(centres[pass][0]), asUint(centres[pass][1])};
        for (const auto& corner : corners) {
            draw.input.push_back(asUint(corner[0] + centres[pass][0]));
            draw.input.push_back(asUint(corner[1] + centres[pass][1]));
        }
        const Words out = gpu.draw(draw);
        for (size_t i = 0; i < out.size(); ++i) check.exact(names[pass], i, out[i], 0x01010101);
    }
}

// a pixel whose middle is right on an edge only counts for the top and left ones
void topLeftEdges(Gpu& gpu, Check& check) {
    constexpr uint32_t kSize = 16;
    constexpr uint32_t kFirst = 3;
    constexpr uint32_t kLast = 11;
    const auto place = [](uint32_t pixel) {
        return (static_cast<float>(pixel) + 0.5f) / kSize * 2 - 1;
    };
    const float low = place(kFirst);
    const float high = place(kLast);
    Draw draw = fullScreen("countLayers", sf::Format::RGBA8Unorm, 4, kSize);
    draw.vertex = "fan";
    draw.blend = sf::BlendMode::Additive;
    draw.draws = {vertices(6)};
    draw.input = {3};
    for (const float value : {low, -low, high, -low, high, -high, low, -high}) {
        draw.input.push_back(asUint(value));
    }
    const Words out = gpu.draw(draw);
    for (uint32_t i = 0; i < kSize * kSize; ++i) {
        const uint32_t x = i % kSize;
        const uint32_t y = i / kSize;
        const bool inside = x >= kFirst && x < kLast && y >= kFirst && y < kLast;
        check.exact("layers", i, out[i], inside ? 0x01010101 : 0);
    }
}

void vertexIds(Gpu& gpu, Check& check) {
    constexpr uint32_t kFirstVertex = 3;
    constexpr uint32_t kFirstInstance = 2;
    Draw draw = fullScreen("showNumber", sf::Format::RGBA32Uint, 16, 4);
    draw.vertex = "showIds";
    draw.draws[0].firstVertex = kFirstVertex;
    draw.draws[0].firstInstance = kFirstInstance;
    const Words out = gpu.draw(draw);
    const uint32_t vertex = out[0] * 3;
    const uint32_t instance = out[1];
    for (size_t i = 0; i < 16; ++i) {
        check.exact("vertex", i, out[i * 4] * 3, vertex);
        check.exact("instance", i, out[i * 4 + 1], instance);
    }
    // D3D12 counts from 0 whatever the draw says
    check.that("SV_VertexID", vertex, vertex == 0 || vertex == kFirstVertex);
    check.that("SV_InstanceID", instance, instance == 0 || instance == kFirstInstance);
    check.note(std::string("vertex from ") + (vertex == 0 ? "0" : "first") + ", instance from " +
               (instance == 0 ? "0" : "first"));
}

float hill(uint32_t x, uint32_t y) { return static_cast<float>(x * x + 3 * y * y + x * y); }

void derivatives(Gpu& gpu, Check& check) {
    constexpr uint32_t kSize = 16;
    const Words out = gpu.draw(fullScreen("derivatives", sf::Format::RGBA32Float, 16, kSize));
    bool isFine = true;
    bool isCoarse = true;
    for (uint32_t i = 0; i < kSize * kSize; ++i) {
        const uint32_t x = i % kSize;
        const uint32_t y = i / kSize;
        const uint32_t left = x & ~1u;
        const uint32_t top = y & ~1u;
        const float across = hill(left + 1, y) - hill(left, y);
        const float down = hill(x, top + 1) - hill(x, top);
        const float* got = reinterpret_cast<const float*>(&out[size_t{i} * 4]);
        check.exact("ddx_fine", i, got[0], across);
        check.exact("ddy_fine", i, got[1], down);
        isFine = isFine && got[2] == across && got[3] == down;
        // one answer for all four pixels
        isCoarse = isCoarse && got[2] == hill(left + 1, top) - hill(left, top) &&
                   got[3] == hill(left, top + 1) - hill(left, top);
    }
    check.that("ddx and ddy are neither fine nor coarse", 0, isFine || isCoarse);
    check.note(isFine ? "ddx() is fine" : "ddx() is coarse");
}

// two layers per column, one step or a few apart, and the nearer one must win
void depthSteps(Gpu& gpu, Check& check) {
    constexpr uint32_t kSize = 64;
    Random random;
    Draw draw = fullScreen("showNumber", sf::Format::RGBA32Uint, 16, kSize);
    draw.vertex = "column";
    draw.depth = true;
    draw.draws = {vertices(6, kSize * 2)};
    draw.input = Words(1 + kSize * 2);
    draw.input[0] = kSize;
    for (uint32_t i = 0; i < kSize; ++i) {
        // reversed Z puts most of a scene near 0
        const uint32_t depth = asUint(std::exp2(random.range(-20.0f, -0.01f)));
        const uint32_t steps[] = {0, 1, 2, 16};
        const uint32_t step = steps[i / 2 % 4];
        draw.input[1 + i] = depth;
        draw.input[1 + kSize + i] = i % 2 == 0 ? depth + step : depth - step;
    }
    const Words out = gpu.draw(draw);
    for (uint32_t i = 0; i < kSize * kSize; ++i) {
        const uint32_t x = i % kSize;
        const bool second = draw.input[1 + kSize + x] > draw.input[1 + x];
        check.exact("winner", i, out[size_t{i} * 4], second ? 2 : 1);
    }
}

constexpr uint32_t kColors = 64;

Draw colorDraw(const std::vector<float>& colors, sf::Format format) {
    Draw draw = fullScreen("showColor", format, 4, 8);
    draw.input = asWords(colors);
    return draw;
}

float channelOf(const Words& pixels, size_t pixel, size_t channel) {
    return static_cast<float>(pixels[pixel] >> (channel * 8) & 255);
}

void blending(Gpu& gpu, Check& check) {
    const float behind[] = {51 / 255.0f, 102 / 255.0f, 204 / 255.0f, 153 / 255.0f};
    Random random;
    std::vector<float> colors(size_t{kColors} * 4);
    for (float& value : colors) value = random.range(0.0f, 1.0f);
    const char* const names[] = {"opaque", "alpha", "premultiplied", "additive"};
    for (size_t m = 0; m < 4; ++m) {
        const auto mode = static_cast<sf::BlendMode>(m);
        Draw draw = colorDraw(colors, sf::Format::RGBA8Unorm);
        draw.blend = mode;
        std::copy(std::begin(behind), std::end(behind), draw.clear);
        const Words out = gpu.draw(draw);
        for (size_t i = 0; i < colors.size(); ++i) {
            const float alpha = colors[i / 4 * 4 + 3];
            const bool scaled = mode == sf::BlendMode::Alpha && i % 4 != 3;
            float kept = 1 - alpha;
            if (mode == sf::BlendMode::Opaque) kept = 0.0f;
            if (mode == sf::BlendMode::Additive) kept = 1.0f;
            const float sum = colors[i] * (scaled ? alpha : 1.0f) + behind[i % 4] * kept;
            // colour and alpha can round to bytes before blending, then again after it
            check.close(names[m], i / 4, channelOf(out, i / 4, i % 4), std::min(sum, 1.0f) * 255.0f,
                        {0, 1.5f});
        }
    }
}

float encodeSrgb(float value) {
    return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1 / 2.4f) - 0.055f;
}

// the nearest small float towards zero, as in RG11B10Float
uint32_t smallFloatBelow(float value, uint32_t fractionBits) {
    return halfBelow(value) >> (10 - fractionBits);
}

void storedColors(Gpu& gpu, Check& check) {
    Random random;
    std::vector<float> bytes(size_t{kColors} * 4);
    std::vector<float> tens(bytes.size());
    std::vector<float> sizes(bytes.size());
    for (size_t i = 0; i < bytes.size(); ++i) {
        // up to 0.35 of a step from a value that can be stored, then some to clamp
        const auto step = static_cast<float>(random.next() % 256);
        const float offset = random.range(-0.35f, 0.35f);
        bytes[i] = (step + offset) / 255.0f;
        const float most = i % 4 == 3 ? 3.0f : 1023.0f;
        tens[i] = (std::min(step * 4 + 1, most) + offset) / most;
        sizes[i] = std::ldexp(random.range(1.0f, 2.0f), static_cast<int>(random.next() % 20) - 8);
    }
    bytes[0] = -1.0f;
    bytes[1] = 2.0f;
    const auto clamp = [](float value) { return std::min(std::max(value, 0.0f), 1.0f); };

    const Words plain = gpu.draw(colorDraw(bytes, sf::Format::RGBA8Unorm));
    const Words srgb = gpu.draw(colorDraw(bytes, sf::Format::RGBA8UnormSrgb));
    const Words ten = gpu.draw(colorDraw(tens, sf::Format::RGB10A2Unorm));
    const Words floats = gpu.draw(colorDraw(sizes, sf::Format::RG11B10Float));
    // steps of the stored value, and the APIs allow 0.6
    const sf::Tolerance spec = {0, 0.601f};
    const sf::Tolerance loose = {0, 1.0f};  // Mesa's CPU driver is a little worse for these
    for (size_t i = 0; i < bytes.size(); ++i) {
        const size_t pixel = i / 4;
        const size_t channel = i % 4;
        const float value = clamp(bytes[i]);
        const float most = channel == 3 ? 3.0f : 1023.0f;
        const auto tenBits = ten[pixel] >> (channel * 10) & (channel == 3 ? 3 : 1023);
        check.close("RGBA8Unorm", pixel, channelOf(plain, pixel, channel), value * 255.0f, spec);
        check.close("RGBA8UnormSrgb", pixel, channelOf(srgb, pixel, channel),
                    (channel == 3 ? value : encodeSrgb(value)) * 255.0f, loose);
        check.close("RGB10A2Unorm", pixel, static_cast<float>(tenBits), clamp(tens[i]) * most,
                    loose);
        if (channel != 3) {
            const uint32_t bits = channel == 2 ? 10 : 11;
            const uint32_t got = floats[pixel] >> (channel * 11) & ((1u << bits) - 1);
            const uint32_t below = smallFloatBelow(sizes[i], bits - 5);
            // it can round either way
            check.that("RG11B10Float", pixel, got == below || got == below + 1);
        }
    }
}

constexpr StrictTest kTests[] = {
    {"pixel centres", pixelCentres},  {"shared edges", sharedEdges},
    {"top left edges", topLeftEdges}, {"vertex numbers", vertexIds},
    {"derivatives", derivatives},     {"depth steps", depthSteps},
    {"blending", blending},           {"stored colours", storedColors},
};

}

StrictTests drawTests() { return kTests; }
