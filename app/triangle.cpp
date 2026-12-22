#include "triangle.h"

#include "program_layout.h"

namespace sf = sameframe;

sf::Result Triangle::init(sf::Device& device, const sf::ShaderProgram& program, sf::Format format) {
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "triangle";
    desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
    desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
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
    pass.timestamps = target.timestamps;
    cmd.beginRenderPass(pass);
    cmd.setPipeline(pipeline_);
    sf::DrawArgs args;
    args.vertexCount = 3;
    cmd.draw(args);
    cmd.endRenderPass();
}
