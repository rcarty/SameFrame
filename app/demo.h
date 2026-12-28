#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "camera.h"
#include "camera_controllers.h"
#include "gpu_timer.h"
#include "image/image.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"

// the same for every backend, so they all draw the same thing
struct DemoFrame {
    uint64_t number = 0;
    sameframe::Camera camera;
};

struct DemoTarget {
    sameframe::TextureHandle texture;
    sameframe::TextureViewHandle view;
    uint32_t width = 0;
    uint32_t height = 0;
    sameframe::Span<const std::vector<uint8_t>> params;  // one for each shader file
    GpuTimer* timer = nullptr;
};

struct DemoOptions {
    std::string name = "cube";
    std::string scene;
    std::string shader;  // a .slang file for the shader demo, or empty for its example

    // for file names and reports, with the name of any file it opened
    std::string label() const;
};

class Demo {
public:
    virtual ~Demo() = default;

    // its Slang files, which all reload when saved, and can depend on the device after init()
    virtual sameframe::Span<const char* const> shaders() const = 0;
    virtual void startCamera(sameframe::OrbitController& orbit, sameframe::Camera& camera) const;

    // makes what doesn't depend on shaders, outside a frame so it can submit frames of its own
    virtual sameframe::Result init(sameframe::Device& device);
    // called again after a reload, and has to leave the old pipelines working if it fails
    virtual sameframe::Result setShaders(sameframe::Device& device,
                                         sameframe::Span<const sameframe::ShaderProgram> programs,
                                         sameframe::Format format) = 0;
    // called before the first record() and whenever the target's size changes
    virtual sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height);
    // also cleans up after a failed init()
    virtual void shutdown(sameframe::Device& device) = 0;

    // the picture only depends on the frame and params, so a sim catches up or starts again
    // leaves the target in Access::ColorTarget
    virtual void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                        const DemoTarget& target) = 0;

    // one line for the panel, or empty
    virtual std::string status() const { return {}; }
    // why setShaders() failed, or empty
    virtual std::string error() const { return {}; }
};

struct DemoInfo {
    const char* name;   // for --demo
    const char* title;  // for the menu
};

sameframe::Span<const DemoInfo> demoInfos();
const char* demoTitle(const std::string& name);

// null if there's no demo with that name
std::unique_ptr<Demo> makeDemo(const DemoOptions& options);

sameframe::Result renderDemoImage(sameframe::Device& device, Demo& demo,
                                  sameframe::ShaderCompiler& compiler, const DemoFrame& frame,
                                  uint32_t width, uint32_t height, sameframe::Image* out);
