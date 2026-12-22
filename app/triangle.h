#pragma once

#include "demo.h"
#include "sameframe/rhi.h"

class Triangle : public Demo {
public:
    sameframe::Span<const char* const> shaders() const override;
    sameframe::Result setShaders(sameframe::Device& device,
                                 sameframe::Span<const sameframe::ShaderProgram> programs,
                                 sameframe::Format format) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) override;

private:
    sameframe::PipelineHandle pipeline_;
};
