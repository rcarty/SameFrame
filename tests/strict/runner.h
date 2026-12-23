#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "strict/tests.h"

enum class StrictStatus : uint8_t { Passed, Skipped, Failed, Broken };

struct StrictResult {
    StrictStatus status = StrictStatus::Broken;
    std::string summary;
    std::string problem;  // the first wrong answer, or why it couldn't run
};

std::vector<StrictTest> strictTests();

// lastError is where the device's log puts its errors
StrictResult runStrictTest(const StrictTest& test, Gpu& gpu, std::string& lastError);
