#include "cube.h"

#include <cstdint>
#include <utility>

#include "gpu_upload.h"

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
    if (program.paramsBytes == 0 || program.pushConstantBytes != sizeof(sf::Mat4)) {
        return sf::Result::InvalidArgument;
    }
    sf::Result result = out->layout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[1];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    result = createGroup(device, program, out->layout, entries, &out->group);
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
    ::destroy(device, depth_);
    return createDepth(device, "cube depth", width, height, &depth_);
}

void Cube::shutdown(sf::Device& device) {
    ::destroy(device, depth_);
    destroy(device, pipeline_);
    pipeline_ = {};
}

void Cube::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    sf::TextureBarrier toTarget[2];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_.texture;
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
    pass.depth.view = depth_.view;
    cmd.beginRenderPass(pass);

    const float turn =
        static_cast<float>(frame.number % kFramesPerTurn) / static_cast<float>(kFramesPerTurn);
    const sf::Quat spin = sf::axisAngle(sf::vec3(0.0f, 1.0f, 0.0f), turn * 2.0f * sf::kPi);
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const sf::Mat4 clipFromGrid =
        sf::cameraMatrices(frame.camera, aspect).viewProj * sf::toMat4(spin);
    const std::vector<uint8_t>& params = target.params[0];
    uint32_t offset = 0;
    if (copyForFrame(cmd, params.data(), params.size(), &offset)) {
        cmd.setPipeline(pipeline_.handle);
        cmd.setBindGroup(0, pipeline_.group, {&offset, 1});
        cmd.setPushConstants(&clipFromGrid, sizeof(clipFromGrid));
        sf::DrawArgs args;
        args.vertexCount = 36;
        args.instanceCount = 27;
        cmd.draw(args);
    }
    cmd.endRenderPass();
}
