#pragma once

#include "demo.h"
#include "sameframe/rhi.h"

class Triangle : public Demo {
public:
    const char* shader() const override { return "triangle"; }
    sameframe::Result init(sameframe::Device& device, const sameframe::ShaderProgram& program,
                           sameframe::Format format) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) const override;

private:
    sameframe::PipelineHandle pipeline_;
};
