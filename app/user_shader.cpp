#include "user_shader.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include "maths.h"

namespace sf = sameframe;

namespace {

constexpr float kFramesPerSecond = 60.0f;

// same as Frame in sameframe.slang
struct FrameData {
    float resolution[2];
    float time;
    uint32_t number;
    sf::Vec4 cameraPosition;
    sf::Vec4 cameraRight;
    sf::Vec4 cameraUp;
    sf::Vec4 cameraForward;
};
static_assert(sizeof(FrameData) == 80);

FrameData frameData(const DemoFrame& frame, const DemoTarget& target) {
    const auto width = static_cast<float>(target.width);
    const auto height = static_cast<float>(target.height);
    const float up = std::tan(frame.camera.fovY * 0.5f);
    FrameData data = {};
    data.resolution[0] = width;
    data.resolution[1] = height;
    data.time = static_cast<float>(frame.number) / kFramesPerSecond;
    data.number = static_cast<uint32_t>(frame.number);
    data.cameraPosition = sf::vec4(frame.camera.position, 1.0f);
    data.cameraRight = sf::vec4(frame.camera.right() * (up * width / height), 0.0f);
    data.cameraUp = sf::vec4(frame.camera.up() * up, 0.0f);
    data.cameraForward = sf::vec4(frame.camera.forward(), 0.0f);
    return data;
}

uint32_t countStages(const sf::ShaderProgram& program, sf::ShaderStage stage) {
    uint32_t count = 0;
    for (const sf::ShaderEntryPoint& entry : program.entryPoints) {
        if (entry.stage == stage) ++count;
    }
    return count;
}

}

UserShader::UserShader(const std::string& path) : path_(path.empty() ? "example" : path) {
    names_[0] = path_.c_str();
    names_[1] = "blit";
}

// what's wrong with it, or empty
std::string UserShader::checkProgram(const sf::ShaderProgram& program, Pipelines* out) const {
    const uint32_t vertex = countStages(program, sf::ShaderStage::Vertex);
    const uint32_t fragment = countStages(program, sf::ShaderStage::Fragment);
    const uint32_t compute = countStages(program, sf::ShaderStage::Compute);
    if (fragment + compute != 1 || vertex > fragment) {
        return "This file needs one function marked [shader(\"fragment\")] or "
               "[shader(\"compute\")]. A fragment shader can have a vertex shader too.";
    }
    if (program.pushConstantBytes > 0) return "Put the constant buffer in a ParameterBlock.";
    if (program.bindless) return "Shaders of your own can't use bindless handles yet.";
    if (program.groups.size() > sf::kMaxBindGroups) return "There are too many ParameterBlocks.";
    bool hasOutput = false;
    for (const sf::ShaderGroup& group : program.groups) {
        std::vector<Slot>& slots = out->slots.emplace_back();
        for (size_t i = 0; i < group.entries.size(); ++i) {
            const sf::ShaderBinding& binding = group.bindings[i];
            const sf::BindingType type = group.entries[i].type;
            const bool constants = type == sf::BindingType::UniformBufferDynamic;
            if (constants && binding.name == "params") {
                slots.push_back(Slot::Params);
            } else if (constants && binding.name == "frame") {
                if (binding.bytes > sizeof(FrameData)) {
                    return "The frame buffer has to be the Frame from sameframe.slang.";
                }
                slots.push_back(Slot::Frame);
            } else if (type == sf::BindingType::StorageTextureWrite && binding.name == "output" &&
                       compute == 1 && !hasOutput) {
                slots.push_back(Slot::Output);
                hasOutput = true;
            } else {
                return "There's nothing to put in \"" + binding.name +
                       "\". A shader can have a ConstantBuffer<Frame> frame, a ConstantBuffer "
                       "called params, and in a compute shader an RWTexture2D<float4> output.";
            }
        }
    }
    if (compute == 1 && !hasOutput) {
        return "A compute shader needs an RWTexture2D<float4> output to write its picture to.";
    }
    return {};
}

sf::Result UserShader::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                  sf::Format format) {
    Pipelines next;
    error_ = checkProgram(programs[0], &next);
    if (!error_.empty()) return sf::Result::InvalidArgument;
    const sf::Result result = create(device, programs[0], programs[1], format, &next);
    destroy(device, result == sf::Result::Ok ? pipelines_ : next);
    if (result == sf::Result::Ok) pipelines_ = std::move(next);
    return result;
}

sf::Result UserShader::create(sf::Device& device, const sf::ShaderProgram& program,
                              const sf::ShaderProgram& show, sf::Format format, Pipelines* out) {
    out->layouts = program.groups;
    out->paramsBytes = program.paramsBytes;
    sf::Result result = out->layout.init(device, program);
    if (result != sf::Result::Ok) return result;

    const sf::ShaderEntryPoint* compute = program.find(sf::ShaderStage::Compute);
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc draw;
    draw.name = "your shader";
    draw.cull = sf::CullMode::None;
    draw.colorTargets = targets;
    draw.vertex =
        shaderCode(program.find(sf::ShaderStage::Vertex) ? program : show, sf::ShaderStage::Vertex);
    draw.fragment = shaderCode(compute ? show : program, sf::ShaderStage::Fragment);
    draw.layout = out->layout.pipelineLayout();
    if (compute) {
        sf::ComputePipelineDesc desc;
        desc.name = "your shader";
        desc.shader = shaderCode(program, sf::ShaderStage::Compute);
        desc.layout = out->layout.pipelineLayout();
        std::memcpy(desc.workgroupSize, compute->workgroupSize, sizeof(desc.workgroupSize));
        std::memcpy(out->workgroup, compute->workgroupSize, sizeof(out->workgroup));
        result = device.createComputePipeline(desc, &out->compute);
        if (result != sf::Result::Ok) return result;
        // 32-bit floats can't be filtered everywhere
        sf::ShaderProgram layout;
        layout.groups = show.groups;
        layout.groups[0].entries[0].sampleType = sf::SampleType::UnfilterableFloat;
        result = out->showLayout.init(device, layout);
        if (result != sf::Result::Ok) return result;
        draw.name = "show output";
        draw.layout = out->showLayout.pipelineLayout();
    }
    result = device.createRenderPipeline(draw, &out->draw);
    if (result != sf::Result::Ok) return result;
    return output_ ? createGroups(device, *out) : sf::Result::Ok;
}

sf::Result UserShader::createGroups(sf::Device& device, Pipelines& pipelines) {
    destroyGroups(device, pipelines);
    for (size_t i = 0; i < pipelines.slots.size(); ++i) {
        std::vector<sf::BindGroupEntry> entries;
        for (size_t k = 0; k < pipelines.slots[i].size(); ++k) {
            sf::BindGroupEntry entry;
            entry.slot = pipelines.layouts[i].entries[k].slot;
            if (pipelines.slots[i][k] == Slot::Output) {
                entry.texture = outputView_;
            } else {
                entry.buffer = device.transientBuffer();
                entry.size = pipelines.slots[i][k] == Slot::Params ? pipelines.paramsBytes
                                                                   : sizeof(FrameData);
            }
            entries.push_back(entry);
        }
        sf::BindGroupDesc desc;
        desc.name = "your shader";
        desc.layout = pipelines.layout.group(i);
        desc.entries = {entries.data(), entries.size()};
        const sf::Result result = device.createBindGroup(desc, &pipelines.groups.emplace_back());
        if (result != sf::Result::Ok) return result;
    }
    if (!pipelines.compute) return sf::Result::Ok;
    sf::BindGroupEntry entries[1];
    entries[0].texture = outputView_;
    sf::BindGroupDesc desc;
    desc.name = "show output";
    desc.layout = pipelines.showLayout.group(0);
    desc.entries = entries;
    return device.createBindGroup(desc, &pipelines.showGroup);
}

sf::Result UserShader::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroyGroups(device, pipelines_);
    destroyOutput(device);
    sf::TextureDesc desc;
    desc.name = "compute output";
    desc.format = sf::Format::RGBA32Float;
    desc.size = {width, height, 1};
    desc.usage =
        sf::TextureUsage::Storage | sf::TextureUsage::Sampled | sf::TextureUsage::RenderTarget;
    sf::Result result = device.createTexture(desc, &output_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = output_;
    result = device.createTextureView(view, &outputView_);
    return result == sf::Result::Ok ? createGroups(device, pipelines_) : result;
}

void UserShader::destroyGroups(sf::Device& device, Pipelines& pipelines) {
    for (const sf::BindGroupHandle group : pipelines.groups) device.destroy(group);
    pipelines.groups.clear();
    device.destroy(pipelines.showGroup);
    pipelines.showGroup = {};
}

void UserShader::destroy(sf::Device& device, Pipelines& pipelines) {
    destroyGroups(device, pipelines);
    device.destroy(pipelines.compute);
    device.destroy(pipelines.draw);
    pipelines.layout.shutdown(device);
    pipelines.showLayout.shutdown(device);
}

void UserShader::destroyOutput(sf::Device& device) {
    device.destroy(outputView_);
    device.destroy(output_);
    outputView_ = {};
    output_ = {};
}

void UserShader::shutdown(sf::Device& device) {
    destroy(device, pipelines_);
    pipelines_ = {};
    destroyOutput(device);
}

bool UserShader::setGroups(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    const FrameData data = frameData(frame, target);
    const std::vector<uint8_t>& params = target.params[0];
    for (size_t i = 0; i < pipelines_.slots.size(); ++i) {
        std::vector<uint32_t> offsets;
        for (const Slot slot : pipelines_.slots[i]) {
            if (slot == Slot::Output) continue;
            const bool isParams = slot == Slot::Params;
            const size_t bytes = isParams ? params.size() : sizeof(data);
            const sf::TransientAlloc memory = cmd.allocTransient(bytes);
            if (!memory.cpu) return false;
            if (bytes > 0) {
                std::memcpy(memory.cpu, isParams ? static_cast<const void*>(params.data()) : &data,
                            bytes);
            }
            offsets.push_back(static_cast<uint32_t>(memory.offset));
        }
        cmd.setBindGroup(static_cast<uint32_t>(i), pipelines_.groups[i],
                         {offsets.data(), offsets.size()});
    }
    return true;
}

void UserShader::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    if (pipelines_.compute) {
        sf::TextureBarrier barrier[1];
        barrier[0].texture = output_;
        barrier[0].after = sf::Access::ColorTarget;
        cmd.barrier({}, barrier);
        // or pixels the shader skips would hold anything
        sf::ColorAttachment black[1];
        black[0].view = outputView_;
        sf::RenderPassDesc clear;
        clear.name = "clear output";
        clear.colors = black;
        cmd.beginRenderPass(clear);
        cmd.endRenderPass();
        barrier[0].before = sf::Access::ColorTarget;
        barrier[0].after = sf::Access::ComputeWrite;
        cmd.barrier({}, barrier);
        sf::ComputePassDesc pass;
        pass.name = "your shader";
        pass.timestamps = target.timer->pass(pass.name);
        cmd.beginComputePass(pass);
        cmd.setPipeline(pipelines_.compute);
        if (setGroups(cmd, frame, target)) {
            const uint32_t* size = pipelines_.workgroup;
            cmd.dispatch((target.width + size[0] - 1) / size[0],
                         (target.height + size[1] - 1) / size[1], 1);
        }
        cmd.endComputePass();
        barrier[0].before = sf::Access::ComputeWrite;
        barrier[0].after = sf::Access::GraphicsRead;
        cmd.barrier({}, barrier);
    }

    sf::TextureBarrier toTarget[1];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    cmd.barrier({}, toTarget);
    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = pipelines_.compute ? "show output" : "your shader";
    pass.colors = colors;
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginRenderPass(pass);
    cmd.setPipeline(pipelines_.draw);
    bool ready = true;
    if (pipelines_.compute) {
        cmd.setBindGroup(0, pipelines_.showGroup);
    } else {
        ready = setGroups(cmd, frame, target);
    }
    if (ready) {
        sf::DrawArgs args;
        args.vertexCount = 3;
        cmd.draw(args);
    }
    cmd.endRenderPass();
}
