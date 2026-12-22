#pragma once

#include <string>

#include "demo.h"
#include "sameframe/rhi.h"

class Triangle : public Demo {
public:
    sameframe::Result init(sameframe::Device& device, const std::string& shaderDir,
                           sameframe::Format format) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) const override;

private:
    sameframe::PipelineHandle pipeline_;
};
