#include <algorithm>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <string>

#include "strict/tests.h"
#include "strict/values.h"

namespace sf = sameframe;

namespace {

constexpr const char* kFile = "strict_float";
constexpr uint32_t kGroups = 8;
constexpr size_t kCount = size_t{64} * kGroups;
constexpr float kPi = 3.14159265f;

// the limits below are the widest that Vulkan, D3D12 and WebGPU allow

// spread evenly over the exponents
float anySize(Random& random, int lowest, int highest) {
    const auto spread = static_cast<uint32_t>(highest - lowest);
    const float size =
        std::ldexp(random.range(1.0f, 2.0f), lowest + static_cast<int>(random.next() % spread));
    return (random.next() & 1) != 0 ? -size : size;
}

void basics(Gpu& gpu, Check& check) {
    Random random;
    std::vector<float> input(kCount * 2);
    for (float& value : input) value = anySize(random, -20, 20);
    const Words out = gpu.run(kFile, "basics", asWords(input), kCount * 3, kGroups);
    // every desktop GPU rounds these to nearest, though Vulkan doesn't insist
    for (size_t i = 0; i < kCount; ++i) {
        const float a = input[i * 2];
        const float b = input[i * 2 + 1];
        check.exact("a + b", i, asFloat(out[i * 3]), a + b);
        check.exact("a - b", i, asFloat(out[i * 3 + 1]), a - b);
        check.exact("a * b", i, asFloat(out[i * 3 + 2]), a * b);
    }
}

void division(Gpu& gpu, Check& check) {
    Random random;
    std::vector<float> input(kCount * 2);
    for (float& value : input) value = anySize(random, -40, 40);
    const Words out = gpu.run(kFile, "division", asWords(input), kCount * 2, kGroups);
    const sf::Tolerance limit = {3};  // 2.5 steps, from Vulkan and WebGPU
    for (size_t i = 0; i < kCount; ++i) {
        const float a = input[i * 2];
        const float b = input[i * 2 + 1];
        check.close("a / b", i, asFloat(out[i * 2]), a / b, limit);
        check.close("1 / b", i, asFloat(out[i * 2 + 1]), 1.0f / b, limit);
    }
}

void squareRoots(Gpu& gpu, Check& check) {
    Random random;
    std::vector<float> input(kCount);
    for (float& value : input) value = std::fabs(anySize(random, -60, 60));
    const Words out = gpu.run(kFile, "squareRoots", asWords(input), kCount * 2, kGroups);
    const sf::Tolerance inverse = {2};
    const sf::Tolerance root = {5};  // it can be worked out as 1 / rsqrt(x)
    for (size_t i = 0; i < kCount; ++i) {
        const double exact = std::sqrt(static_cast<double>(input[i]));
        check.close("sqrt", i, asFloat(out[i * 2]), static_cast<float>(exact), root);
        check.close("rsqrt", i, asFloat(out[i * 2 + 1]), static_cast<float>(1.0 / exact), inverse);
    }
}

void sines(Gpu& gpu, Check& check) {
    std::vector<float> input(kCount);
    for (size_t i = 0; i < kCount; ++i) {
        input[i] = kPi * (static_cast<float>(i) * 2.0f / (kCount - 1) - 1.0f);
    }
    const Words out = gpu.run(kFile, "sines", asWords(input), kCount * 2, kGroups);
    const sf::Tolerance limit = {0, 0.0008f};  // from D3D12, the others say 0.0005
    for (size_t i = 0; i < kCount; ++i) {
        check.close("sin", i, asFloat(out[i * 2]), std::sin(input[i]), limit);
        check.close("cos", i, asFloat(out[i * 2 + 1]), std::cos(input[i]), limit);
    }
}

void exponents(Gpu& gpu, Check& check) {
    Random random;
    std::vector<float> input(kCount * 2);
    for (size_t i = 0; i < kCount; ++i) {
        input[i * 2] = random.range(-20.0f, 20.0f);
        input[i * 2 + 1] =
            i % 2 == 0 ? random.range(0.5f, 2.0f) : std::fabs(anySize(random, -30, 30));
    }
    const Words out = gpu.run(kFile, "exponents", asWords(input), kCount * 4, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        const float value = input[i * 2];
        const float positive = input[i * 2 + 1];
        // the error grows with the power
        const sf::Tolerance power = {3 + static_cast<uint32_t>(std::ceil(2 * std::fabs(value)))};
        // near 1 the answer is near 0, so the limit there is a plain distance
        const bool nearOne = positive >= 0.5f && positive <= 2.0f;
        const float distance = nearOne ? 1.0f / (1 << 21) : 0.0f;
        const sf::Tolerance log2Limit = {3, distance};
        const sf::Tolerance logLimit = {5, distance};  // D3D12 scales log2(), which rounds again
        const float* got = reinterpret_cast<const float*>(&out[i * 4]);
        check.close("exp", i, got[0], std::exp(value), power);
        check.close("exp2", i, got[1], std::exp2(value), power);
        check.close("log", i, got[2], std::log(positive), logLimit);
        check.close("log2", i, got[3], std::log2(positive), log2Limit);
    }
}

void powers(Gpu& gpu, Check& check) {
    Random random;
    std::vector<float> input(kCount * 2);
    for (size_t i = 0; i < kCount; ++i) {
        input[i * 2] = random.range(0.05f, 10.0f);
        input[i * 2 + 1] = random.range(-6.0f, 6.0f);
    }
    const Words out = gpu.run(kFile, "powers", asWords(input), kCount, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        const float x = input[i * 2];
        const float y = input[i * 2 + 1];
        // it's exp2(y * log2(x)), so an error in the log grows with y
        const float power = std::fabs(y * std::log2(x));
        const float logError = std::fabs(y) / (1 << 21) + power * 4 * FLT_EPSILON;
        const float expected = std::pow(x, y);
        const sf::Tolerance limit = {3 + static_cast<uint32_t>(std::ceil(2 * power)),
                                     expected * (logError + (3 + 2 * power) * FLT_EPSILON)};
        check.close("pow", i, asFloat(out[i]), expected, limit);
    }
}

void rounding(Gpu& gpu, Check& check) {
    const float fixed[] = {0.0f, 0.5f, 1.5f, 2.5f, 3.5f, 0.49999997f, 4194303.5f, 8388609.0f};
    Random random;
    std::vector<float> input(kCount);
    for (size_t i = 0; i < kCount; ++i) {
        const float sign = i % 2 == 0 ? 1.0f : -1.0f;
        input[i] = i / 2 < std::size(fixed) ? fixed[i / 2] * sign : random.range(-1000.0f, 1000.0f);
    }
    const Words out = gpu.run(kFile, "rounding", asWords(input), kCount * 5, kGroups);
    bool even = true;
    for (size_t i = 0; i < kCount; ++i) {
        const float value = input[i];
        const float* got = reinterpret_cast<const float*>(&out[i * 5]);
        check.exact("floor", i, got[0], std::floor(value));
        check.exact("ceil", i, got[1], std::ceil(value));
        check.exact("trunc", i, got[2], std::trunc(value));
        check.exact("frac", i, got[4], value - std::floor(value));
        const float nearest = std::nearbyint(value);
        const bool halfway = std::fabs(value - std::trunc(value)) == 0.5f;
        if (halfway && got[3] != nearest) {
            // Vulkan lets a driver round halves its own way
            check.that("round", i, std::fabs(got[3] - value) == 0.5f);
            even = false;
        } else {
            check.exact("round", i, got[3], nearest);
        }
    }
    check.note(even ? "exact, 2.5 rounds to 2" : "2.5 can round to 3");
}

bool isTiny(float value) { return value != 0.0f && std::fabs(value) < FLT_MIN; }

// WebGPU lets a driver assume that NaN never happens, so say which answers went wrong
void nan(Gpu& gpu, Check& check) {
    const float quiet = asFloat(0x7fc00000);
    const float negative = asFloat(0xffc00001);
    const float pairs[][2] = {{quiet, 1.0f}, {1.0f, quiet}, {negative, -2.0f}, {quiet, negative},
                              {1.0f, 2.0f},  {2.0f, 1.0f},  {3.0f, 3.0f},      {-1.0f, 0.0f}};
    std::vector<float> input;
    for (size_t i = 0; i < 64; ++i) {
        input.push_back(pairs[i % 8][0]);
        input.push_back(pairs[i % 8][1]);
    }
    const Words out = gpu.run(kFile, "nan", asWords(input), size_t{64} * 7);
    std::string odd;
    uint32_t kept = 0;
    uint32_t dropped = 0;
    for (size_t i = 0; i < 64; ++i) {
        const float a = input[i * 2];
        const float b = input[i * 2 + 1];
        const uint32_t* got = &out[i * 7];
        const bool special = std::isnan(a) || std::isnan(b);
        const bool answers[] = {a == b, a != b, a < b, !(a >= b), std::isnan(a)};
        const char* const names[] = {"a == b", "a != b", "a < b", "!(a >= b)", "isnan"};
        for (size_t k = 0; k < 5; ++k) {
            const uint32_t expected = answers[k] ? 1 : 0;
            if (special && got[k] != expected) {
                check.that(names[k], i, got[k] <= 1);
                if (odd.find(names[k]) == std::string::npos) odd += std::string(" ") + names[k];
            } else {
                check.exact(names[k], i, got[k], expected);
            }
        }
        for (size_t k = 5; k < 7; ++k) {
            const float value = asFloat(got[k]);
            if (!special) {
                check.exact("min or max", i, value, k == 5 ? std::min(a, b) : std::max(a, b));
            } else if (std::isnan(a) != std::isnan(b)) {
                check.that("min or max", i, std::isnan(value) || value == (std::isnan(a) ? b : a));
                ++(std::isnan(value) ? kept : dropped);
            }
        }
    }
    check.note(kept == 0      ? "min() drops NaN"
               : dropped == 0 ? "min() keeps NaN"
                              : "min() depends on order");
    if (!odd.empty()) check.note("wrong:" + odd);
}

void infinity(Gpu& gpu, Check& check) {
    const float huge = FLT_MAX;
    const float pairs[][2] = {{huge, 2.0f},         {-huge, 2.0f},    {INFINITY, 1.0f},
                              {-INFINITY, 1.0f},    {1e30f, 1e30f},   {INFINITY, -INFINITY},
                              {INFINITY, INFINITY}, {-1e30f, 1e30f},  {3.0f, 0.5f},
                              {0.25f, INFINITY},    {4.0f, -INFINITY}};
    constexpr size_t kPairs = std::size(pairs);
    std::vector<float> input;
    for (size_t i = 0; i < 64; ++i) {
        input.push_back(pairs[i % kPairs][0]);
        input.push_back(pairs[i % kPairs][1]);
    }
    const Words out = gpu.run(kFile, "infinity", asWords(input), size_t{64} * 5);
    // WebGPU leaves these open, but every GPU here should follow the usual rules
    for (size_t i = 0; i < 64; ++i) {
        const float a = input[i * 2];
        const float b = input[i * 2 + 1];
        const uint32_t* got = &out[i * 5];
        check.exact("a * b", i, asFloat(got[0]), a * b);
        check.exact("a + b", i, asFloat(got[1]), a + b);
        check.exact("a < b", i, got[2], a < b ? 1 : 0);
        check.exact("isinf", i, got[3], std::isinf(a) ? 1 : 0);
        // one over the biggest float is tiny enough to become 0
        check.close("1 / a", i, asFloat(got[4]), 1.0f / a, {3, FLT_MIN});
    }
}

void tinyNumbers(Gpu& gpu, Check& check) {
    const float tiny = FLT_MIN / 4;
    const float pairs[][2] = {{FLT_MIN, 0.5f},     {-FLT_MIN, 0.25f}, {tiny, 1024.0f},
                              {-tiny, 1048576.0f}, {tiny, tiny},      {1.5f * FLT_MIN, -FLT_MIN},
                              {2.0f, 4.0f},        {FLT_MIN, 8.0f}};
    std::vector<float> input;
    for (size_t i = 0; i < 64; ++i) {
        input.push_back(pairs[i % 8][0]);
        input.push_back(pairs[i % 8][1]);
    }
    const Words out = gpu.run(kFile, "tinyNumbers", asWords(input), size_t{64} * 3);
    uint32_t kept = 0;
    uint32_t flushed = 0;
    const auto flush = [](float value) { return isTiny(value) ? 0.0f : value; };
    const auto count = [&](const char* label, size_t i, float got, float exact, float flushing) {
        // a driver may treat tiny inputs as 0, tiny answers as 0, or both
        if (exact == flushing) {
            check.exact(label, i, got, exact);
        } else if (got == exact) {
            ++kept;
        } else {
            check.that(label, i, got == flushing || got == flush(exact));
            ++flushed;
        }
    };
    for (size_t i = 0; i < 64; ++i) {
        const float a = input[i * 2];
        const float b = input[i * 2 + 1];
        count("a * b", i, asFloat(out[i * 3]), a * b, flush(flush(a) * flush(b)));
        count("a + b", i, asFloat(out[i * 3 + 1]), a + b, flush(flush(a) + flush(b)));
        count("a != 0", i, static_cast<float>(out[i * 3 + 2]), a != 0.0f ? 1.0f : 0.0f,
              flush(a) != 0.0f ? 1.0f : 0.0f);
    }
    check.note(flushed == 0 ? "kept" : kept == 0 ? "become 0" : "some become 0");
}

constexpr StrictTest kTests[] = {
    {"add and multiply", basics},  {"division", division},
    {"square roots", squareRoots}, {"sin and cos", sines},
    {"exp and log", exponents},    {"pow", powers},
    {"rounding", rounding},        {"NaN", nan},
    {"infinity", infinity},        {"tiny numbers", tinyNumbers},
};

}

StrictTests floatTests() { return kTests; }
