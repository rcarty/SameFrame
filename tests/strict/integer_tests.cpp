#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "strict/tests.h"
#include "strict/values.h"

namespace sf = sameframe;

namespace {

constexpr const char* kFile = "strict_integer";
constexpr size_t kThreads = 64;
constexpr uint32_t kGroups = 8;
constexpr size_t kCount = kThreads * kGroups;

int32_t asSigned(uint32_t value) { return static_cast<int32_t>(value); }

uint32_t asUnsigned(int32_t value) { return static_cast<uint32_t>(value); }

void arithmetic(Gpu& gpu, Check& check) {
    // pairs up every awkward number with a few others
    const Words values = testIntegers(kCount * 2);
    Words input(kCount * 2);
    for (size_t i = 0; i < kCount; ++i) {
        input[i * 2] = values[i];
        const uint32_t divisor = values[i * 7 % 25 + i / 25];
        // dividing by zero has no answer, and nor does the smallest int over -1
        input[i * 2 + 1] = divisor == 0 ? 3 : divisor;
        if (values[i] == 0x80000000u) input[i * 2] = 0x80000001u;
    }
    const Words out = gpu.run(kFile, "arithmetic", input, kCount * 7, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        const uint32_t a = input[i * 2];
        const uint32_t b = input[i * 2 + 1];
        const uint32_t* got = &out[i * 7];
        check.exact("a + b", i, got[0], a + b);
        check.exact("a - b", i, got[1], a - b);
        check.exact("a * b", i, got[2], a * b);
        check.exact("a / b", i, got[3], a / b);
        check.exact("a % b", i, got[4], a % b);
        check.exact("signed a / b", i, got[5], asUnsigned(asSigned(a) / asSigned(b)));
        check.exact("signed a % b", i, got[6], asUnsigned(asSigned(a) % asSigned(b)));
    }
}

void shifts(Gpu& gpu, Check& check) {
    const Words values = testIntegers(kCount);
    Words input(kCount * 2);
    for (size_t i = 0; i < kCount; ++i) {
        input[i * 2] = values[i];
        input[i * 2 + 1] = static_cast<uint32_t>(i % 32);
    }
    const Words out = gpu.run(kFile, "shifts", input, kCount * 3, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        const uint32_t value = input[i * 2];
        const uint32_t amount = input[i * 2 + 1];
        const uint32_t sign = asSigned(value) < 0 ? ~(UINT32_MAX >> amount) : 0;
        check.exact("left", i, out[i * 3], value << amount);
        check.exact("right", i, out[i * 3 + 1], value >> amount);
        check.exact("signed right", i, out[i * 3 + 2], (value >> amount) | sign);
    }
}

uint32_t highestBit(uint32_t value) {
    for (uint32_t bit = 32; bit-- > 0;) {
        if ((value >> bit & 1) != 0) return bit;
    }
    return UINT32_MAX;
}

void bitCounting(Gpu& gpu, Check& check) {
    const Words input = testIntegers(kCount);
    const Words out = gpu.run(kFile, "bitCounting", input, kCount * 5, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        const uint32_t value = input[i];
        uint32_t count = 0;
        uint32_t reversed = 0;
        uint32_t lowest = UINT32_MAX;
        for (uint32_t bit = 0; bit < 32; ++bit) {
            const uint32_t set = value >> bit & 1;
            count += set;
            reversed |= set << (31 - bit);
            if (set != 0) lowest = std::min(lowest, bit);
        }
        const uint32_t* got = &out[i * 5];
        check.exact("countbits", i, got[0], count);
        check.exact("reversebits", i, got[1], reversed);
        check.exact("firstbitlow", i, got[2], lowest);
        check.exact("firstbithigh", i, got[3], highestBit(value));
        // for a negative number it looks for the first 0
        check.exact("signed firstbithigh", i, got[4],
                    highestBit(asSigned(value) < 0 ? ~value : value));
    }
}

void conversions(Gpu& gpu, Check& check) {
    const Words integers = testIntegers(kCount);
    const float fixed[] = {0.0f,         -0.0f,         0.5f,          -0.5f,      0.99999994f,
                           -1.5f,        2.5f,          -2.99999f,     8388607.5f, 16777216.0f,
                           -16777216.0f, 2147483520.0f, -2147483520.0f};
    Random random;
    Words input(kCount * 2);
    for (size_t i = 0; i < kCount; ++i) {
        const float scale = std::ldexp(1.0f, static_cast<int>(i % 31));
        input[i * 2] = asUint(i < std::size(fixed) ? fixed[i] : random.range(-scale, scale));
        input[i * 2 + 1] = integers[i];
    }
    const Words out = gpu.run(kFile, "conversions", input, kCount * 4, kGroups);
    // the APIs don't say which way to round an integer that a float can't hold
    const sf::Tolerance eitherWay = {1};
    for (size_t i = 0; i < kCount; ++i) {
        const float value = asFloat(input[i * 2]);
        const uint32_t whole = input[i * 2 + 1];
        const uint32_t* got = &out[i * 4];
        check.exact("float to int", i, got[0], asUnsigned(static_cast<int32_t>(value)));
        check.exact("float to uint", i, got[1], static_cast<uint32_t>(std::fabs(value)));
        check.close("uint to float", i, asFloat(got[2]), static_cast<float>(whole), eitherWay);
        check.close("int to float", i, asFloat(got[3]), static_cast<float>(asSigned(whole)),
                    eitherWay);
    }
}

// halfway between two steps can round either way, so stay clear of it
bool nearHalfway(float value) {
    const float part = value - std::floor(value);
    return std::fabs(part - 0.5f) < 0.02f;
}

void packing(Gpu& gpu, Check& check) {
    Random random;
    Words input(kCount * 5);
    for (size_t i = 0; i < kCount; ++i) {
        for (size_t k = 0; k < 4; ++k) {
            float value = 0.0f;
            do {
                value = random.range(-1.3f, 1.3f);
            } while (nearHalfway(value * 255.0f) || nearHalfway(value * 127.0f));
            input[i * 5 + k] = asUint(value);
        }
        input[i * 5 + 4] = random.next();
    }
    input[4] = 0x807f00ff;  // -128 and -127 both unpack to -1
    const Words out = gpu.run(kFile, "packing", input, kCount * 10, kGroups);
    const sf::Tolerance divided = {3};  // a division can be 2.5 steps off
    for (size_t i = 0; i < kCount; ++i) {
        uint32_t plain = 0;
        uint32_t withSign = 0;
        const uint32_t bits = input[i * 5 + 4];
        for (uint32_t k = 0; k < 4; ++k) {
            const float value = asFloat(input[i * 5 + k]);
            const float unit = std::min(std::max(value, 0.0f), 1.0f);
            const float both = std::min(std::max(value, -1.0f), 1.0f);
            plain |= static_cast<uint32_t>(std::lround(unit * 255.0f)) << (k * 8);
            withSign |= (static_cast<uint32_t>(std::lround(both * 127.0f)) & 255) << (k * 8);
            const uint32_t byte = bits >> (k * 8) & 255;
            const auto signedByte = static_cast<float>(static_cast<int8_t>(byte));
            check.close("unpackUnorm4x8", i, asFloat(out[i * 10 + 2 + k]),
                        static_cast<float>(byte) / 255.0f, divided);
            check.close("unpackSnorm4x8", i, asFloat(out[i * 10 + 6 + k]),
                        std::max(signedByte / 127.0f, -1.0f), divided);
        }
        check.exact("packUnorm4x8", i, out[i * 10], plain);
        check.exact("packSnorm4x8", i, out[i * 10 + 1], withSign);
    }
}

void halfFloats(Gpu& gpu, Check& check) {
    Random random;
    Words input(kCount * 2);
    for (size_t i = 0; i < kCount; ++i) {
        // every size of half, some of them exact and most of them not
        const float size = std::ldexp(random.range(1.0f, 1.999f), static_cast<int>(i % 30) - 14);
        input[i * 2] = asUint(i % 4 == 0 ? halfToFloat(halfBelow(size)) : size);
        input[i * 2 + 1] = random.next();
    }
    input[0] = asUint(65504.0f);
    input[2] = asUint(INFINITY);
    input[1] = 0x00010000;  // the smallest half there is, and zero
    input[3] = 0xfc007c00;
    input[5] = 0x83ff03ff;
    const Words out = gpu.run(kFile, "halfFloats", input, kCount * 3, kGroups);
    uint32_t inexact = 0;
    uint32_t nearest = 0;
    uint32_t down = 0;
    bool flushed = false;
    for (size_t i = 0; i < kCount; ++i) {
        const float value = asFloat(input[i * 2]);
        const uint32_t half = out[i * 3] & 0xffff;
        check.exact("negative packHalf2x16", i, out[i * 3] >> 16, half | 0x8000);
        if (std::isinf(value)) {
            check.exact("packHalf2x16", i, half, 0x7c00);
        } else {
            const uint32_t below = halfBelow(value);
            const float gapBelow = value - halfToFloat(below);
            if (gapBelow == 0.0f) {
                check.exact("packHalf2x16", i, half, below);
            } else {
                // the APIs allow the half on either side
                check.that("packHalf2x16", i, half == below || half == below + 1);
                const bool up = halfToFloat(below + 1) - value < gapBelow;
                ++inexact;
                nearest += half == below + (up ? 1 : 0) ? 1 : 0;
                down += half == below ? 1 : 0;
            }
        }
        for (uint32_t k = 0; k < 2; ++k) {
            const uint32_t bits = input[i * 2 + 1] >> (k * 16) & 0xffff;
            const float got = asFloat(out[i * 3 + 1 + k]);
            const float expected = halfToFloat(bits);
            const bool tiny = (bits & 0x7c00) == 0;
            if (tiny && got == 0.0f && expected != 0.0f) {
                flushed = true;
            } else {
                check.exact("unpackHalf2x16", i, got, expected);
            }
        }
    }
    check.note(nearest == inexact ? "to nearest" : down == inexact ? "towards zero" : "mixed");
    if (flushed) check.note("tiny ones become 0");
}

// the loops below are the shader's, written again for the CPU
uint32_t awkwardLoop(uint32_t seed) {
    uint32_t total = 0;
    for (uint32_t i = 0; i < 24; ++i) {
        if (i == (seed & 7)) continue;
        for (uint32_t k = 1;; ++k) {
            if (((i * k) ^ seed) % 5 == 0 || k > 9) break;
            total += k;
        }
        if (total > 4000) return total * 3;
        do {
            total = total * 3 + i;
            if ((total & 1) != 0) break;
            total >>= 1;
        } while (total > 900);
        if ((total & 31) == 7) break;
    }
    return total;
}

uint32_t awkwardSwitch(uint32_t seed) {
    uint32_t total = 1;
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t pick = seed >> (i * 3) & 7;
        if (pick == 2) continue;
        if (pick == 3) return total ^ i;
        if (pick == 0 || pick == 5) {
            total += 10;
        } else if (pick == 1) {
            total *= total > 50 ? 1 : 7;
        } else {
            total = total * 2 + 1;
        }
        total += i;
    }
    return total;
}

void loops(Gpu& gpu, Check& check) {
    const Words input = testIntegers(kCount);
    const Words out = gpu.run(kFile, "loops", input, kCount * 2, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        check.exact("nested loops", i, out[i * 2], awkwardLoop(input[i]));
        check.exact("switch in a loop", i, out[i * 2 + 1], awkwardSwitch(input[i]));
    }
}

void shortCircuit(Gpu& gpu, Check& check) {
    Words input(kThreads);
    for (uint32_t i = 0; i < kThreads; ++i) input[i] = i;
    const Words out = gpu.run(kFile, "shortCircuit", input, kThreads * 2);
    for (uint32_t i = 0; i < kThreads; ++i) {
        const bool a = (i & 1) != 0;
        const bool b = (i & 2) != 0;
        const bool c = (i & 4) != 0;
        uint32_t calls = 0;
        const auto touch = [&calls](uint32_t bit) { calls = calls * 4 + bit; };
        touch(1);
        if (a) touch(2);
        touch(1);
        if (!b) touch(2);
        touch(1);
        if (!a) touch(2);
        if (a || b) touch(3);
        touch(1);
        const uint32_t answers = (a && b ? 1u : 0u) | (b || c ? 2u : 0u) |
                                 ((a || b) && c ? 4u : 0u) | (c ? 5u : 9u) << 3;
        check.exact("order of calls", i, out[size_t{i} * 2], calls);
        check.exact("answers", i, out[size_t{i} * 2 + 1], answers);
    }
}

void localArrays(Gpu& gpu, Check& check) {
    Words input = testIntegers(kCount);
    // equal keys must keep their order
    for (uint32_t& key : input) key %= 6;
    const Words out = gpu.run(kFile, "localArrays", input, kThreads * 16);
    for (size_t i = 0; i < kThreads; ++i) {
        std::pair<uint32_t, uint32_t> sorted[8];
        for (uint32_t k = 0; k < 8; ++k) sorted[k] = {input[i * 8 + k], k};
        std::sort(std::begin(sorted), std::end(sorted));
        for (size_t k = 0; k < 8; ++k) {
            const uint32_t* got = &out[i * 16 + k * 2];
            check.exact("sorted order", i, got[0], sorted[k].second);
            check.exact("sorted value", i, got[1], sorted[k].first ^ sorted[k].second);
        }
    }
}

constexpr StrictTest kTests[] = {
    {"integer maths", arithmetic},  {"shifts", shifts},          {"bit counting", bitCounting},
    {"int and float", conversions}, {"packing bytes", packing},  {"packing halves", halfFloats},
    {"awkward loops", loops},       {"&& and ||", shortCircuit}, {"local arrays", localArrays},
};

}

StrictTests integerTests() { return kTests; }
