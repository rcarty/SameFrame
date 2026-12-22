#pragma once

#include "demo.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

class Cube : public Demo {
public:
    const char* shader() const override { return "cube"; }
    sameframe::Result init(sameframe::Device& device, const sameframe::ShaderProgram& program,
                           sameframe::Format format) override;
    sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) const override;

private:
    void destroyDepth(sameframe::Device& device);

    ProgramLayout layout_;
    sameframe::BindGroupHandle group_;
    sameframe::PipelineHandle pipeline_;
    sameframe::TextureHandle depth_;
    sameframe::TextureViewHandle depthView_;
};
