#pragma once

#include <string>
#include <vector>

#include "gpu_sort/sort_plan.h"
#include "sameframe/rhi.h"

// the pipelines, shared by every job
class GpuSort {
public:
    sameframe::Result init(sameframe::Device& device, const std::string& shaderDir);
    void shutdown(sameframe::Device& device);

private:
    friend class SortJob;

    sameframe::BindGroupLayoutHandle layouts_[sameframe::kSortShaderCount];
    sameframe::PipelineHandle pipelines_[sameframe::kSortShaderCount];
};

// the values are only for key-value sorts, and only radix sorts need the temporary buffers
struct SortBuffers {
    sameframe::BufferHandle keys;
    sameframe::BufferHandle tempKeys;
    sameframe::BufferHandle values;
    sameframe::BufferHandle tempValues;
};

// one plan tied to its buffers, which can be recorded every frame
class SortJob {
public:
    sameframe::Result init(sameframe::Device& device, const GpuSort& sort,
                           const sameframe::SortPlan& plan, const SortBuffers& buffers);
    void shutdown(sameframe::Device& device);

    // before is how the keys and values were last used, and they end up in ComputeWrite
    sameframe::Result record(sameframe::CommandList& cmd, sameframe::Access before,
                             const sameframe::PassTimestamps& timestamps = {}) const;

    // takes an index from the plan
    sameframe::BufferHandle buffer(uint32_t index) const { return buffers_[index]; }

private:
    struct Group {
        sameframe::SortShader shader;
        std::vector<uint32_t> buffers;
        sameframe::BindGroupHandle handle;
    };

    sameframe::Result findGroup(sameframe::Device& device, const GpuSort& sort,
                                const sameframe::SortStep& step, sameframe::BindGroupHandle* out);

    std::vector<sameframe::SortStep> steps_;
    std::vector<sameframe::BindGroupHandle> stepGroups_;
    std::vector<sameframe::PipelineHandle> stepPipelines_;
    std::vector<sameframe::BufferHandle> buffers_;
    std::vector<Group> groups_;
};
