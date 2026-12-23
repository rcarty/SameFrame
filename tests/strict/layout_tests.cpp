#include "strict/tests.h"

namespace {

// 32 words in the shader's Careful struct
Words carefulWords(uint32_t seed) {
    Words words(32);
    for (uint32_t i = 0; i < 32; ++i) {
        const bool integer = i == 4 || i == 5 || i >= 24;
        words[i] = integer ? seed * 100 + i : asUint(static_cast<float>(seed * 100 + i));
    }
    return words;
}

void checkCareful(Check& check, const char* label, const uint32_t* got, const Words& words) {
    for (size_t i = 0; i < 8; ++i) check.exact(label, i, got[i], words[i]);
    for (size_t row = 0; row < 4; ++row) {
        float sum = 0.0f;
        for (size_t column = 0; column < 4; ++column) {
            sum += asFloat(words[8 + column * 4 + row]) * static_cast<float>(column + 1);
        }
        check.exact("matrix times vector", row, asFloat(got[8 + row]), sum);
    }
    for (size_t i = 0; i < 4; ++i) check.exact(label, 28 + i, got[12 + i], words[28 + i]);
}

void careful(Gpu& gpu, Check& check) {
    Compute job;
    job.file = "strict_layout";
    job.steps = {{"careful"}};
    job.uniform = carefulWords(1);
    job.input = carefulWords(2);
    const Words second = carefulWords(3);
    const Words first = job.input;
    job.input.insert(job.input.end(), second.begin(), second.end());
    job.outputWords = 48;
    const Words out = gpu.run(job);
    checkCareful(check, "constant buffer", &out[0], job.uniform);
    checkCareful(check, "first in buffer", &out[16], first);
    checkCareful(check, "second in buffer", &out[32], second);
}

// D3D12 packs structs tightly, and the others line float3 up to 16 bytes
void loose(Gpu& gpu, Check& check) {
    Words input(64);
    for (uint32_t i = 0; i < 64; ++i) input[i] = i;
    const Words out = gpu.run("strict_loose", "loose", input, 4);
    const Words tight = {7, 8, 11, 12};
    const Words padded = {12, 16, 19, 20};
    const bool isTight = out == tight;
    check.that("neither layout", out[1], isTight || out == padded);
    check.note(isTight ? "28 bytes each" : "48 bytes each");
}

constexpr StrictTest kTests[] = {
    {"padded struct", careful},
    {"unpadded struct", loose},
};

}

StrictTests layoutTests() { return kTests; }
