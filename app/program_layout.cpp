#include "program_layout.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace sf = sameframe;

namespace {

sf::ShaderCode codeOf(const sf::ShaderEntryPoint* entry) {
    sf::ShaderCode code;
    if (entry) {
        code.code = {entry->code.data(), entry->code.size()};
        code.entryPoint = entry->name.c_str();
    }
    return code;
}

bool tracesRays(const sf::ShaderGroup& group) {
    return std::any_of(group.entries.begin(), group.entries.end(), [](const auto& entry) {
        return entry.type == sf::BindingType::AccelStruct;
    });
}

}

sf::Result ProgramLayout::init(sf::Device& device, const sf::ShaderProgram& program) {
    pushConstantBytes_ = program.pushConstantBytes;
    pushConstantNativeSlot_ = program.pushConstantNativeSlot;
    const sf::Feature features = device.caps().features;
    bindless_ = program.bindless && sf::hasAny(features, sf::Feature::Bindless);
    for (const sf::ShaderGroup& group : program.groups) {
        // some entry points can still work without it, if it's the last group
        if (tracesRays(group) && !sf::hasAny(features, sf::Feature::RayQuery)) break;
        sf::BindGroupLayoutDesc desc;
        desc.name = group.name.c_str();
        desc.nativeSpace = group.nativeSpace;
        desc.entries = {group.entries.data(), group.entries.size()};
        sf::BindGroupLayoutHandle handle;
        const sf::Result result = device.createBindGroupLayout(desc, &handle);
        if (result != sf::Result::Ok) {
            shutdown(device);
            return result;
        }
        groups_.push_back(handle);
    }
    return sf::Result::Ok;
}

void ProgramLayout::shutdown(sf::Device& device) {
    for (const sf::BindGroupLayoutHandle group : groups_) device.destroy(group);
    groups_.clear();
}

sf::PipelineLayout ProgramLayout::pipelineLayout() const {
    sf::PipelineLayout layout;
    layout.groups = {groups_.data(), groups_.size()};
    layout.pushConstantBytes = pushConstantBytes_;
    layout.pushConstantNativeSlot = pushConstantNativeSlot_;
    layout.bindless = bindless_;
    return layout;
}

sf::ShaderCode shaderCode(const sf::ShaderProgram& program, sf::ShaderStage stage) {
    return codeOf(program.find(stage));
}

sf::ShaderCode shaderCode(const sf::ShaderProgram& program, const char* name) {
    return codeOf(program.find(name));
}

void setMeshShaders(const sf::ShaderProgram& program, const char* task, const char* mesh,
                    sf::RenderPipelineDesc* out) {
    const auto set = [&program](const char* name, sf::ShaderCode* code, uint32_t* size) {
        const sf::ShaderEntryPoint* entry = name ? program.find(name) : nullptr;
        *code = codeOf(entry);
        if (entry)
            std::copy(std::begin(entry->workgroupSize), std::end(entry->workgroupSize), size);
    };
    set(task, &out->task, out->taskWorkgroupSize);
    set(mesh, &out->mesh, out->meshWorkgroupSize);
}

bool findParam(const sf::ShaderProgram& program, const char* name, sf::ParamType type,
               uint32_t* offset) {
    for (const sf::ShaderParam& param : program.params) {
        if (param.name != name || param.type != type) continue;
        *offset = param.offset;
        return true;
    }
    return false;
}

uint32_t uintParam(const std::vector<uint8_t>& params, uint32_t offset) {
    uint32_t value = 0;
    std::memcpy(&value, &params[offset], sizeof(value));
    return value;
}

bool hasEntries(const sf::ShaderProgram& program, size_t group, size_t count) {
    return program.groups.size() > group && program.groups[group].entries.size() == count;
}

sf::ShaderProgram withPlainDepth(const sf::ShaderProgram& program, size_t group, size_t entry) {
    sf::ShaderProgram layout;
    layout.groups = program.groups;
    layout.groups[group].entries[entry].sampleType = sf::SampleType::UnfilterableFloat;
    layout.pushConstantBytes = program.pushConstantBytes;
    layout.pushConstantNativeSlot = program.pushConstantNativeSlot;
    return layout;
}

uint32_t groupsFor(uint32_t threads, uint32_t groupSize) {
    return (threads + groupSize - 1) / groupSize;
}

sf::Result createKernel(sf::Device& device, const sf::ShaderProgram& program,
                        const ProgramLayout& layout, const char* name, sf::PipelineHandle* out) {
    const sf::ShaderEntryPoint* entry = program.find(name);
    if (!entry) return sf::Result::InvalidArgument;
    sf::ComputePipelineDesc desc;
    desc.name = name;
    desc.shader = shaderCode(program, name);
    desc.layout = layout.pipelineLayout();
    std::copy(std::begin(entry->workgroupSize), std::end(entry->workgroupSize), desc.workgroupSize);
    return device.createComputePipeline(desc, out);
}

sf::Result createGroup(sf::Device& device, const sf::ShaderProgram& program,
                       const ProgramLayout& layout, sf::Span<sf::BindGroupEntry> entries,
                       sf::BindGroupHandle* out) {
    if (program.groups.size() != 1 || program.groups[0].entries.size() != entries.count) {
        return sf::Result::InvalidArgument;
    }
    for (size_t i = 0; i < entries.count; ++i) entries[i].slot = program.groups[0].entries[i].slot;
    sf::BindGroupDesc desc;
    desc.name = program.groups[0].name.c_str();
    desc.layout = layout.group(0);
    desc.entries = {entries.data, entries.count};
    return device.createBindGroup(desc, out);
}

sf::Result createGroup(sf::Device& device, const char* name, sf::BindGroupLayoutHandle layout,
                       sf::Span<sf::BindGroupEntry> entries, sf::BindGroupHandle* out) {
    for (uint32_t i = 0; i < entries.count; ++i) entries[i].slot = i;
    sf::BindGroupDesc desc;
    desc.name = name;
    desc.layout = layout;
    desc.entries = {entries.data, entries.count};
    return device.createBindGroup(desc, out);
}
