#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "program_layout.h"
#include "sameframe/rhi.h"

constexpr uint32_t kMaxPyramidLevels = 16;

// for depth_pyramid.slang, or a shader that includes it
struct PyramidPipelines {
    ProgramLayout layout;
    sameframe::PipelineHandle first;
    sameframe::PipelineHandle next;

    sameframe::Result init(sameframe::Device& device, const sameframe::ShaderProgram& program,
                           size_t bindings);
    void shutdown(sameframe::Device& device);
};

// smaller and smaller copies of a depth buffer, for working out what's hidden
class DepthPyramid {
public:
    // matches the levels in Frame, in the shaders that read it
    struct Level {
        uint32_t start = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t padding = 0;
    };

    // needs a shutdown() before it can change size
    sameframe::Result init(sameframe::Device& device, const char* name, uint32_t width,
                           uint32_t height);
    void shutdown(sameframe::Device& device);

    // readers is what uses it before and after this
    void build(sameframe::CommandList& cmd, const PyramidPipelines& pipelines,
               sameframe::BindGroupHandle group, sameframe::Access readers) const;

    sameframe::BufferHandle buffer() const { return buffer_; }
    const Level& depthSize() const { return depthSize_; }
    const std::vector<Level>& levels() const { return levels_; }

private:
    Level depthSize_;
    std::vector<Level> levels_;
    sameframe::BufferHandle buffer_;
};
