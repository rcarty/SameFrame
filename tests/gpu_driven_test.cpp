#include "gpu_driven.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "backend.h"
#include "image/compare.h"
#include "shader_params.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

// odd sizes, so the depth pyramid has to round up
constexpr uint32_t kWidth = 333;
constexpr uint32_t kHeight = 187;
constexpr uint32_t kBytesPerRow = (kWidth * 4 + sf::kTextureRowAlignment - 1) /
                                  sf::kTextureRowAlignment * sf::kTextureRowAlignment;
constexpr uint32_t kObjects = 200000;
constexpr uint64_t kFrames = 12;
constexpr int kSkipped = 77;

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

struct Run {
    std::vector<sf::Image> images;
    std::vector<uint32_t> objects;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

void onRead(sf::Result result, const void* data, uint64_t /*size*/, void* user) {
    if (result != sf::Result::Ok) return;
    *static_cast<sf::Image*>(user) =
        sf::makeImage(static_cast<const uint8_t*>(data), kWidth, kHeight, kBytesPerRow);
}

// flies along the ring, so rocks keep coming out from behind others
sf::Camera cameraAt(uint64_t number) {
    sf::Camera camera;
    const float t = static_cast<float>(number);
    camera.position = sf::vec3(30.0f + t * 0.9f, 0.6f, 112.0f - t * 0.3f);
    sf::lookAt(camera, sf::vec3(5.0f + t * 2.0f, 0.0f, 80.0f));
    return camera;
}

struct Target {
    sf::TextureHandle texture;
    sf::TextureViewHandle view;
    sf::BufferHandle readback;
};

sf::Result createTarget(sf::Device& device, Target* out) {
    sf::TextureDesc texture;
    texture.name = "test target";
    texture.format = sf::Format::RGBA8Unorm;
    texture.size = {kWidth, kHeight, 1};
    texture.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::CopySrc;
    sf::Result result = device.createTexture(texture, &out->texture);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = out->texture;
    result = device.createTextureView(view, &out->view);
    if (result != sf::Result::Ok) return result;
    sf::BufferDesc buffer;
    buffer.name = "test readback";
    buffer.size = uint64_t{kBytesPerRow} * kHeight;
    buffer.usage = sf::BufferUsage::CopyDst;
    buffer.memory = sf::Memory::Readback;
    return device.createBuffer(buffer, &out->readback);
}

sf::Result drawFrame(sf::Device& device, Demo& demo, const Target& target, uint64_t number,
                     const std::vector<std::vector<uint8_t>>& params, sf::Image* out) {
    sf::Result result = device.beginFrame();
    if (result != sf::Result::Ok) return result;
    sf::CommandList* cmd = device.beginCommands("test");
    if (cmd) {
        GpuTimer noTimer;
        DemoTarget demoTarget;
        demoTarget.timer = &noTimer;
        demoTarget.texture = target.texture;
        demoTarget.view = target.view;
        demoTarget.width = kWidth;
        demoTarget.height = kHeight;
        demoTarget.params = {params.data(), params.size()};
        demo.record(*cmd, {number, cameraAt(number)}, demoTarget);
        sf::TextureBarrier toCopy[1];
        toCopy[0].texture = target.texture;
        toCopy[0].before = sf::Access::ColorTarget;
        toCopy[0].after = sf::Access::CopyRead;
        cmd->barrier({}, toCopy);
        sf::BufferTextureCopy copy;
        copy.buffer = target.readback;
        copy.bytesPerRow = kBytesPerRow;
        copy.rowsPerImage = kHeight;
        copy.texture = target.texture;
        copy.size = {kWidth, kHeight, 1};
        cmd->copyTextureToBuffer(copy);
        sf::CommandList* const lists[] = {cmd};
        result = device.submit(lists);
    } else {
        result = sf::Result::OutOfMemory;
    }
    if (result == sf::Result::Ok) {
        result =
            device.readBuffer(target.readback, 0, uint64_t{kBytesPerRow} * kHeight, onRead, out);
    }
    device.endFrame();
    return result == sf::Result::Ok ? device.waitIdle() : result;
}

bool runFrames(sf::Device& device, sf::ShaderCompiler& compiler, bool occlusion, Run* out) {
    GpuDriven demo(kObjects);
    std::vector<sf::ShaderProgram> programs;
    std::vector<std::vector<uint8_t>> params;
    for (const char* name : demo.shaders()) {
        sf::ShaderProgram program;
        std::string messages;
        if (!compiler.compile(device.caps().backend, name, &program, &messages)) {
            std::fprintf(stderr, "%s", messages.c_str());
            return false;
        }
        params.push_back(ShaderParams().pack(program));
        for (const sf::ShaderParam& param : program.params) {
            if (param.name != "occlusion") continue;
            const uint32_t value = occlusion ? 1 : 0;
            std::memcpy(&params.back()[param.offset], &value, sizeof(value));
        }
        programs.push_back(std::move(program));
    }
    Target target;
    sf::Result result = createTarget(device, &target);
    if (result == sf::Result::Ok) result = demo.init(device);
    if (result == sf::Result::Ok) {
        result =
            demo.setShaders(device, {programs.data(), programs.size()}, sf::Format::RGBA8Unorm);
    }
    if (result == sf::Result::Ok) result = demo.resize(device, kWidth, kHeight);
    out->images.resize(kFrames);
    for (uint64_t i = 0; i < kFrames && result == sf::Result::Ok; ++i) {
        result = drawFrame(device, demo, target, i, params, &out->images[i]);
        // the numbers for the frame before
        if (i > 0) out->objects.push_back(demo.stats().objects);
    }
    demo.shutdown(device);
    device.destroy(target.readback);
    device.destroy(target.view);
    device.destroy(target.texture);
    return result == sf::Result::Ok;
}

// GPUs may round an edge differently between APIs
constexpr size_t kAllowedOver = size_t{kWidth} * kHeight / 1000;

bool sameImages(const Run& a, const Run& b, const char* what, size_t allowedOver = kAllowedOver) {
    sf::CompareOptions options;
    options.allowedOver = allowedOver;
    bool ok = true;
    for (size_t i = 0; i < kFrames; ++i) {
        const sf::CompareResult result = compareImages(a.images[i], b.images[i], options);
        if (result.passed) continue;
        std::fprintf(stderr, "%s, frame %u: %u pixels are different\n", what,
                     static_cast<unsigned>(i), static_cast<unsigned>(result.pixelsOver));
        ok = false;
    }
    return ok;
}

bool testDevice(sf::Device& device, sf::ShaderCompiler& compiler, Run* first) {
    const char* name = backendName(device.caps().backend);
    Run culled;
    Run all;
    if (!runFrames(device, compiler, true, &culled) || !runFrames(device, compiler, false, &all)) {
        std::fprintf(stderr, "%s can't run the demo\n", name);
        return false;
    }
    bool ok = sameImages(culled, all, (std::string(name) + " with and without occlusion").c_str());
    for (size_t i = 0; i < culled.objects.size(); ++i) {
        // nothing has been drawn yet for the first frame's rocks to hide behind
        const uint32_t most = i == 0 ? all.objects[i] : all.objects[i] - 1;
        if (culled.objects[i] > 0 && culled.objects[i] <= most) continue;
        std::fprintf(stderr, "%s, frame %u: drew %u objects of %u\n", name,
                     static_cast<unsigned>(i), culled.objects[i], all.objects[i]);
        ok = false;
    }
    std::printf("%s drew %u objects, and %u without occlusion culling\n", name,
                culled.objects.back(), all.objects.back());
    if (first->images.empty()) {
        *first = std::move(culled);
        return ok;
    }
    // Apple GPUs share derivatives between triangles, but not on Vulkan
    const bool apple = std::strncmp(device.caps().adapterName, "Apple", 5) == 0;
    return sameImages(*first, culled, (std::string(name) + " and the first API").c_str(),
                      apple ? kAllowedOver * 10 : kAllowedOver) &&
           ok;
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    int errors = 0;
    bool ok = true;
    int tested = 0;
    Run first;
    sf::ShaderCompiler compiler(argv[1]);
    for (const sf::Backend backend : sf::compiledBackends()) {
        const int errorsBefore = errors;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &errors;
        Created created;
        sf::createDevice(desc, onDevice, &created);
        if (created.device) {
            ok = testDevice(*created.device, compiler, &first) && ok;
            sf::destroyDevice(created.device);
            ++tested;
        } else if (created.result == sf::Result::Unsupported) {
            errors = errorsBefore;
        } else {
            ok = false;
        }
    }
    if (ok && tested == 0) return kSkipped;
    return ok && errors == 0 ? 0 : 1;
}
