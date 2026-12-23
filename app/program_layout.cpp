#include "program_layout.h"

#include <algorithm>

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
