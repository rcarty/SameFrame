#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "shader/shader_compiler.h"
#include "shader_check.h"

struct ReportDemo {
    const char* name;
    uint64_t frame;  // the one in the picture
};

struct ReportSetup {
    std::vector<ReportDemo> demos;  // empty means the usual ones, so that reports can be compared
    uint32_t width = 1280;
    uint32_t height = 720;
    uint32_t timedFrames = 200;
    std::chrono::milliseconds warmUp{1000};  // before timing each one
};

// runs the strict tests and the demos on every device, and saves a page with a .json next to it
// a GPU that gets things wrong is still a report, so false means it couldn't be saved
bool makeReport(const std::string& path, const std::vector<CheckDevice>& devices,
                sameframe::ShaderCompiler& compiler, const ReportSetup& setup);
