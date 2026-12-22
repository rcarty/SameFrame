#pragma once

#include "demo.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

class Cube : public Demo {
public:
    sameframe::Span<const char* const> shaders() const override;
    sameframe::Result setShaders(sameframe::Device& device,
                                 sameframe::Span<const sameframe::ShaderProgram> programs,
                                 sameframe::Format format) override;
    sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) override;

private:
    struct Pipeline {
        ProgramLayout layout;
        sameframe::BindGroupHandle group;
        sameframe::PipelineHandle handle;
    };

    static sameframe::Result create(sameframe::Device& device,
                                    const sameframe::ShaderProgram& program,
                                    sameframe::Format format, Pipeline* out);
    static void destroy(sameframe::Device& device, Pipeline& pipeline);
    void destroyDepth(sameframe::Device& device);

    Pipeline pipeline_;
    sameframe::TextureHandle depth_;
    sameframe::TextureViewHandle depthView_;
};
