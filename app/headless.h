#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "demo.h"
#include "gpu_timer.h"
#include "offscreen.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"
#include "shader_params.h"

// runs a demo without a window
class HeadlessDemo {
public:
    // the demo has to outlive this
    sameframe::Result init(sameframe::Device& device, Demo& demo,
                           sameframe::ShaderCompiler& compiler, uint32_t width, uint32_t height);
    void shutdown(sameframe::Device& device);

    // doesn't wait for the GPU, and `image` asks for the picture
    sameframe::Result draw(sameframe::Device& device, const DemoFrame& frame,
                           const ShaderParams& params, GpuTimer& timer, bool image = false);
    // waits for the picture
    sameframe::Result drawImage(sameframe::Device& device, const DemoFrame& frame,
                                const ShaderParams& params, sameframe::Image* out);

    sameframe::Span<const sameframe::ShaderProgram> programs() const {
        return {programs_.data(), programs_.size()};
    }
    // from the compiler or the demo, also printed
    const std::string& messages() const { return messages_; }
    // for the last frame
    double cpuMilliseconds() const { return cpuMilliseconds_; }

private:
    sameframe::Result submit(sameframe::Device& device, const DemoFrame& frame,
                             const ShaderParams& params, GpuTimer& timer, bool image);

    Demo* demo_ = nullptr;
    std::vector<sameframe::ShaderProgram> programs_;
    std::string messages_;
    OffscreenTarget target_;
    double cpuMilliseconds_ = 0.0;
};
