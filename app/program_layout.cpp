#include "program_layout.h"

namespace sf = sameframe;

sf::Result ProgramLayout::init(sf::Device& device, const sf::ShaderProgram& program) {
    pushConstantBytes_ = program.pushConstantBytes;
    pushConstantNativeSlot_ = program.pushConstantNativeSlot;
    for (const sf::ShaderGroup& group : program.groups) {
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
    return layout;
}

sf::ShaderCode shaderCode(const sf::ShaderProgram& program, sf::ShaderStage stage) {
    sf::ShaderCode code;
    if (const sf::ShaderEntryPoint* entry = program.find(stage)) {
        code.code = {entry->code.data(), entry->code.size()};
        code.entryPoint = entry->name.c_str();
    }
    return code;
}
