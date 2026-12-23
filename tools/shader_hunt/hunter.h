#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "runner.h"
#include "sameframe/rhi.h"

namespace hunt {

struct HuntOptions {
    std::string folder;
    std::vector<std::string> worker;  // the command that starts one
    std::vector<sameframe::Backend> backends;
    uint64_t firstSeed = 0;
    uint64_t count = 0;    // 0 means until it's stopped
    uint32_t minutes = 0;  // the same
    uint32_t workers = 1;
    uint32_t limitSeconds = 60;  // for one stage of one shader
};

// carries on from where the folder got to, and returns the exit code
int huntBugs(const HuntOptions& options);

// runs one saved case and prints how it went
int runCase(const HuntOptions& options);

}
