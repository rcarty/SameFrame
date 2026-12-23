#pragma once

#include <vector>

#include "sameframe/rhi.h"

// makes several pipelines at once, on their own threads
class PipelineBatch {
public:
    // copies the desc, but the shader code and names have to last until create()
    void add(const sameframe::RenderPipelineDesc& desc, sameframe::PipelineHandle* out);
    // if one fails the others can still exist, and empties the batch either way
    sameframe::Result create(sameframe::Device& device);

private:
    struct Job {
        sameframe::RenderPipelineDesc desc;
        std::vector<sameframe::BindGroupLayoutHandle> groups;
        std::vector<sameframe::VertexBufferLayout> buffers;
        std::vector<sameframe::VertexAttribute> attributes;
        std::vector<sameframe::ColorTargetState> targets;
        sameframe::PipelineHandle* out = nullptr;
        sameframe::Result result = sameframe::Result::NotReady;
    };

    std::vector<Job> jobs_;
};
