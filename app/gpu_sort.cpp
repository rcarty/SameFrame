#include "gpu_sort.h"

#include <algorithm>
#include <cstring>

#include "backend.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kMaxBuffers = 5;

struct ShaderInfo {
    const char* name;
    const char* entry;
    uint32_t threads;
    uint32_t bufferCount;
    bool writes[kMaxBuffers];
};

// same order as sf::SortShader
constexpr ShaderInfo kShaders[sf::kSortShaderCount] = {
    {"radix_histogram", "radixHistogram", 256, 2, {false, true}},
    {"radix_scatter", "radixScatter", 256, 3, {false, true, false}},
    {"radix_scatter_key_value", "radixScatter", 256, 5, {false, true, false, false, true}},
    {"scan_blocks", "scanBlocks", 256, 2, {true, true}},
    {"scan_add", "scanAdd", 256, 2, {true, false}},
    {"bitonic_local", "bitonicLocal", 256, 1, {true}},
    {"bitonic_global", "bitonicGlobal", 256, 1, {true}},
};

const ShaderInfo& info(sf::SortShader shader) { return kShaders[static_cast<size_t>(shader)]; }

sf::Result createLayout(sf::Device& device, const ShaderInfo& shader,
                        sf::BindGroupLayoutHandle* out) {
    sf::BindGroupLayoutEntry entries[1 + kMaxBuffers];
    entries[0].type = sf::BindingType::UniformBufferDynamic;
    entries[0].stages = sf::ShaderStage::Compute;
    // D3D12 numbers read and write buffers separately, and Metal counts everything together
    const bool isMetal = device.caps().backend == sf::Backend::Metal;
    uint32_t nextRead = 0;
    uint32_t nextWrite = 0;
    for (uint32_t i = 0; i < shader.bufferCount; ++i) {
        sf::BindGroupLayoutEntry& entry = entries[i + 1];
        entry.slot = i + 1;
        entry.nativeSlot = shader.writes[i] ? nextWrite++ : nextRead++;
        if (isMetal) entry.nativeSlot = entry.slot;
        entry.type = shader.writes[i] ? sf::BindingType::StorageBufferReadWrite
                                      : sf::BindingType::StorageBufferRead;
        entry.stages = sf::ShaderStage::Compute;
        entry.structStride = sizeof(uint32_t);
    }
    sf::BindGroupLayoutDesc desc;
    desc.name = shader.name;
    desc.entries = {entries, shader.bufferCount + 1};
    return device.createBindGroupLayout(desc, out);
}

}

sf::Result GpuSort::init(sf::Device& device, const std::string& shaderDir) {
    for (uint32_t i = 0; i < sf::kSortShaderCount; ++i) {
        const ShaderInfo& shader = kShaders[i];
        std::vector<uint8_t> code;
        const std::string file = std::string(shader.name) + "." + shader.entry;
        if (!readShader(device.caps().backend, shaderDir, file.c_str(), &code)) {
            return sf::Result::InvalidArgument;
        }
        sf::Result result = createLayout(device, shader, &layouts_[i]);
        if (result != sf::Result::Ok) return result;
        sf::ComputePipelineDesc desc;
        desc.name = shader.name;
        desc.shader.code = {code.data(), code.size()};
        desc.shader.entryPoint = shader.entry;
        desc.layout.groups = {&layouts_[i], 1};
        desc.workgroupSize[0] = shader.threads;
        result = device.createComputePipeline(desc, &pipelines_[i]);
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

void GpuSort::shutdown(sf::Device& device) {
    for (sf::PipelineHandle& pipeline : pipelines_) {
        device.destroy(pipeline);
        pipeline = {};
    }
    for (sf::BindGroupLayoutHandle& layout : layouts_) {
        device.destroy(layout);
        layout = {};
    }
}

sf::Result SortJob::init(sf::Device& device, const GpuSort& sort, const sf::SortPlan& plan,
                         const SortBuffers& buffers) {
    steps_ = plan.steps;
    buffers_ = {buffers.keys, buffers.tempKeys, buffers.values, buffers.tempValues};
    for (size_t i = sf::kSortScratch; i < plan.bufferSizes.size(); ++i) {
        sf::BufferDesc desc;
        desc.name = "sort scratch";
        desc.size = uint64_t{plan.bufferSizes[i]} * sizeof(uint32_t);
        desc.usage = sf::BufferUsage::Storage | sf::BufferUsage::CopySrc | sf::BufferUsage::CopyDst;
        sf::BufferHandle buffer;
        const sf::Result result = device.createBuffer(desc, &buffer);
        if (result != sf::Result::Ok) return result;
        buffers_.push_back(buffer);
    }
    for (const sf::SortStep& step : steps_) {
        sf::BindGroupHandle group;
        const sf::Result result = findGroup(device, sort, step, &group);
        if (result != sf::Result::Ok) return result;
        stepGroups_.push_back(group);
        stepPipelines_.push_back(sort.pipelines_[static_cast<size_t>(step.shader)]);
    }
    return sf::Result::Ok;
}

void SortJob::shutdown(sf::Device& device) {
    for (const Group& group : groups_) device.destroy(group.handle);
    for (size_t i = sf::kSortScratch; i < buffers_.size(); ++i) device.destroy(buffers_[i]);
    *this = {};
}

// only the constants change between steps, so most steps share a group
sf::Result SortJob::findGroup(sf::Device& device, const GpuSort& sort, const sf::SortStep& step,
                              sf::BindGroupHandle* out) {
    const std::vector<uint32_t> indices(step.buffers, step.buffers + step.bufferCount);
    for (const Group& group : groups_) {
        if (group.shader == step.shader && group.buffers == indices) {
            *out = group.handle;
            return sf::Result::Ok;
        }
    }
    sf::BindGroupEntry entries[1 + kMaxBuffers];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = sf::kUniformAlignment;
    for (uint32_t i = 0; i < step.bufferCount; ++i) {
        entries[i + 1].slot = i + 1;
        entries[i + 1].buffer = buffers_[indices[i]];
    }
    sf::BindGroupDesc desc;
    desc.name = info(step.shader).name;
    desc.layout = sort.layouts_[static_cast<size_t>(step.shader)];
    desc.entries = {entries, step.bufferCount + 1};
    const sf::Result result = device.createBindGroup(desc, out);
    if (result == sf::Result::Ok) groups_.push_back({step.shader, indices, *out});
    return result;
}

sf::Result SortJob::record(sf::CommandList& cmd, sf::Access before,
                           const sf::PassTimestamps& timestamps) const {
    const auto stepCount = static_cast<uint32_t>(steps_.size());
    const sf::TransientAlloc constants =
        cmd.allocTransient(uint64_t{std::max(stepCount, 1u)} * sf::kUniformAlignment);
    if (!constants.cpu) return sf::Result::OutOfMemory;

    std::vector<sf::Access> last(buffers_.size(), sf::Access::None);
    last[sf::kSortKeys] = before;
    last[sf::kSortValues] = before;

    sf::ComputePassDesc pass;
    pass.name = "gpu sort";
    pass.timestamps = timestamps;
    cmd.beginComputePass(pass);
    for (uint32_t i = 0; i < stepCount; ++i) {
        const sf::SortStep& step = steps_[i];
        const uint32_t offset = i * sf::kUniformAlignment;
        std::memcpy(static_cast<uint8_t*>(constants.cpu) + offset, step.constants,
                    sizeof(step.constants));

        sf::BufferBarrier barriers[kMaxBuffers];
        uint32_t barrierCount = 0;
        for (uint32_t slot = 0; slot < step.bufferCount; ++slot) {
            const uint32_t index = step.buffers[slot];
            const sf::Access next =
                info(step.shader).writes[slot] ? sf::Access::ComputeWrite : sf::Access::ComputeRead;
            if (last[index] != sf::Access::ComputeRead || next != sf::Access::ComputeRead) {
                barriers[barrierCount++] = {buffers_[index], last[index], next};
                last[index] = next;
            }
        }
        if (barrierCount > 0) cmd.barrier({barriers, barrierCount}, {});

        const uint32_t dynamicOffset = static_cast<uint32_t>(constants.offset) + offset;
        cmd.setPipeline(stepPipelines_[i]);
        cmd.setBindGroup(0, stepGroups_[i], {&dynamicOffset, 1});
        cmd.dispatch(step.groupsX, step.groupsY, 1);
    }
    for (const uint32_t index : {sf::kSortKeys, sf::kSortValues}) {
        if (!buffers_[index] || last[index] == sf::Access::ComputeWrite) continue;
        const sf::BufferBarrier barrier[] = {
            {buffers_[index], last[index], sf::Access::ComputeWrite}};
        cmd.barrier(barrier, {});
    }
    cmd.endComputePass();
    return sf::Result::Ok;
}
