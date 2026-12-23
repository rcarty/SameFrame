#include "program_layout.h"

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

}

sf::Result ProgramLayout::init(sf::Device& device, const sf::ShaderProgram& program) {
    pushConstantBytes_ = program.pushConstantBytes;
    pushConstantNativeSlot_ = program.pushConstantNativeSlot;
    bindless_ = program.bindless;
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
    layout.bindless = bindless_;
    return layout;
}

sf::ShaderCode shaderCode(const sf::ShaderProgram& program, sf::ShaderStage stage) {
    return codeOf(program.find(stage));
}

sf::ShaderCode shaderCode(const sf::ShaderProgram& program, const char* name) {
    return codeOf(program.find(name));
}
