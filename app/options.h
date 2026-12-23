#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "demo.h"
#include "layout.h"
#include "sameframe/rhi.h"
#include "shader_params.h"

struct Options {
    std::string image;
    std::string difference;
    std::string times;
    std::string check;
    std::string report;
    std::string adapter;
    std::string camera;
    std::string switchTo;
    DemoOptions demo;
    ShaderParams params;
    std::vector<sameframe::Backend> backends;  // empty means all that work here
    PictureView view = PictureView::Split;
    bool startsTiming = false;
    uint64_t frame = 0;   // the one to save as an image
    uint32_t frames = 0;  // 0 means no limit
    uint32_t width = 1280;
    uint32_t height = 720;

    bool needsWindow() const {
        return image.empty() && difference.empty() && times.empty() && check.empty() &&
               report.empty();
    }
};

// prints how to use it on failure
bool parseOptions(int argc, char** argv, Options* out);
