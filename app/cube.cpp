#include "cube.h"

#include <cstdint>
#include <vector>

#include "backend.h"

namespace sf = sameframe;

namespace {

constexpr uint64_t kFramesPerTurn = 600;

}

sf::Result Cube::init(sf::Device& device, const std::string& shaderDir, sf::Format format) {
    std::vector<uint8_t> vertex;
    std::vector<uint8_t> fragment;
    const sf::Backend backend = device.caps().backend;
    if (!readShader(backend, shaderDir, "cube.vertexMain", &vertex) ||
        !readShader(backend, shaderDir, "cube.fragmentMain", &fragment)) {
        return sf::Result::InvalidArgument;
    }
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "cube";
    desc.vertex.code = {vertex.data(), vertex.size()};
    desc.vertex.entryPoint = "vertexMain";
    desc.fragment.code = {fragment.data(), fragment.size()};
    desc.fragment.entryPoint = "fragmentMain";
    desc.layout.pushConstantBytes = sizeof(sf::Mat4);
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    return device.createRenderPipeline(desc, &pipeline_);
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
    device.destroy(pipeline_);
    pipeline_ = {};
}

void Cube::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) const {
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
    pass.depth.view = depthView_;
    cmd.beginRenderPass(pass);

    const float turn =
        static_cast<float>(frame.number % kFramesPerTurn) / static_cast<float>(kFramesPerTurn);
    const sf::Quat spin = sf::axisAngle(sf::vec3(0.0f, 1.0f, 0.0f), turn * 2.0f * sf::kPi);
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const sf::Mat4 clipFromGrid =
        sf::cameraMatrices(frame.camera, aspect).viewProj * sf::toMat4(spin);
    cmd.setPipeline(pipeline_);
    cmd.setPushConstants(&clipFromGrid, sizeof(clipFromGrid));
    sf::DrawArgs args;
    args.vertexCount = 36;
    args.instanceCount = 27;
    cmd.draw(args);
    cmd.endRenderPass();
}
