// only has to compile, to check the draft reads well
#include <cstring>

#include "sameframe/rhi.h"

namespace sf = sameframe;

namespace usage {

struct HistPush {
    uint32_t count;
    uint32_t shift;
    uint32_t numTiles;
};

struct RadixPass {
    sf::PipelineHandle histogram;
    sf::PipelineHandle scatter;
    sf::BindGroupHandle histogramGroup;
    sf::BindGroupHandle scatterGroup;
    sf::BufferHandle keysOut;
    sf::BufferHandle histogramBuffer;
};

sf::Result makeHistogramLayout(sf::Device& device, sf::BindGroupLayoutHandle* out) {
    sf::BindGroupLayoutEntry entries[2];
    entries[0].slot = 0;
    entries[0].type = sf::BindingType::StorageBufferRead;
    entries[0].stages = sf::ShaderStage::Compute;
    entries[1].slot = 1;
    entries[1].type = sf::BindingType::StorageBufferReadWrite;
    entries[1].stages = sf::ShaderStage::Compute;

    sf::BindGroupLayoutDesc desc;
    desc.name = "histogram";
    desc.entries = entries;
    return device.createBindGroupLayout(desc, out);
}

void recordRadixPass(sf::CommandList& cmd, const RadixPass& pass, const HistPush& push,
                     sf::TimestampHeapHandle timer) {
    sf::ComputePassDesc desc;
    desc.name = "radix";
    desc.timestamps.heap = timer;
    cmd.beginComputePass(desc);

    cmd.setPipeline(pass.histogram);
    cmd.setBindGroup(0, pass.histogramGroup);
    cmd.setPushConstants(&push, sizeof(push));
    cmd.dispatch(push.numTiles, 1, 1);

    sf::BufferBarrier written[1];
    written[0].buffer = pass.histogramBuffer;
    written[0].before = sf::Access::ComputeWrite;
    written[0].after = sf::Access::ComputeRead;
    cmd.barrier(written, {});

    cmd.setPipeline(pass.scatter);
    cmd.setBindGroup(0, pass.scatterGroup);
    cmd.setPushConstants(&push, sizeof(push));
    cmd.dispatch(push.numTiles, 1, 1);

    written[0].buffer = pass.keysOut;
    cmd.barrier(written, {});
    cmd.endComputePass();
}

void recordTriangle(sf::CommandList& cmd, const sf::SurfaceImage& image,
                    sf::PipelineHandle pipeline, sf::BindGroupHandle camera,
                    const float (&viewProj)[16]) {
    const sf::TransientAlloc uniforms = cmd.allocTransient(sizeof(viewProj));
    if (!uniforms.cpu) return;
    std::memcpy(uniforms.cpu, viewProj, sizeof(viewProj));

    sf::TextureBarrier toTarget[1];
    toTarget[0].texture = image.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    cmd.barrier({}, toTarget);

    sf::ColorAttachment color[1];
    color[0].view = image.view;
    sf::RenderPassDesc pass;
    pass.name = "triangle";
    pass.colors = color;
    cmd.beginRenderPass(pass);
    cmd.setViewport(0.0f, 0.0f, static_cast<float>(image.width), static_cast<float>(image.height));
    cmd.setPipeline(pipeline);
    const uint32_t offsets[] = {static_cast<uint32_t>(uniforms.offset)};
    cmd.setBindGroup(0, camera, offsets);
    sf::DrawArgs args;
    args.vertexCount = 3;
    cmd.draw(args);
    cmd.endRenderPass();

    sf::TextureBarrier toPresent[1];
    toPresent[0].texture = image.texture;
    toPresent[0].before = sf::Access::ColorTarget;
    toPresent[0].after = sf::Access::Present;
    cmd.barrier({}, toPresent);
}

void drawPane(sf::Device& device, sf::SurfaceHandle surface, sf::PipelineHandle pipeline,
              sf::BindGroupHandle camera, const float (&viewProj)[16], const RadixPass& radix,
              const HistPush& push, sf::TimestampHeapHandle timer) {
    if (device.beginFrame() != sf::Result::Ok) return;
    sf::SurfaceImage image;
    if (device.acquire(surface, &image) == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("pane");
        recordRadixPass(*cmd, radix, push, timer);
        recordTriangle(*cmd, image, pipeline, camera, viewProj);
        sf::CommandList* const lists[] = {cmd};
        if (device.submit(lists) == sf::Result::Ok) device.present(surface);
    }
    device.endFrame();
}

}
