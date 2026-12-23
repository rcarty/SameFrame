#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "demo.h"
#include "image/compare.h"
#include "image/image.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"
#include "shader_params.h"
#include "timing.h"

const char* systemName();

enum class Verdict : uint8_t { Identical, Close, Different, Failed };

// a few pixels on an edge can land either side of it without anything being wrong
Verdict verdictOf(const sameframe::CompareResult& result, uint64_t pixels);

struct CheckDevice {
    sameframe::Device* device = nullptr;
    std::string* lastError = nullptr;  // from its log
};

struct CheckSetup {
    DemoOptions demo;
    DemoFrame frame;
    ShaderParams params;
    float orbitDistance = 1.0f;  // saved with the camera
    uint32_t width = 0;
    uint32_t height = 0;
};

struct BackendCheck {
    sameframe::Caps caps;
    sameframe::ShaderProgram program;
    std::string error;  // why there's no picture
    sameframe::Image image;
    sameframe::Image heatMap;
    sameframe::CompareResult result;  // against the reference
    Verdict verdict = Verdict::Failed;
    bool steady = true;  // drawing it again gives the same picture
};

struct ShaderCheck {
    CheckSetup setup;
    std::vector<BackendCheck> backends;
    size_t reference = 0;  // the one that agrees with the most others

    bool worksAnywhere() const;
    bool matches() const;
};

// draws one frame of a demo with each device and compares them
ShaderCheck checkShader(const std::vector<CheckDevice>& devices,
                        sameframe::ShaderCompiler& compiler, const CheckSetup& setup);

// one line for each backend
std::vector<std::string> describeCheck(const ShaderCheck& check);

// a folder with everything needed to show someone else, and times is optional
bool saveTestCase(const std::string& folder, const ShaderCheck& check, const TimingReport* times);
