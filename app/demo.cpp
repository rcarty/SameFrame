#include "demo.h"

#include <cstdio>
#include <vector>

#include "cube.h"
#include "shader_params.h"
#include "triangle.h"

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

sf::Result Demo::resize(sf::Device& /*device*/, uint32_t /*width*/, uint32_t /*height*/) {
    return sf::Result::Ok;
}

std::unique_ptr<Demo> makeDemo(const std::string& name) {
    if (name == "cube") return std::make_unique<Cube>();
    if (name == "triangle") return std::make_unique<Triangle>();
    return nullptr;
}

sf::Result renderDemoImage(sf::Device& device, Demo& demo, sf::ShaderCompiler& compiler,
                           const DemoFrame& frame, uint32_t width, uint32_t height,
                           sf::Image* out) {
    sf::ShaderProgram program;
    std::string messages;
    const bool compiled =
        compiler.compile(device.caps().backend, demo.shader(), &program, &messages);
    std::fprintf(stderr, "%s", messages.c_str());
    if (!compiled) return sf::Result::InvalidArgument;
    const std::vector<uint8_t> params = ShaderParams().pack(program);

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
    sf::Result result = device.createTexture(textureDesc, &texture);
    if (result == sf::Result::Ok) {
        sf::TextureViewDesc viewDesc;
        viewDesc.texture = texture;
        result = device.createTextureView(viewDesc, &view);
    }
    if (result == sf::Result::Ok) result = device.createBuffer(bufferDesc, &buffer);
    if (result == sf::Result::Ok) result = demo.init(device, program, textureDesc.format);
    if (result == sf::Result::Ok) result = demo.resize(device, width, height);
    if (result == sf::Result::Ok) result = device.beginFrame();
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("headless");
        if (cmd) {
            DemoTarget target;
            target.texture = texture;
            target.view = view;
            target.width = width;
            target.height = height;
            target.params = {params.data(), params.size()};
            demo.record(*cmd, frame, target);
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

    demo.shutdown(device);
    device.destroy(buffer);
    device.destroy(view);
    device.destroy(texture);
    return result;
}
