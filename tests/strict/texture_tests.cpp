#include <algorithm>
#include <cmath>
#include <cstring>

#include "strict/tests.h"
#include "strict/values.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kGroups = 8;
constexpr size_t kCount = size_t{64} * kGroups;
constexpr uint32_t kSize = 8;
constexpr size_t kTexels = size_t{kSize} * kSize;

// filters may round where they sample to 1/256 of a texel, in each direction
constexpr float kFilterStep = 1.0f / 256;

struct Sample {
    float u, v, mip;
};

TestTexture randomTexture() {
    TestTexture texture;
    texture.size = kSize;
    Random random;
    for (uint32_t i = 0; i < kTexels * 4; ++i) {
        texture.texels.push_back(static_cast<uint8_t>(random.next() & 255));
    }
    return texture;
}

Words sampleAll(Gpu& gpu, const TestTexture& texture, const sf::SamplerDesc& sampler,
                const std::vector<Sample>& samples) {
    Compute job;
    job.file = "strict_texture";
    job.steps = {{"sampleImage", kGroups}};
    job.texture = texture;
    job.sampler = sampler;
    job.outputWords = kCount * 4;
    job.input.clear();
    for (const Sample& sample : samples) {
        for (const float value : {sample.u, sample.v, sample.mip}) {
            job.input.push_back(asUint(value));
        }
    }
    return gpu.run(job);
}

int wrap(int at, sf::AddressMode mode) {
    constexpr int kEdge = kSize;
    if (mode == sf::AddressMode::ClampToEdge) return std::min(std::max(at, 0), kEdge - 1);
    const int period = mode == sf::AddressMode::Repeat ? kEdge : kEdge * 2;
    const int inside = (at % period + period) % period;
    return inside < kEdge ? inside : period - 1 - inside;
}

float texel(const TestTexture& texture, int x, int y, size_t channel, sf::AddressMode mode) {
    const auto row = static_cast<size_t>(wrap(y, mode));
    const auto column = static_cast<size_t>(wrap(x, mode));
    return static_cast<float>(texture.texels[(row * kSize + column) * 4 + channel]) / 255.0f;
}

void addressing(Gpu& gpu, Check& check) {
    const TestTexture texture = randomTexture();
    const char* const names[] = {"repeat", "mirror", "clamp"};
    std::vector<Sample> samples;
    std::vector<int> places;
    Random random;
    for (uint32_t i = 0; i < kCount; ++i) {
        float uv[2] = {};
        for (float& value : uv) {
            const int at =
                static_cast<int>(random.next() % (kSize * 5)) - static_cast<int>(kSize) * 2;
            places.push_back(at);
            // stays away from the edge between two texels
            value = (static_cast<float>(at) + random.range(0.1f, 0.9f)) / kSize;
        }
        samples.push_back({uv[0], uv[1], 0.0f});
    }
    for (size_t m = 0; m < 3; ++m) {
        const auto mode = static_cast<sf::AddressMode>(m);
        sf::SamplerDesc sampler;
        sampler.minFilter = sampler.magFilter = sampler.mipFilter = sf::Filter::Nearest;
        sampler.addressU = sampler.addressV = mode;
        const Words out = sampleAll(gpu, texture, sampler, samples);
        for (size_t i = 0; i < kCount * 4; ++i) {
            const size_t sample = i / 4;
            check.close(names[m], sample, asFloat(out[i]),
                        texel(texture, places[sample * 2], places[sample * 2 + 1], i % 4, mode),
                        {2});  // turning a byte into a float can round
        }
    }
}

void linearFilter(Gpu& gpu, Check& check) {
    const TestTexture texture = randomTexture();
    Random random;
    std::vector<Sample> samples(kCount);
    for (Sample& sample : samples) {
        sample = {random.range(-1.0f, 2.0f), random.range(-1.0f, 2.0f), 0.0f};
    }
    const Words out = sampleAll(gpu, texture, {}, samples);
    for (size_t i = 0; i < kCount * 4; ++i) {
        const Sample& sample = samples[i / 4];
        const float x = sample.u * kSize - 0.5f;
        const float y = sample.v * kSize - 0.5f;
        const float across = x - std::floor(x);
        const float down = y - std::floor(y);
        const auto get = [&](int dx, int dy) {
            return texel(texture, static_cast<int>(std::floor(x)) + dx,
                         static_cast<int>(std::floor(y)) + dy, i % 4, sf::AddressMode::Repeat);
        };
        const float top = get(0, 0) * (1 - across) + get(1, 0) * across;
        const float bottom = get(0, 1) * (1 - across) + get(1, 1) * across;
        check.close("linear", i / 4, asFloat(out[i]), top * (1 - down) + bottom * down,
                    {0, 2 * kFilterStep + 0.002f});
    }
}

void mipBlend(Gpu& gpu, Check& check) {
    constexpr uint32_t kMips = 4;
    TestTexture texture;
    texture.size = kSize;
    texture.mipCount = kMips;
    // one flat colour per mip, so only the choice of mip matters
    uint8_t colors[kMips][4];
    Random random;
    for (uint32_t mip = 0; mip < kMips; ++mip) {
        for (uint8_t& channel : colors[mip]) channel = static_cast<uint8_t>(random.next() & 255);
        const uint32_t size = kSize >> mip;
        for (uint32_t i = 0; i < size * size; ++i) {
            texture.texels.insert(texture.texels.end(), std::begin(colors[mip]),
                                  std::end(colors[mip]));
        }
    }
    std::vector<Sample> samples(kCount);
    for (Sample& sample : samples) {
        sample = {random.range(0.0f, 1.0f), random.range(0.0f, 1.0f), random.range(-0.5f, 3.5f)};
    }
    // one corner differs, so that mixing up u and v would show
    for (size_t y = 0; y < kSize / 2; ++y) {
        for (size_t x = kSize / 2; x < kSize; ++x) texture.texels[(y * kSize + x) * 4] ^= 128;
    }
    sf::SamplerDesc sampler;
    sampler.minFilter = sampler.magFilter = sf::Filter::Nearest;
    const Words out = sampleAll(gpu, texture, sampler, samples);
    // Apple GPUs only have 64 steps between two mips
    const bool apple = std::strncmp(gpu.caps().adapterName, "Apple", 5) == 0;
    const float step = apple ? 1.0f / 64 : kFilterStep;
    for (size_t i = 0; i < kCount * 4; ++i) {
        const Sample& sample = samples[i / 4];
        const float level = std::min(std::max(sample.mip, 0.0f), kMips - 1.0f);
        const auto lower = std::min(static_cast<uint32_t>(level), kMips - 2);
        const float blend = level - static_cast<float>(lower);
        const bool marked = sample.u >= 0.5f && sample.v < 0.5f && i % 4 == 0;
        const uint8_t first = colors[lower][i % 4];
        const auto a = static_cast<float>(lower == 0 && marked ? first ^ 128 : first);
        const float b = colors[lower + 1][i % 4];
        check.close("mip", i / 4, asFloat(out[i]), (a * (1 - blend) + b * blend) / 255.0f,
                    {0, step + 0.002f});
    }
}

Words loadAll(Gpu& gpu, const TestTexture& texture) {
    Compute job;
    job.file = "strict_texture";
    job.steps = {{"loadImage"}};
    job.texture = texture;
    job.outputWords = kTexels * 4;
    return gpu.run(job);
}

float decodeSrgb(float value) {
    if (value <= 0.04045f) return std::max(value, 0.0f) / 12.92f;
    return std::pow((value + 0.055f) / 1.055f, 2.4f);
}

void srgb(Gpu& gpu, Check& check) {
    TestTexture texture;
    texture.format = sf::Format::RGBA8UnormSrgb;
    texture.size = kSize;
    for (uint32_t i = 0; i < kTexels * 4; ++i) {
        texture.texels.push_back(static_cast<uint8_t>(i));
    }
    const Words out = loadAll(gpu, texture);
    for (size_t i = 0; i < kTexels * 4; ++i) {
        const float encoded = static_cast<float>(texture.texels[i]) / 255.0f;
        if (i % 4 == 3) {
            check.close("alpha", i / 4, asFloat(out[i]), encoded, {2});
            continue;
        }
        // the APIs allow half a step of the byte
        const float expected = decodeSrgb(encoded);
        const float limit = decodeSrgb(encoded + 0.5f / 255.0f) - expected;
        check.close("color", i / 4, asFloat(out[i]), expected, {0, limit});
    }
}

void halfTexture(Gpu& gpu, Check& check) {
    TestTexture texture;
    texture.format = sf::Format::RGBA16Float;
    texture.size = kSize;
    texture.texelBytes = 8;
    Random random;
    Words halves = {0x0000, 0x8000, 0x3c00, 0x7bff, 0x7c00, 0xfc00, 0x0400, 0x0001, 0x83ff};
    while (halves.size() < kTexels * 4) {
        const uint32_t half = random.next() & 0xffff;
        if ((half & 0x7c00) != 0x7c00) halves.push_back(half);
    }
    for (const uint32_t half : halves) {
        texture.texels.push_back(static_cast<uint8_t>(half & 255));
        texture.texels.push_back(static_cast<uint8_t>(half >> 8));
    }
    const Words out = loadAll(gpu, texture);
    for (size_t i = 0; i < halves.size(); ++i) {
        check.exact("half", i, asFloat(out[i]), halfToFloat(halves[i]));
    }
}

constexpr StrictTest kTests[] = {
    {"texture edges", addressing}, {"linear filter", linearFilter}, {"mip blending", mipBlend},
    {"sRGB textures", srgb},       {"half textures", halfTexture},
};

}

StrictTests textureTests() { return kTests; }
