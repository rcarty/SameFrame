#include "cube.h"

#include <cstdint>
#include <cstring>
#include <utility>

namespace sf = sameframe;

namespace {

constexpr const char* kShaders[] = {"cube"};
constexpr uint64_t kFramesPerTurn = 600;

}

sf::Span<const char* const> Cube::shaders() const { return kShaders; }

sf::Result Cube::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                            sf::Format format) {
    Pipeline next;
    const sf::Result result = create(device, programs[0], format, &next);
    destroy(device, result == sf::Result::Ok ? pipeline_ : next);
    if (result == sf::Result::Ok) pipeline_ = std::move(next);
    return result;
}

void Cube::destroy(sf::Device& device, Pipeline& pipeline) {
    device.destroy(pipeline.handle);
    device.destroy(pipeline.group);
    pipeline.layout.shutdown(device);
}

sf::Result Cube::create(sf::Device& device, const sf::ShaderProgram& program, sf::Format format,
                        Pipeline* out) {
    if (program.groups.size() != 1 || program.paramsBytes == 0 ||
        program.pushConstantBytes != sizeof(sf::Mat4)) {
        return sf::Result::InvalidArgument;
    }
    sf::Result result = out->layout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[1];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    sf::BindGroupDesc group;
    group.name = "cube";
    group.layout = out->layout.group(0);
    group.entries = entries;
    result = device.createBindGroup(group, &out->group);
    if (result != sf::Result::Ok) return result;

    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "cube";
    desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
    desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
    desc.layout = out->layout.pipelineLayout();
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    return device.createRenderPipeline(desc, &out->handle);
}

sf::Result Cube::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroyDepth(device);
    sf::TextureDesc desc;
    desc.name = "cube depth";
    desc.format = sf::Format::Depth32Float;
    desc.size = {width, height, 1};
    desc.usage = sf::TextureUsage::RenderTarget;
    const sf::Result result = device.createTexture(desc, &depth_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc viewDesc;
    viewDesc.texture = depth_;
    return device.createTextureView(viewDesc, &depthView_);
}

void Cube::destroyDepth(sf::Device& device) {
    device.destroy(depthView_);
    device.destroy(depth_);
    depthView_ = {};
    depth_ = {};
}

void Cube::shutdown(sf::Device& device) {
    destroyDepth(device);
    destroy(device, pipeline_);
    pipeline_ = {};
}

void Cube::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    const std::vector<uint8_t>& values = target.params[0];
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    sf::TextureBarrier toTarget[2];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_;
    toTarget[1].after = sf::Access::DepthWrite;
    cmd.barrier({}, toTarget);

    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[0] = 0.05f;
    colors[0].clear[1] = 0.05f;
    colors[0].clear[2] = 0.08f;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "cube";
    pass.colors = colors;
    pass.timestamps = target.timer->pass(pass.name);
    pass.depth.view = depthView_;
    cmd.beginRenderPass(pass);

    const float turn =
        static_cast<float>(frame.number % kFramesPerTurn) / static_cast<float>(kFramesPerTurn);
    const sf::Quat spin = sf::axisAngle(sf::vec3(0.0f, 1.0f, 0.0f), turn * 2.0f * sf::kPi);
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const sf::Mat4 clipFromGrid =
        sf::cameraMatrices(frame.camera, aspect).viewProj * sf::toMat4(spin);
    if (params.cpu) {
        std::memcpy(params.cpu, values.data(), values.size());
        cmd.setPipeline(pipeline_.handle);
        const uint32_t offsets[] = {static_cast<uint32_t>(params.offset)};
        cmd.setBindGroup(0, pipeline_.group, offsets);
        cmd.setPushConstants(&clipFromGrid, sizeof(clipFromGrid));
        sf::DrawArgs args;
        args.vertexCount = 36;
        args.instanceCount = 27;
        cmd.draw(args);
    }
    cmd.endRenderPass();
}
