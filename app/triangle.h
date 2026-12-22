#pragma once

#include <cstdint>
#include <string>

#include "image/image.h"
#include "sameframe/rhi.h"

class Triangle {
public:
    sameframe::Result init(sameframe::Device& device, const std::string& shaderDir,
                           sameframe::Format format);
    void shutdown(sameframe::Device& device);

    // leaves the target in Access::ColorTarget
    void record(sameframe::CommandList& cmd, sameframe::TextureHandle target,
                sameframe::TextureViewHandle view) const;

private:
    sameframe::PipelineHandle pipeline_;
};

sameframe::Result renderTriangleImage(sameframe::Device& device, const std::string& shaderDir,
                                      uint32_t width, uint32_t height, sameframe::Image* out);
