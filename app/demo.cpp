#include "demo.h"

#include <cstdio>
#include <utility>
#include <vector>

#include "cube.h"
#include "gltf_demo.h"
#include "gpu_driven.h"
#include "mpm.h"
#include "shader_params.h"
#include "triangle.h"

namespace sf = sameframe;

namespace {

constexpr const char* kNames[] = {"cube", "gltf", "gpu_driven", "mpm", "triangle"};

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

void Demo::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    sf::lookAt(camera, sf::vec3(0.0f, -0.4f, -1.0f));
    orbit.focus(camera, sf::vec3(0.0f, 0.0f, 0.0f), 8.0f);
}

sf::Result Demo::init(sf::Device& /*device*/) { return sf::Result::Ok; }

sf::Result Demo::resize(sf::Device& /*device*/, uint32_t /*width*/, uint32_t /*height*/) {
    return sf::Result::Ok;
}

sf::Span<const char* const> demoNames() { return kNames; }

std::unique_ptr<Demo> makeDemo(const DemoOptions& options) {
    if (options.name == "cube") return std::make_unique<Cube>();
    if (options.name == "gpu_driven") return std::make_unique<GpuDriven>();
    if (options.name == "mpm") return std::make_unique<Mpm>();
    if (options.name == "triangle") return std::make_unique<Triangle>();
    if (options.name == "gltf") return std::make_unique<GltfDemo>(options.scene);
    return nullptr;
}

sf::Result renderDemoImage(sf::Device& device, Demo& demo, sf::ShaderCompiler& compiler,
                           const DemoFrame& frame, uint32_t width, uint32_t height,
                           sf::Image* out) {
    std::vector<sf::ShaderProgram> programs;
    std::vector<std::vector<uint8_t>> params;
    for (const char* name : demo.shaders()) {
        sf::ShaderProgram program;
        std::string messages;
        const bool compiled = compiler.compile(device.caps().backend, name, &program, &messages);
        std::fprintf(stderr, "%s", messages.c_str());
        if (!compiled) return sf::Result::InvalidArgument;
        params.push_back(ShaderParams().pack(program));
        programs.push_back(std::move(program));
    }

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
    if (result == sf::Result::Ok) result = demo.init(device);
    if (result == sf::Result::Ok) {
        result = demo.setShaders(device, {programs.data(), programs.size()}, textureDesc.format);
    }
    if (result == sf::Result::Ok) result = demo.resize(device, width, height);
    if (result == sf::Result::Ok) result = device.beginFrame();
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("headless");
        if (cmd) {
            GpuTimer noTimer;
            DemoTarget target;
            target.timer = &noTimer;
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
