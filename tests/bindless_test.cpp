#include <cstdio>
#include <string>
#include <vector>

#include "backend.h"
#include "gpu_sort/sort_harness.h"
#include "gpu_upload.h"
#include "program_layout.h"
#include "shader/shader_compiler.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kItems = 16;
constexpr uint32_t kThreads = 64;

// these match rhi_bindless.slang
struct Item {
    uint64_t image = 0;
    uint64_t nearest = 0;
    uint64_t numbers = 0;
};

struct Push {
    uint64_t output = 0;
    uint64_t picture = 0;
    uint32_t itemCount = kItems;
    uint32_t padding = 0;
};

struct Log {
    int errors = 0;
    bool expected = false;
};

struct Image {
    sf::TextureHandle texture;
    sf::TextureViewHandle view;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    auto* log = static_cast<Log*>(user);
    if (level == sf::LogLevel::Error) ++log->errors;
    std::fprintf(stderr, "%s%s\n", log->expected ? "expected: " : "", message);
}

bool check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what);
    return ok;
}

Image makeImage(sf::Device& device, uint32_t width, sf::TextureUsage usage) {
    sf::TextureDesc desc;
    desc.name = "bindless image";
    desc.format = sf::Format::RGBA8Unorm;
    desc.size = {width, 1, 1};
    desc.usage = usage;
    Image image;
    sf::TextureViewDesc view;
    if (device.createTexture(desc, &image.texture) == sf::Result::Ok) {
        view.texture = image.texture;
        device.createTextureView(view, &image.view);
    }
    return image;
}

void destroyImage(sf::Device& device, const Image& image) {
    device.destroy(image.view);
    device.destroy(image.texture);
}

// true if the call fails and says why
template <typename Fn>
bool reportsError(Log& log, Fn fails) {
    const int before = log.errors;
    log.expected = true;
    const bool failed = fails();
    log.expected = false;
    const bool reported = failed && log.errors > before;
    log.errors = before;
    return reported;
}

bool testWithout(sf::Device& device, Log& log) {
    const Image image = makeImage(device, 1, sf::TextureUsage::Sampled);
    const bool ok =
        check(reportsError(log, [&] { return !device.bindlessIndex(image.view, false); }),
              "no index without Feature::Bindless");
    destroyImage(device, image);
    return ok;
}

bool testIndices(sf::Device& device, Log& log) {
    const Image image = makeImage(device, 1, sf::TextureUsage::Sampled | sf::TextureUsage::Storage);
    const Image other = makeImage(device, 1, sf::TextureUsage::Sampled);
    const uint64_t index = device.bindlessIndex(image.view, false).value;
    bool ok = check(index != UINT64_MAX, "a texture gets an index");
    ok = check(device.bindlessIndex(image.view, false).value == index, "asking twice") && ok;
    ok = check(!!device.bindlessIndex(image.view, true), "a writable index") && ok;
    ok = check(device.bindlessIndex(image.view, false).value == index, "asking again") && ok;
    ok = check(device.bindlessIndex(other.view, false).value != index, "its own index") && ok;
    ok = check(reportsError(log,
                            [&] {
                                return !device.bindlessIndex(sf::TextureViewHandle{}, false) &&
                                       !device.bindlessIndex(sf::SamplerHandle{}) &&
                                       !device.bindlessIndex(sf::BufferHandle{}, 4, false);
                            }),
               "null handles have no index") &&
         ok;

    // frames can still be using it straight after destroy()
    ok = check(device.beginFrame() == sf::Result::Ok, "beginFrame") && ok;
    destroyImage(device, image);
    const Image early = makeImage(device, 1, sf::TextureUsage::Sampled);
    ok = check(device.bindlessIndex(early.view, false).value != index, "reused too early") && ok;
    device.endFrame();
    for (int i = 0; i < 4; ++i) {
        ok = check(device.beginFrame() == sf::Result::Ok, "beginFrame") && ok;
        device.endFrame();
    }
    const Image late = makeImage(device, 1, sf::TextureUsage::Sampled);
    // Metal picks its own
    const bool isMetal = device.caps().backend == sf::Backend::Metal;
    ok = check(isMetal || device.bindlessIndex(late.view, false).value == index, "never reused") &&
         ok;
    for (const Image& item : {other, early, late}) destroyImage(device, item);
    return ok;
}

struct Dispatch {
    ProgramLayout layout;
    sf::PipelineHandle pipeline;
    sf::BindGroupHandle group;
};

bool makeDispatch(sf::Device& device, const sf::ShaderProgram& program, sf::BufferHandle items,
                  Dispatch* out) {
    if (!check(program.bindless && program.pushConstantBytes == sizeof(Push), "reflection") ||
        !check(out->layout.init(device, program) == sf::Result::Ok, "layout")) {
        return false;
    }
    sf::ComputePipelineDesc desc;
    desc.name = "bindless";
    desc.shader = shaderCode(program, sf::ShaderStage::Compute);
    desc.layout = out->layout.pipelineLayout();
    desc.workgroupSize[0] = kThreads;
    sf::BindGroupEntry entries[1];
    entries[0].buffer = items;
    sf::BindGroupDesc group;
    group.name = "bindless";
    group.layout = out->layout.group(0);
    group.entries = entries;
    return check(device.createComputePipeline(desc, &out->pipeline) == sf::Result::Ok,
                 "pipeline") &&
           check(device.createBindGroup(group, &out->group) == sf::Result::Ok, "bind group");
}

// every thread reads its own texture, sampler and buffer, and writes through handles too
bool testShader(sf::Device& device, const sf::ShaderProgram& program) {
    std::vector<Image> images;
    std::vector<sf::BufferHandle> buffers;
    std::vector<Item> items(kItems);
    std::vector<sf::SamplerHandle> samplers(2);
    sf::SamplerDesc samplerDesc;
    samplerDesc.minFilter = sf::Filter::Nearest;
    bool ok = true;
    for (sf::SamplerHandle& sampler : samplers) {
        ok = check(device.createSampler(samplerDesc, &sampler) == sf::Result::Ok, "sampler") && ok;
    }
    {
        GpuUpload uploads(device);
        for (uint32_t i = 0; i < kItems; ++i) {
            images.push_back(
                makeImage(device, 1, sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst));
            const uint8_t texel[4] = {static_cast<uint8_t>(i * 10), 1, 2, 255};
            uploads.texture(images[i].texture, texel, 1, 1, 1);
            createStorageBuffer(device, "bindless numbers", kThreads, &buffers.emplace_back());
            std::vector<uint32_t> numbers(kThreads);
            for (uint32_t k = 0; k < kThreads; ++k) numbers[k] = i * 1000 + k * 100000;
            uploads.buffer(buffers[i], numbers.data(), kThreads * sizeof(uint32_t),
                           sf::Access::ComputeRead);
            items[i].image = device.bindlessIndex(images[i].view, false).value;
            items[i].nearest = device.bindlessIndex(samplers[i % 2]).value;
            items[i].numbers = device.bindlessIndex(buffers[i], 4, false).value;
        }
    }
    sf::BufferHandle itemBuffer;
    sf::BufferHandle output;
    createStorageBuffer(device, "bindless items", kItems * sizeof(Item) / 4, &itemBuffer);
    createStorageBuffer(device, "bindless output", kThreads, &output);
    {
        GpuUpload uploads(device);
        uploads.buffer(itemBuffer, items.data(), kItems * sizeof(Item), sf::Access::ComputeRead);
        ok = check(uploads.finish() == sf::Result::Ok, "upload") && ok;
    }
    const Image picture = makeImage(device, kThreads, sf::TextureUsage::Storage);

    Dispatch dispatch;
    ok = makeDispatch(device, program, itemBuffer, &dispatch) && ok;
    if (ok && check(device.beginFrame() == sf::Result::Ok, "beginFrame")) {
        sf::CommandList* cmd = device.beginCommands("bindless");
        sf::BufferBarrier written[1];
        written[0].buffer = output;
        written[0].after = sf::Access::ComputeWrite;
        sf::TextureBarrier drawn[1];
        drawn[0].texture = picture.texture;
        drawn[0].after = sf::Access::ComputeWrite;
        cmd->barrier(written, drawn);
        sf::ComputePassDesc pass;
        pass.name = "bindless";
        cmd->beginComputePass(pass);
        cmd->setPipeline(dispatch.pipeline);
        cmd->setBindGroup(0, dispatch.group);
        Push push;
        push.output = device.bindlessIndex(output, 4, true).value;
        push.picture = device.bindlessIndex(picture.view, true).value;
        cmd->setPushConstants(&push, sizeof(push));
        cmd->dispatch(1, 1, 1);
        cmd->endComputePass();
        sf::CommandList* const lists[] = {cmd};
        ok = check(device.submit(lists) == sf::Result::Ok, "submit");
        device.endFrame();
        std::vector<uint32_t> results;
        download(device, output, sf::Access::ComputeWrite, kThreads, &results);
        ok = check(results.size() == kThreads, "download") && ok;
        for (uint32_t k = 0; ok && k < kThreads; ++k) {
            const uint32_t item = k % kItems;
            ok = check(results[k] == item * 10 + item * 1000 + k * 100000, "shader results");
        }
    }

    device.destroy(dispatch.pipeline);
    device.destroy(dispatch.group);
    dispatch.layout.shutdown(device);
    destroyImage(device, picture);
    device.destroy(output);
    device.destroy(itemBuffer);
    for (const Image& image : images) destroyImage(device, image);
    for (const sf::BufferHandle buffer : buffers) device.destroy(buffer);
    for (const sf::SamplerHandle sampler : samplers) device.destroy(sampler);
    return ok;
}

}

int main(int argc, char** argv) {
    sf::DeviceDesc desc;
    if (argc != 3 || !parseBackend(argv[2], &desc.backend)) return 2;
    Log log;
    desc.log = onLog;
    desc.adapterName = testAdapter();
    desc.logUser = &log;
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = createDeviceNow(desc, &result);
    if (result == sf::Result::Unsupported) return kSkipped;
    if (!device) return 1;
    const char* name = backendName(desc.backend);
    bool ok = true;
    if (sf::hasAny(device->caps().features, sf::Feature::Bindless)) {
        std::printf("%s has bindless\n", name);
        sf::ShaderCompiler compiler(argv[1]);
        sf::ShaderProgram program;
        std::string messages;
        ok = compiler.compile(desc.backend, "rhi_bindless", &program, &messages);
        std::fprintf(stderr, "%s", messages.c_str());
        ok = testIndices(*device, log) && ok;
        ok = ok && testShader(*device, program);
    } else {
        std::printf("%s has no bindless\n", name);
        ok = testWithout(*device, log);
    }
    sf::destroyDevice(device);
    return ok && log.errors == 0 ? 0 : 1;
}
