#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "demo.h"
#include "sameframe/rhi.h"
#include "shader_params.h"

enum class View : uint8_t { Picture, Difference, Timing };

struct Options {
    std::string image;
    std::string difference;
    std::string times;
    std::string adapter;
    std::string camera;
    std::string switchTo;
    DemoOptions demo;
    ShaderParams params;
    std::vector<sameframe::Backend> backends;  // empty means all that work here
    View view = View::Picture;
    uint64_t frame = 0;   // the one to save as an image
    uint32_t frames = 0;  // 0 means no limit

    bool needsWindow() const { return image.empty() && difference.empty() && times.empty(); }
};

// prints how to use it on failure
bool parseOptions(int argc, char** argv, Options* out);
