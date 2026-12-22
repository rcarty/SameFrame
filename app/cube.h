#pragma once

#include <string>

#include "demo.h"
#include "sameframe/rhi.h"

class Cube : public Demo {
public:
    sameframe::Result init(sameframe::Device& device, const std::string& shaderDir,
                           sameframe::Format format) override;
    sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) const override;

private:
    void destroyDepth(sameframe::Device& device);

    sameframe::PipelineHandle pipeline_;
    sameframe::TextureHandle depth_;
    sameframe::TextureViewHandle depthView_;
};
