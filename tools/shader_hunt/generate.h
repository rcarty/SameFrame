#pragma once

#include <cstdint>

#include "program.h"

namespace hunt {

// change this whenever a seed starts giving a different shader
constexpr uint32_t kGeneratorVersion = 1;

// the same everywhere, unlike the standard library's
class Random {
public:
    explicit Random(uint64_t seed) : state_(seed) {}
    uint32_t bits();
    uint32_t below(uint32_t count) { return bits() % count; }
    bool chance(uint32_t percent) { return below(100) < percent; }

private:
    uint64_t state_;
};

struct Shader {
    Program program;
    Words input;
    Words expected;
};

Shader generate(uint64_t seed);

}
