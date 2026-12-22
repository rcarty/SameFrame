#include "triangle.h"

#include <vector>

#include "backend.h"

namespace sf = sameframe;

sf::Result Triangle::init(sf::Device& device, const std::string& shaderDir, sf::Format format) {
    std::vector<uint8_t> vertex;
    std::vector<uint8_t> fragment;
    const sf::Backend backend = device.caps().backend;
    if (!readShader(backend, shaderDir, "triangle.vertexMain", &vertex) ||
        !readShader(backend, shaderDir, "triangle.fragmentMain", &fragment)) {
        return sf::Result::InvalidArgument;
    }
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "triangle";
    desc.vertex.code = {vertex.data(), vertex.size()};
    desc.vertex.entryPoint = "vertexMain";
    desc.fragment.code = {fragment.data(), fragment.size()};
    desc.fragment.entryPoint = "fragmentMain";
    desc.colorTargets = targets;
    return device.createRenderPipeline(desc, &pipeline_);
}

void Triangle::shutdown(sf::Device& device) {
    device.destroy(pipeline_);
    pipeline_ = {};
}

void Triangle::record(sf::CommandList& cmd, const DemoFrame& /*frame*/,
                      const DemoTarget& target) const {
    sf::TextureBarrier toTarget[1];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    cmd.barrier({}, toTarget);

    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[0] = 0.05f;
    colors[0].clear[1] = 0.05f;
    colors[0].clear[2] = 0.08f;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "triangle";
    pass.colors = colors;
    cmd.beginRenderPass(pass);
    cmd.setPipeline(pipeline_);
    sf::DrawArgs args;
    args.vertexCount = 3;
    cmd.draw(args);
    cmd.endRenderPass();
}
