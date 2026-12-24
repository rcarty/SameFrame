#include "sameframe/rhi.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "backend.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kCount = 1000;
constexpr uint32_t kSize = 64;

struct Params {
    uint32_t add;
    uint32_t count;
};

struct Vertex {
    float position[3];
    float uv[2];
};

struct Test {
    sf::Device* device = nullptr;
    sf::Result created = sf::Result::NotReady;
    std::string shaders;
    int failures = 0;
};

void check(Test& test, bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++test.failures;
}

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++static_cast<Test*>(user)->failures;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    auto* test = static_cast<Test*>(user);
    test->created = result;
    test->device = device;
}

template <typename T>
void onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    auto* out = static_cast<std::vector<T>*>(user);
    out->resize(size / sizeof(T));
    if (result == sf::Result::Ok) std::memcpy(out->data(), data, size);
}

sf::BufferHandle makeBuffer(Test& test, const char* name, uint64_t size, sf::BufferUsage usage,
                            sf::Memory memory = sf::Memory::Device) {
    sf::BufferDesc desc;
    desc.name = name;
    desc.size = size;
    desc.usage = usage;
    desc.memory = memory;
    sf::BufferHandle buffer;
    check(test, test.device->createBuffer(desc, &buffer) == sf::Result::Ok, name);
    return buffer;
}

struct Compute {
    sf::BindGroupLayoutHandle layout;
    sf::PipelineHandle pipeline;
};

Compute makeCompute(Test& test) {
    Compute compute;
    const bool isMetal = test.device->caps().backend == sf::Backend::Metal;
    sf::BindGroupLayoutEntry entries[3];
    for (uint32_t i = 0; i < 3; ++i) {
        entries[i].slot = i;
        entries[i].nativeSlot = isMetal ? i : 0;
        entries[i].stages = sf::ShaderStage::Compute;
        entries[i].structStride = 4;
    }
    entries[0].type = sf::BindingType::UniformBufferDynamic;
    entries[1].type = sf::BindingType::StorageBufferRead;
    entries[2].type = sf::BindingType::StorageBufferReadWrite;
    sf::BindGroupLayoutDesc layout;
    layout.name = "compute";
    layout.nativeSpace = isMetal ? 0 : 1;
    layout.entries = entries;
    check(test, test.device->createBindGroupLayout(layout, &compute.layout) == sf::Result::Ok,
          "compute layout");

    std::vector<uint8_t> code;
    readShader(test.device->caps().backend, test.shaders, "rhi_compute.computeMain", &code);
    const sf::BindGroupLayoutHandle groups[] = {compute.layout};
    sf::ComputePipelineDesc desc;
    desc.name = "compute";
    desc.shader.code = {code.data(), code.size()};
    desc.shader.entryPoint = "computeMain";
    desc.layout.groups = groups;
    desc.layout.pushConstantBytes = 4;
    desc.layout.pushConstantNativeSlot = isMetal ? 1 : 0;
    desc.workgroupSize[0] = 64;
    check(test, test.device->createComputePipeline(desc, &compute.pipeline) == sf::Result::Ok,
          "compute pipeline");
    check(test, test.device->pipelineStatus(compute.pipeline) == sf::Result::Ok, "pipeline status");
    return compute;
}

sf::BindGroupHandle makeComputeGroup(Test& test, const Compute& compute, sf::BufferHandle input,
                                     sf::BufferHandle output) {
    sf::BindGroupEntry entries[3];
    entries[0].slot = 0;
    entries[0].buffer = test.device->transientBuffer();
    entries[0].size = sf::kUniformAlignment;
    entries[1].slot = 1;
    entries[1].buffer = input;
    entries[2].slot = 2;
    entries[2].buffer = output;
    sf::BindGroupDesc desc;
    desc.name = "compute";
    desc.layout = compute.layout;
    desc.entries = entries;
    sf::BindGroupHandle group;
    check(test, test.device->createBindGroup(desc, &group) == sf::Result::Ok, "compute group");
    return group;
}

// output ends up as i * 5 + 2 * add
void recordCompute(sf::CommandList& cmd, const Compute& compute, sf::BindGroupHandle group,
                   sf::BufferHandle input, sf::BufferHandle output, sf::BufferHandle readback,
                   uint32_t add, sf::TimestampHeapHandle timer) {
    const uint64_t bytes = kCount * sizeof(uint32_t);
    const sf::TransientAlloc upload = cmd.allocTransient(bytes);
    const sf::TransientAlloc zero = cmd.allocTransient(bytes);
    const sf::TransientAlloc uniform = cmd.allocTransient(sf::kUniformAlignment);
    if (!upload.cpu || !zero.cpu || !uniform.cpu) return;
    for (uint32_t i = 0; i < kCount; ++i) static_cast<uint32_t*>(upload.cpu)[i] = i;
    std::memset(zero.cpu, 0, bytes);
    const Params params = {add, kCount};
    std::memcpy(uniform.cpu, &params, sizeof(params));

    cmd.copyBuffer(input, 0, upload.buffer, upload.offset, bytes);
    cmd.copyBuffer(output, 0, zero.buffer, zero.offset, bytes);
    sf::BufferBarrier copied[2];
    copied[0].buffer = input;
    copied[0].before = sf::Access::CopyWrite;
    copied[0].after = sf::Access::ComputeRead;
    copied[1].buffer = output;
    copied[1].before = sf::Access::CopyWrite;
    copied[1].after = sf::Access::ComputeWrite;
    cmd.barrier(copied, {});

    sf::ComputePassDesc pass;
    pass.name = "compute";
    pass.timestamps.heap = timer;
    cmd.beginComputePass(pass);
    cmd.setPipeline(compute.pipeline);
    const uint32_t offsets[] = {static_cast<uint32_t>(uniform.offset)};
    cmd.setBindGroup(0, group, offsets);
    for (uint32_t scale = 2; scale <= 3; ++scale) {
        cmd.setPushConstants(&scale, sizeof(scale));
        cmd.dispatch((kCount + 63) / 64, 1, 1);
        sf::BufferBarrier again[1];
        again[0].buffer = output;
        again[0].before = sf::Access::ComputeWrite;
        again[0].after = sf::Access::ComputeWrite;
        cmd.barrier(again, {});
    }
    cmd.endComputePass();

    sf::BufferBarrier toCopy[1];
    toCopy[0].buffer = output;
    toCopy[0].before = sf::Access::ComputeWrite;
    toCopy[0].after = sf::Access::CopyRead;
    cmd.barrier(toCopy, {});
    cmd.copyBuffer(readback, 0, output, 0, bytes);
}

bool computeMatches(const std::vector<uint32_t>& values, uint32_t add) {
    for (uint32_t i = 0; i < kCount; ++i) {
        if (values.size() != kCount || values[i] != i * 5 + add * 2) return false;
    }
    return true;
}

// four threads create resources and record, then one submit runs all the lists
void testCompute(Test& test) {
    constexpr uint32_t kThreads = 4;
    constexpr uint32_t kFrames = 5;
    sf::Device& device = *test.device;
    const Compute compute = makeCompute(test);
    const uint64_t bytes = kCount * sizeof(uint32_t);
    sf::TimestampHeapHandle timer;
    const bool timed = sf::hasAny(device.caps().features, sf::Feature::Timestamps);
    if (timed) check(test, device.createTimestampHeap(2, &timer) == sf::Result::Ok, "timestamps");

    std::vector<uint32_t> results[kFrames][kThreads];
    std::vector<uint64_t> times;
    sf::BufferHandle readbacks[kThreads];
    for (sf::BufferHandle& readback : readbacks) {
        readback =
            makeBuffer(test, "readback", bytes, sf::BufferUsage::CopyDst, sf::Memory::Readback);
    }
    for (uint32_t frame = 0; frame < kFrames; ++frame) {
        check(test, device.beginFrame() == sf::Result::Ok, "beginFrame");
        sf::CommandList* lists[kThreads] = {};
        for (sf::CommandList*& list : lists) list = device.beginCommands("compute");
        Test locals[kThreads];
        std::vector<std::thread> threads;
        for (uint32_t i = 0; i < kThreads; ++i) {
            locals[i].device = &device;
            threads.emplace_back([&, i] {
                const sf::BufferUsage usage = sf::BufferUsage::Storage | sf::BufferUsage::CopyDst;
                const sf::BufferHandle input = makeBuffer(locals[i], "input", bytes, usage);
                const sf::BufferHandle output =
                    makeBuffer(locals[i], "output", bytes, usage | sf::BufferUsage::CopySrc);
                const sf::BindGroupHandle group =
                    makeComputeGroup(locals[i], compute, input, output);
                recordCompute(*lists[i], compute, group, input, output, readbacks[i],
                              frame * 10 + i, i == 0 ? timer : sf::TimestampHeapHandle{});
                device.destroy(group);
                device.destroy(input);
                device.destroy(output);
            });
        }
        for (std::thread& thread : threads) thread.join();
        for (const Test& local : locals) test.failures += local.failures;
        sf::SubmitId id = 0;
        check(test, device.submit(lists, &id) == sf::Result::Ok, "submit");
        for (uint32_t i = 0; i < kThreads; ++i) {
            check(test,
                  device.readBuffer(readbacks[i], 0, bytes, onRead<uint32_t>, &results[frame][i]) ==
                      sf::Result::Ok,
                  "readBuffer");
        }
        // the next frame writes the same buffers, so wait for these reads
        device.endFrame();
        check(test, device.waitFor(id) == sf::Result::Ok && device.isComplete(id), "waitFor");
        check(test, device.waitIdle() == sf::Result::Ok, "waitIdle");
    }
    for (uint32_t frame = 0; frame < kFrames; ++frame) {
        for (uint32_t i = 0; i < kThreads; ++i) {
            check(test, computeMatches(results[frame][i], frame * 10 + i), "compute results");
        }
    }

    std::vector<uint8_t> tail;
    device.readBuffer(readbacks[0], 4 * 7 + 1, 3, onRead<uint8_t>, &tail);
    if (timed) device.readTimestamps(timer, 0, 2, onRead<uint64_t>, &times);
    device.waitIdle();
    check(test, tail.size() == 3 && tail[0] == 0 && tail[2] == 0, "unaligned read");
    check(test, !timed || (times.size() == 2 && times[1] >= times[0]), "timestamp order");
    // others can round the times
    const sf::Backend backend = device.caps().backend;
    const bool isExact = backend == sf::Backend::Vulkan || backend == sf::Backend::Metal;
    check(test, !timed || !isExact || times.size() != 2 || times[1] > times[0],
          "compute pass took no time");
    if (timed && times.size() == 2) {
        std::printf("compute pass took %llu ns\n",
                    static_cast<unsigned long long>(times[1] - times[0]));
    }

    for (const sf::BufferHandle readback : readbacks) device.destroy(readback);
    device.destroy(timer);
    device.destroy(compute.pipeline);
    device.destroy(compute.layout);
}

struct Target {
    sf::TextureHandle texture;
    sf::TextureViewHandle view;
};

Target makeTarget(Test& test, const char* name, sf::Format format, uint32_t size, uint32_t samples,
                  sf::TextureUsage usage) {
    sf::TextureDesc desc;
    desc.name = name;
    desc.format = format;
    desc.size = {size, size, 1};
    desc.sampleCount = samples;
    desc.usage = usage;
    Target target;
    check(test, test.device->createTexture(desc, &target.texture) == sf::Result::Ok, name);
    sf::TextureViewDesc view;
    view.texture = target.texture;
    check(test, test.device->createTextureView(view, &target.view) == sf::Result::Ok, name);
    return target;
}

sf::TextureBarrier transition(const Target& target, sf::Access before, sf::Access after) {
    sf::TextureBarrier barrier;
    barrier.texture = target.texture;
    barrier.before = before;
    barrier.after = after;
    return barrier;
}

sf::PipelineHandle makeDrawPipeline(Test& test, sf::BindGroupLayoutHandle layout, uint32_t samples,
                                    bool hasColor) {
    const sf::Backend backend = test.device->caps().backend;
    std::vector<uint8_t> vertex;
    std::vector<uint8_t> fragment;
    readShader(backend, test.shaders, "rhi_draw.vertexMain", &vertex);
    readShader(backend, test.shaders, "rhi_draw.fragmentMain", &fragment);
    sf::VertexBufferLayout buffers[1];
    buffers[0].stride = sizeof(Vertex);
    sf::VertexAttribute attributes[2];
    attributes[0].format = sf::Format::RGB32Float;
    attributes[0].semantic = "POSITION";
    attributes[1].location = 1;
    attributes[1].offset = offsetof(Vertex, uv);
    attributes[1].format = sf::Format::RG32Float;
    attributes[1].semantic = "TEXCOORD";
    sf::ColorTargetState targets[1];
    targets[0].format = sf::Format::RGBA8Unorm;
    const sf::BindGroupLayoutHandle groups[] = {layout};
    sf::RenderPipelineDesc desc;
    desc.name = "draw";
    desc.vertex.code = {vertex.data(), vertex.size()};
    desc.vertex.entryPoint = "vertexMain";
    if (hasColor) {
        desc.fragment.code = {fragment.data(), fragment.size()};
        desc.fragment.entryPoint = "fragmentMain";
        desc.colorTargets = targets;
    }
    desc.layout.groups = groups;
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    desc.sampleCount = samples;
    sf::PipelineHandle pipeline;
    check(test, test.device->createRenderPipeline(desc, &pipeline) == sf::Result::Ok,
          "draw pipeline");
    return pipeline;
}

bool pixelIs(const std::vector<uint8_t>& pixels, uint32_t x, uint32_t y, uint32_t expected) {
    const size_t at = size_t{y} * sf::kTextureRowAlignment + size_t{x} * 4;
    uint32_t found = 0;
    if (at + 4 <= pixels.size()) std::memcpy(&found, pixels.data() + at, 4);
    if (found == expected) return true;
    std::fprintf(stderr, "pixel %u,%u is %08x, expected %08x\n", x, y, found, expected);
    return false;
}

struct DrawGroup {
    sf::SamplerHandle sampler;
    sf::BindGroupLayoutHandle layout;
    sf::BindGroupHandle group;
};

DrawGroup makeDrawGroup(Test& test, const Target& image) {
    sf::Device& device = *test.device;
    DrawGroup out;
    sf::SamplerDesc samplerDesc;
    samplerDesc.minFilter = sf::Filter::Nearest;
    samplerDesc.magFilter = sf::Filter::Nearest;
    samplerDesc.mipFilter = sf::Filter::Nearest;
    check(test, device.createSampler(samplerDesc, &out.sampler) == sf::Result::Ok, "sampler");
    sf::BindGroupLayoutEntry layoutEntries[2];
    layoutEntries[0].type = sf::BindingType::SampledTexture;
    layoutEntries[0].stages = sf::ShaderStage::Fragment;
    layoutEntries[1].slot = 1;
    layoutEntries[1].nativeSlot = device.caps().backend == sf::Backend::Metal ? 1 : 0;
    layoutEntries[1].type = sf::BindingType::Sampler;
    layoutEntries[1].stages = sf::ShaderStage::Fragment;
    sf::BindGroupLayoutDesc layoutDesc;
    layoutDesc.entries = layoutEntries;
    check(test, device.createBindGroupLayout(layoutDesc, &out.layout) == sf::Result::Ok,
          "draw layout");
    sf::BindGroupEntry entries[2];
    entries[0].texture = image.view;
    entries[1].slot = 1;
    entries[1].sampler = out.sampler;
    sf::BindGroupDesc groupDesc;
    groupDesc.layout = out.layout;
    groupDesc.entries = entries;
    check(test, device.createBindGroup(groupDesc, &out.group) == sf::Result::Ok, "draw group");
    return out;
}

void destroy(sf::Device& device, const DrawGroup& draw) {
    device.destroy(draw.group);
    device.destroy(draw.layout);
    device.destroy(draw.sampler);
}

void destroy(sf::Device& device, const Target& target) {
    device.destroy(target.view);
    device.destroy(target.texture);
}

// a near textured quad on the left, drawn before a far one that covers everything
void testDraw(Test& test, bool gpuCount) {
    sf::Device& device = *test.device;
    using Usage = sf::TextureUsage;
    const Target image =
        makeTarget(test, "image", sf::Format::RGBA8Unorm, 2, 1, Usage::Sampled | Usage::CopyDst);
    const Target color =
        makeTarget(test, "color", sf::Format::RGBA8Unorm, kSize, 4, Usage::RenderTarget);
    const Target depth =
        makeTarget(test, "depth", sf::Format::Depth32Float, kSize, 4, Usage::RenderTarget);
    const Target resolved = makeTarget(test, "resolved", sf::Format::RGBA8Unorm, kSize, 1,
                                       Usage::RenderTarget | Usage::CopySrc);
    const uint64_t bytes = uint64_t{sf::kTextureRowAlignment} * kSize;
    const sf::BufferHandle readback =
        makeBuffer(test, "pixels", bytes, sf::BufferUsage::CopyDst, sf::Memory::Readback);

    const DrawGroup draw = makeDrawGroup(test, image);
    const sf::PipelineHandle pipeline = makeDrawPipeline(test, draw.layout, 4, true);

    check(test, device.beginFrame() == sf::Result::Ok, "beginFrame");
    sf::CommandList* cmd = device.beginCommands("draw");
    const sf::TransientAlloc texels = cmd->allocTransient(uint64_t{sf::kTextureRowAlignment} * 2);
    constexpr uint32_t kRed = 0xff0000ff;
    constexpr uint32_t kGreen = 0xff00ff00;
    constexpr uint32_t kBlue = 0xffff0000;
    constexpr uint32_t kWhite = 0xffffffff;
    const uint32_t rows[2][2] = {{kRed, kGreen}, {kBlue, kWhite}};
    std::memcpy(texels.cpu, rows[0], 8);
    std::memcpy(static_cast<char*>(texels.cpu) + sf::kTextureRowAlignment, rows[1], 8);
    const Vertex vertices[] = {
        {{-1, 1, 0.9f}, {0, 0}},       {{-1, -1, 0.9f}, {0, 1}},
        {{0, -1, 0.9f}, {1, 1}},       {{0, 1, 0.9f}, {1, 0}},
        {{-1, 1, 0.1f}, {0.1f, 0.1f}}, {{-1, -1, 0.1f}, {0.1f, 0.1f}},
        {{1, -1, 0.1f}, {0.1f, 0.1f}}, {{1, 1, 0.1f}, {0.1f, 0.1f}},
    };
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const sf::DrawIndexedArgs draws[] = {{6, 1, 0, 0, 0}, {6, 1, 0, 4, 0}};
    const sf::TransientAlloc vertexData = cmd->allocTransient(sizeof(vertices));
    const sf::TransientAlloc indexData = cmd->allocTransient(sizeof(indices));
    const sf::TransientAlloc drawData = cmd->allocTransient(sizeof(draws));
    const uint32_t drawCount = 2;
    const sf::TransientAlloc countData = cmd->allocTransient(sizeof(drawCount));
    std::memcpy(vertexData.cpu, vertices, sizeof(vertices));
    std::memcpy(indexData.cpu, indices, sizeof(indices));
    std::memcpy(drawData.cpu, draws, sizeof(draws));
    std::memcpy(countData.cpu, &drawCount, sizeof(drawCount));

    using sf::Access;
    const sf::TextureBarrier toCopy[] = {transition(image, Access::None, Access::CopyWrite)};
    cmd->barrier({}, toCopy);
    sf::BufferTextureCopy upload;
    upload.buffer = texels.buffer;
    upload.bufferOffset = texels.offset;
    upload.bytesPerRow = sf::kTextureRowAlignment;
    upload.texture = image.texture;
    upload.size = {2, 2, 1};
    cmd->copyBufferToTexture(upload);
    const sf::TextureBarrier toDraw[] = {
        transition(image, Access::CopyWrite, Access::GraphicsRead),
        transition(color, Access::None, Access::ColorTarget),
        transition(resolved, Access::None, Access::ColorTarget),
        transition(depth, Access::None, Access::DepthWrite),
    };
    cmd->barrier({}, toDraw);

    sf::ColorAttachment colors[1];
    colors[0].view = color.view;
    colors[0].resolve = resolved.view;
    colors[0].store = sf::StoreOp::DontCare;
    sf::RenderPassDesc pass;
    pass.name = "draw";
    pass.colors = colors;
    pass.depth.view = depth.view;
    cmd->beginRenderPass(pass);
    cmd->pushDebugGroup("quads");
    cmd->setPipeline(pipeline);
    cmd->setBindGroup(0, draw.group);
    cmd->setVertexBuffer(0, vertexData.buffer, vertexData.offset);
    cmd->setIndexBuffer(indexData.buffer, indexData.offset, sf::IndexType::Uint16);
    // leaves the bottom quarter clear
    cmd->setScissor(0, 0, kSize, kSize / 4 * 3);
    if (gpuCount) {
        cmd->drawIndexedIndirectCount(drawData.buffer, drawData.offset, countData.buffer,
                                      countData.offset, 2);
    } else {
        cmd->drawIndexedIndirect(drawData.buffer, drawData.offset, 2);
    }
    cmd->popDebugGroup();
    cmd->endRenderPass();

    const sf::TextureBarrier toRead[] = {
        transition(resolved, Access::ColorTarget, Access::CopyRead)};
    cmd->barrier({}, toRead);
    sf::BufferTextureCopy download;
    download.buffer = readback;
    download.bytesPerRow = sf::kTextureRowAlignment;
    download.texture = resolved.texture;
    download.size = {kSize, kSize, 1};
    cmd->copyTextureToBuffer(download);
    sf::CommandList* const lists[] = {cmd};
    check(test, device.submit(lists) == sf::Result::Ok, "submit");
    std::vector<uint8_t> pixels;
    device.readBuffer(readback, 0, bytes, onRead<uint8_t>, &pixels);
    device.endFrame();
    device.waitIdle();
    check(test, pixelIs(pixels, 4, 4, kRed), "top left texel");
    check(test, pixelIs(pixels, 28, 4, kGreen), "top right texel");
    check(test, pixelIs(pixels, 4, 40, kBlue), "bottom left texel");
    check(test, pixelIs(pixels, 28, 40, kWhite), "bottom right texel");
    check(test, pixelIs(pixels, 50, 20, kRed), "far quad");
    check(test, pixelIs(pixels, 50, 60, 0), "scissor");

    device.destroy(pipeline);
    destroy(device, draw);
    device.destroy(readback);
    for (const Target& target : {image, color, depth, resolved}) destroy(device, target);
}

// OpenGL on NVIDIA used to test some passes against another pass's depth
void testDepthPasses(Test& test) {
    sf::Device& device = *test.device;
    using Usage = sf::TextureUsage;
    using sf::Access;
    constexpr uint32_t kFrames = 8;
    constexpr uint32_t kMapSize = 512;
    constexpr uint32_t kRowBytes = kMapSize * 4;
    const Target white = makeTarget(test, "white", sf::Format::RGBA8Unorm, 1, 1,
                                    Usage::Sampled | Usage::RenderTarget);
    const Target color =
        makeTarget(test, "color", sf::Format::RGBA8Unorm, 300, 1, Usage::RenderTarget);
    const Target depth =
        makeTarget(test, "depth", sf::Format::Depth32Float, 300, 1, Usage::RenderTarget);
    const Target holes = makeTarget(test, "holes", sf::Format::RGBA8Unorm, kMapSize, 1,
                                    Usage::RenderTarget | Usage::CopySrc);
    Target maps[3];
    for (Target& map : maps) {
        map = makeTarget(test, "map", sf::Format::Depth32Float, kMapSize, 1, Usage::RenderTarget);
    }
    const uint64_t bytes = uint64_t{kRowBytes} * kMapSize;
    const sf::BufferHandle readback =
        makeBuffer(test, "holes", bytes, sf::BufferUsage::CopyDst, sf::Memory::Readback);
    const DrawGroup draw = makeDrawGroup(test, white);
    const sf::PipelineHandle pipeline = makeDrawPipeline(test, draw.layout, 1, true);
    const sf::PipelineHandle depthOnly = makeDrawPipeline(test, draw.layout, 1, false);

    for (uint32_t frame = 0; frame < kFrames; ++frame) {
        check(test, device.beginFrame() == sf::Result::Ok, "beginFrame");
        sf::CommandList* cmd = device.beginCommands("depth passes");
        // draws one big triangle, or only clears if there's no pipeline
        const auto pass = [&](const Target* image, const Target* map, sf::PipelineHandle with,
                              float z, sf::LoadOp load) {
            sf::TextureBarrier barriers[2];
            size_t count = 0;
            if (image) barriers[count++] = transition(*image, Access::None, Access::ColorTarget);
            const Access before = load == sf::LoadOp::Load ? Access::DepthWrite : Access::None;
            if (map) barriers[count++] = transition(*map, before, Access::DepthWrite);
            cmd->barrier({}, {barriers, count});
            sf::ColorAttachment colors[1];
            sf::RenderPassDesc desc;
            if (image) {
                colors[0].view = image->view;
                std::fill_n(colors[0].clear, 4, image == &white ? 1.0f : 0.0f);
                desc.colors = colors;
            }
            if (map) {
                desc.depth.view = map->view;
                desc.depth.load = load;
                desc.depth.store = sf::StoreOp::Store;
            }
            cmd->beginRenderPass(desc);
            if (with) {
                const Vertex vertices[] = {{{-1, 1, z}, {}}, {{-1, -3, z}, {}}, {{3, 1, z}, {}}};
                const sf::TransientAlloc data = cmd->allocTransient(sizeof(vertices));
                std::memcpy(data.cpu, vertices, sizeof(vertices));
                cmd->setPipeline(with);
                cmd->setBindGroup(0, draw.group);
                cmd->setVertexBuffer(0, data.buffer, data.offset);
                sf::DrawArgs args;
                args.vertexCount = 3;
                cmd->draw(args);
            }
            cmd->endRenderPass();
        };
        for (const Target& map : maps) pass(nullptr, &map, depthOnly, 0.5f, sf::LoadOp::Clear);
        pass(&white, nullptr, {}, 0.0f, sf::LoadOp::Clear);
        const sf::TextureBarrier toDraw[] = {
            transition(white, Access::ColorTarget, Access::GraphicsRead)};
        cmd->barrier({}, toDraw);
        // it's further away, so it only shows where the first map is missing something
        pass(&holes, &maps[0], pipeline, 0.1f, sf::LoadOp::Load);
        const sf::TextureBarrier toRead[] = {
            transition(holes, Access::ColorTarget, Access::CopyRead)};
        cmd->barrier({}, toRead);
        sf::BufferTextureCopy download;
        download.buffer = readback;
        download.bytesPerRow = kRowBytes;
        download.texture = holes.texture;
        download.size = {kMapSize, kMapSize, 1};
        cmd->copyTextureToBuffer(download);
        pass(&color, &depth, pipeline, 0.9f, sf::LoadOp::Clear);
        sf::CommandList* const lists[] = {cmd};
        check(test, device.submit(lists) == sf::Result::Ok, "submit");
        std::vector<uint32_t> pixels;
        device.readBuffer(readback, 0, bytes, onRead<uint32_t>, &pixels);
        device.endFrame();
        device.waitIdle();
        const bool whole =
            pixels.size() == size_t{kMapSize} * kMapSize &&
            std::all_of(pixels.begin(), pixels.end(), [](uint32_t pixel) { return pixel == 0; });
        check(test, whole, "each pass uses its own depth");
    }

    device.destroy(pipeline);
    device.destroy(depthOnly);
    destroy(device, draw);
    device.destroy(readback);
    for (const Target& target : {white, color, depth, holes, maps[0], maps[1], maps[2]}) {
        destroy(device, target);
    }
}

}

int main(int argc, char** argv) {
    sf::DeviceDesc desc;
    if (argc != 3 || !parseBackend(argv[2], &desc.backend)) return 2;
    Test test;
    test.shaders = argv[1];
    desc.log = onLog;
    desc.adapterName = testAdapter();
    desc.logUser = &test;
    sf::createDevice(desc, onDevice, &test);
    if (test.created == sf::Result::Unsupported) return kSkipped;
    if (!test.device) return 1;
    std::printf("%s on %s\n", backendName(desc.backend), test.device->caps().adapterName);
    // first, as the bug it looks for only shows on a new device
    testDepthPasses(test);
    testCompute(test);
    testDraw(test, false);
    if (sf::hasAny(test.device->caps().features, sf::Feature::DrawIndirectCount)) {
        testDraw(test, true);
    }
    sf::destroyDevice(test.device);
    std::printf("%d failures\n", test.failures);
    return test.failures == 0 ? 0 : 1;
}
