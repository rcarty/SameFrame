#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "camera.h"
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
    sameframe::Span<const uint8_t> params;
    sameframe::PassTimestamps timestamps;
};

class Demo {
public:
    virtual ~Demo() = default;

    // the name of its Slang file
    virtual const char* shader() const = 0;

    virtual sameframe::Result init(sameframe::Device& device,
                                   const sameframe::ShaderProgram& program,
                                   sameframe::Format format) = 0;
    // called before the first record() and whenever the target's size changes
    virtual sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height);
    // also cleans up after a failed init()
    virtual void shutdown(sameframe::Device& device) = 0;

    // leaves the target in Access::ColorTarget
    virtual void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                        const DemoTarget& target) const = 0;
};

// null if there's no demo with that name
std::unique_ptr<Demo> makeDemo(const std::string& name);

sameframe::Result renderDemoImage(sameframe::Device& device, Demo& demo,
                                  sameframe::ShaderCompiler& compiler, const DemoFrame& frame,
                                  uint32_t width, uint32_t height, sameframe::Image* out);
