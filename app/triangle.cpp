#include "triangle.h"

#include "program_layout.h"

namespace sf = sameframe;

namespace {

constexpr const char* kShaders[] = {"triangle"};

}

sf::Span<const char* const> Triangle::shaders() const { return kShaders; }

sf::Result Triangle::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                sf::Format format) {
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "triangle";
    desc.vertex = shaderCode(programs[0], sf::ShaderStage::Vertex);
    desc.fragment = shaderCode(programs[0], sf::ShaderStage::Fragment);
    desc.colorTargets = targets;
    sf::PipelineHandle pipeline;
    const sf::Result result = device.createRenderPipeline(desc, &pipeline);
    if (result != sf::Result::Ok) return result;
    device.destroy(pipeline_);
    pipeline_ = pipeline;
    return result;
}

void Triangle::shutdown(sf::Device& device) {
    device.destroy(pipeline_);
    pipeline_ = {};
}

void Triangle::record(sf::CommandList& cmd, const DemoFrame& /*frame*/, const DemoTarget& target) {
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
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginRenderPass(pass);
    cmd.setPipeline(pipeline_);
    sf::DrawArgs args;
    args.vertexCount = 3;
    cmd.draw(args);
    cmd.endRenderPass();
}
