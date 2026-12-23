#pragma once

#include "strict/check.h"
#include "strict/gpu.h"

struct StrictTest {
    const char* name;
    void (*run)(Gpu& gpu, Check& check);
};

using StrictTests = sameframe::Span<const StrictTest>;

StrictTests integerTests();
StrictTests memoryTests();
StrictTests floatTests();
StrictTests layoutTests();
StrictTests textureTests();
StrictTests drawTests();
