#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "runner.h"

namespace hunt {

// what went wrong and where, the same for every shader that hits the same problem
std::string describeProblem(const std::vector<Outcome>& outcomes);
std::string describeOutcome(const Outcome& outcome);

// who to suspect first, going by what went wrong and on which GPUs
std::string likelyCause(const std::vector<Outcome>& outcomes,
                        const std::vector<DeviceInfo>& devices);

struct Finding {
    uint64_t seed = 0;
    std::string problem;
    std::vector<Outcome> outcomes;
    std::vector<DeviceInfo> devices;
    std::string slangVersion;
    std::string source;
    bool shrunk = false;
    bool unsteady = false;  // it only happened once
};

std::string findingReadme(const Finding& finding);

// with every number taken out
std::string withoutNumbers(const std::string& text);

}
