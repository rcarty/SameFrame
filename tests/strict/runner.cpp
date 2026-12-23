#include "strict/runner.h"

std::vector<StrictTest> strictTests() {
    std::vector<StrictTest> tests;
    for (const StrictTests& group : {integerTests(), memoryTests(), floatTests(), layoutTests(),
                                     textureTests(), drawTests()}) {
        for (const StrictTest& test : group) tests.push_back(test);
    }
    return tests;
}

StrictResult runStrictTest(const StrictTest& test, Gpu& gpu, std::string& lastError) {
    lastError.clear();
    gpu.clearProblem();
    Check check;
    test.run(gpu, check);
    StrictResult result;
    result.problem = gpu.problem().empty() ? lastError : gpu.problem();
    if (!result.problem.empty()) {
        result.summary = "FAILED to run";
        return result;
    }
    result.summary = check.summary();
    result.problem = check.firstFailure();
    if (check.skipped()) {
        result.status = StrictStatus::Skipped;
    } else {
        result.status = check.passed() ? StrictStatus::Passed : StrictStatus::Failed;
    }
    return result;
}
