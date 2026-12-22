#include "triangle.h"

#include <vector>

#include "backend.h"

namespace sf = sameframe;

namespace {

struct Readback {
    sf::Image* image = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytesPerRow = 0;
    sf::Result result = sf::Result::NotReady;
};

void onRead(sf::Result result, const void* data, uint64_t /*size*/, void* user) {
    auto* readback = static_cast<Readback*>(user);
    readback->result = result;
    if (result != sf::Result::Ok) return;
    *readback->image = sf::makeImage(static_cast<const uint8_t*>(data), readback->width,
                                     readback->height, readback->bytesPerRow);
}

}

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

void Triangle::record(sf::CommandList& cmd, sf::TextureHandle target,
                      sf::TextureViewHandle view) const {
    sf::TextureBarrier toTarget[1];
    toTarget[0].texture = target;
    toTarget[0].after = sf::Access::ColorTarget;
    cmd.barrier({}, toTarget);

    sf::ColorAttachment colors[1];
    colors[0].view = view;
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

sf::Result renderTriangleImage(sf::Device& device, const std::string& shaderDir, uint32_t width,
                               uint32_t height, sf::Image* out) {
    Readback readback;
    readback.width = width;
    readback.height = height;
    readback.image = out;
    readback.bytesPerRow = (width * 4 + sf::kTextureRowAlignment - 1) / sf::kTextureRowAlignment *
                           sf::kTextureRowAlignment;

    sf::TextureDesc textureDesc;
    textureDesc.name = "headless target";
    textureDesc.format = sf::Format::RGBA8Unorm;
    textureDesc.size = {width, height, 1};
    textureDesc.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::CopySrc;
    sf::BufferDesc bufferDesc;
    bufferDesc.name = "headless readback";
    bufferDesc.size = uint64_t{readback.bytesPerRow} * height;
    bufferDesc.usage = sf::BufferUsage::CopyDst;
    bufferDesc.memory = sf::Memory::Readback;

    sf::TextureHandle texture;
    sf::TextureViewHandle view;
    sf::BufferHandle buffer;
    Triangle triangle;
    sf::Result result = device.createTexture(textureDesc, &texture);
    if (result == sf::Result::Ok) {
        sf::TextureViewDesc viewDesc;
        viewDesc.texture = texture;
        result = device.createTextureView(viewDesc, &view);
    }
    if (result == sf::Result::Ok) result = device.createBuffer(bufferDesc, &buffer);
    if (result == sf::Result::Ok) result = triangle.init(device, shaderDir, textureDesc.format);
    if (result == sf::Result::Ok) result = device.beginFrame();
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("headless");
        if (cmd) {
            triangle.record(*cmd, texture, view);
            sf::TextureBarrier toCopy[1];
            toCopy[0].texture = texture;
            toCopy[0].before = sf::Access::ColorTarget;
            toCopy[0].after = sf::Access::CopyRead;
            cmd->barrier({}, toCopy);
            sf::BufferTextureCopy copy;
            copy.buffer = buffer;
            copy.bytesPerRow = readback.bytesPerRow;
            copy.rowsPerImage = height;
            copy.texture = texture;
            copy.size = textureDesc.size;
            cmd->copyTextureToBuffer(copy);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
        } else {
            result = sf::Result::OutOfMemory;
        }
        if (result == sf::Result::Ok) {
            result = device.readBuffer(buffer, 0, bufferDesc.size, onRead, &readback);
        }
        device.endFrame();
    }
    if (result == sf::Result::Ok) result = device.waitIdle();
    if (result == sf::Result::Ok) result = readback.result;

    triangle.shutdown(device);
    device.destroy(buffer);
    device.destroy(view);
    device.destroy(texture);
    return result;
}
