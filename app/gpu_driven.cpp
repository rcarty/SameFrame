#include "gpu_driven.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <utility>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

constexpr const char* kShaders[] = {"gpu_driven_cull", "gpu_driven_pyramid", "gpu_driven_draw"};
constexpr uint32_t kBuckets = kRingMeshes * kRingLods;
constexpr uint32_t kPasses = 2;
constexpr uint32_t kMaxLevels = 16;
constexpr uint32_t kPyramidGroupSize = 8;
constexpr uint32_t kReadbacks = 4;
constexpr uint64_t kCountBytes = uint64_t{kBuckets} * kPasses * sizeof(uint32_t);
constexpr uint32_t kDrawBytes = kBuckets * sizeof(sf::DrawIndexedArgs);

// matches Frame in gpu_driven_common.slang
struct FrameConstants {
    sf::Mat4 clipFromWorld;
    sf::Vec4 viewRows[3];
    sf::Vec4 eye;
    sf::Vec4 right;
    sf::Vec4 up;
    sf::Vec4 forward;
    float sides[4];
    float projection[4];
    uint32_t screen[4];
    uint32_t levels[kMaxLevels][4];
    float bands[kRingBands][2];
};

// matches Material in gpu_driven_draw.slang
struct Material {
    uint64_t color = 0;
    uint64_t smooth = 0;
    float tint[4] = {};
};
static_assert(sizeof(Material) == 32);

uint32_t groupsFor(uint32_t threads, uint32_t groupSize) {
    return (threads + groupSize - 1) / groupSize;
}

void fillCamera(const sf::Camera& camera, uint32_t width, uint32_t height, FrameConstants* out) {
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const sf::CameraMatrices matrices = sf::cameraMatrices(camera, aspect);
    out->clipFromWorld = matrices.viewProj;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) {
            out->viewRows[row].Elements[column] = matrices.view.Elements[column][row];
        }
    }
    const float x = matrices.proj.Elements[0][0];
    const float y = matrices.proj.Elements[1][1];
    out->right = sf::vec4(camera.right() * (1.0f / x), 0.0f);
    out->up = sf::vec4(camera.up() * (1.0f / y), 0.0f);
    out->forward = sf::vec4(camera.forward(), 0.0f);
    out->sides[0] = x / std::sqrt(1.0f + x * x);
    out->sides[1] = 1.0f / std::sqrt(1.0f + x * x);
    out->sides[2] = y / std::sqrt(1.0f + y * y);
    out->sides[3] = 1.0f / std::sqrt(1.0f + y * y);
    out->projection[0] = x;
    out->projection[1] = y;
    out->projection[2] = camera.nearPlane;
    out->projection[3] = y * static_cast<float>(height) * 0.5f;
}

sf::Result createKernel(sf::Device& device, const sf::ShaderProgram& program,
                        const ProgramLayout& layout, const char* name, sf::PipelineHandle* out) {
    const sf::ShaderEntryPoint* entry = program.find(name);
    if (!entry) return sf::Result::InvalidArgument;
    sf::ComputePipelineDesc desc;
    desc.name = name;
    desc.shader = shaderCode(program, name);
    desc.layout = layout.pipelineLayout();
    std::copy(std::begin(entry->workgroupSize), std::end(entry->workgroupSize), desc.workgroupSize);
    return device.createComputePipeline(desc, out);
}

bool hasEntries(const sf::ShaderProgram& program, size_t count) {
    return program.groups.size() == 1 && program.groups[0].entries.size() == count;
}

}

sf::Span<const char* const> GpuDriven::shaders() const { return kShaders; }

void GpuDriven::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    sf::lookAt(camera, sf::vec3(-0.75f, -0.13f, -1.0f));
    orbit.focus(camera, sf::vec3(20.0f, 0.0f, 104.0f), 22.0f);
}

sf::Result GpuDriven::init(sf::Device& device) {
    device_ = &device;
    scene_ = makeRingScene(objectCount_);
    sf::Result result = uploadScene(device);
    if (result == sf::Result::Ok) result = createWorkBuffers(device);
    if (result == sf::Result::Ok) result = createTextures(device);
    return result == sf::Result::Ok ? createMaterials(device) : result;
}

sf::Result GpuDriven::uploadScene(sf::Device& device) {
    GpuUpload upload(device);
    const auto create = [&](const char* name, const auto& items, sf::BufferUsage usage,
                            sf::Access access, sf::BufferHandle* out) {
        sf::BufferDesc desc;
        desc.name = name;
        desc.size = items.size() * sizeof(items[0]);
        desc.usage = usage | sf::BufferUsage::CopyDst;
        const sf::Result result = device.createBuffer(desc, out);
        return result == sf::Result::Ok ? upload.buffer(*out, items.data(), desc.size, access)
                                        : result;
    };
    sf::Result result = create("ring vertices", scene_->vertices, sf::BufferUsage::Vertex,
                               sf::Access::VertexRead, &vertices_);
    if (result != sf::Result::Ok) return result;
    result = create("ring indices", scene_->indices, sf::BufferUsage::Index, sf::Access::IndexRead,
                    &indices_);
    if (result != sf::Result::Ok) return result;
    result = create("ring objects", scene_->objects, sf::BufferUsage::Storage,
                    sf::Access::ComputeRead | sf::Access::GraphicsRead, &objects_);
    if (result != sf::Result::Ok) return result;
    result = create("ring meshes", scene_->meshes, sf::BufferUsage::Storage,
                    sf::Access::ComputeRead, &meshes_);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result GpuDriven::createWorkBuffers(sf::Device& device) {
    const auto count = static_cast<uint32_t>(scene_->objects.size());
    const struct {
        const char* name;
        uint64_t size;
        sf::BufferUsage usage;
        sf::BufferHandle* out;
    } buffers[] = {
        {"ring seen", uint64_t{count} * 4, sf::BufferUsage::CopyDst, &seen_},
        {"ring counts", kCountBytes, sf::BufferUsage::CopySrc, &counts_},
        {"ring instances", uint64_t{scene_->instanceRoom} * 4, sf::BufferUsage::Vertex,
         &instances_},
        {"ring draws", uint64_t{kDrawBytes} * kPasses, sf::BufferUsage::Indirect, &draws_},
        {"ring draw counts", sizeof(uint32_t) * kPasses, sf::BufferUsage::Indirect, &drawCounts_},
    };
    for (const auto& buffer : buffers) {
        sf::BufferDesc desc;
        desc.name = buffer.name;
        desc.size = buffer.size;
        desc.usage = sf::BufferUsage::Storage | buffer.usage;
        const sf::Result result = device.createBuffer(desc, buffer.out);
        if (result != sf::Result::Ok) return result;
    }
    readbacks_.resize(kReadbacks);
    for (Readback& readback : readbacks_) {
        readback.demo = this;
        sf::BufferDesc desc;
        desc.name = "ring readback";
        desc.size = kCountBytes;
        desc.usage = sf::BufferUsage::CopyDst;
        desc.memory = sf::Memory::Readback;
        const sf::Result result = device.createBuffer(desc, &readback.buffer);
        if (result != sf::Result::Ok) return result;
    }
    // nothing has been seen yet
    const std::vector<uint32_t> zeros(count);
    GpuUpload upload(device);
    const sf::Result result =
        upload.buffer(seen_, zeros.data(), uint64_t{count} * 4, sf::Access::ComputeWrite);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result GpuDriven::createTextures(sf::Device& device) {
    const bool bindless = sf::hasAny(device.caps().features, sf::Feature::Bindless);
    const auto count = static_cast<uint32_t>(scene_->textures.size());
    const uint32_t layers = bindless ? 1 : count;
    textures_.resize(bindless ? count : 1);
    for (Texture& texture : textures_) {
        sf::TextureDesc desc;
        desc.name = "ring colour";
        desc.kind = bindless ? sf::TextureKind::Tex2D : sf::TextureKind::Tex2DArray;
        desc.format = sf::Format::RGBA8UnormSrgb;
        desc.size = {kRingTextureSize, kRingTextureSize, layers};
        desc.mipCount = scene_->mipCount;
        desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
        sf::Result result = device.createTexture(desc, &texture.texture);
        if (result != sf::Result::Ok) return result;
        sf::TextureViewDesc view;
        view.texture = texture.texture;
        view.kind = desc.kind;
        result = device.createTextureView(view, &texture.view);
        if (result != sf::Result::Ok) return result;
    }
    sf::SamplerDesc samplerDesc;
    samplerDesc.maxAnisotropy = maxAnisotropy_;
    sf::Result result = device.createSampler(samplerDesc, &sampler_);
    if (result != sf::Result::Ok) return result;

    GpuUpload upload(device);
    for (uint32_t i = 0; i < count; ++i) {
        result = upload.texture(textures_[i / layers].texture, scene_->textures[i].pixels.data(),
                                kRingTextureSize, kRingTextureSize, scene_->mipCount, i % layers);
        if (result != sf::Result::Ok) return result;
    }
    return upload.finish();
}

sf::Result GpuDriven::createMaterials(sf::Device& device) {
    std::vector<Material> materials(scene_->textures.size());
    for (size_t i = 0; i < materials.size(); ++i) {
        const float(&tint)[4] = scene_->textures[i].tint;
        std::copy(std::begin(tint), std::end(tint), materials[i].tint);
        // without bindless the material's number picks a layer of the array
        if (textures_.size() == 1) continue;
        const sf::BindlessIndex color = device.bindlessIndex(textures_[i].view, false);
        const sf::BindlessIndex smooth = device.bindlessIndex(sampler_);
        if (!color || !smooth) return sf::Result::OutOfMemory;
        materials[i].color = color.value;
        materials[i].smooth = smooth.value;
    }
    sf::BufferDesc desc;
    desc.name = "ring materials";
    desc.size = materials.size() * sizeof(Material);
    desc.usage = sf::BufferUsage::Storage | sf::BufferUsage::CopyDst;
    sf::Result result = device.createBuffer(desc, &materials_);
    if (result != sf::Result::Ok) return result;
    GpuUpload upload(device);
    result = upload.buffer(materials_, materials.data(), desc.size, sf::Access::GraphicsRead);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result GpuDriven::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                 sf::Format format) {
    Pipelines next;
    sf::BindGroupHandle cullGroup;
    sf::BindGroupHandle pyramidGroup;
    sf::Result result = createCulling(device, programs[0], &next);
    if (result == sf::Result::Ok) result = createPyramid(device, programs[1], &next);
    if (result == sf::Result::Ok) result = createDrawing(device, programs[2], format, &next);
    if (result == sf::Result::Ok && pyramid_) {
        result = createSizedGroups(device, next, &cullGroup, &pyramidGroup);
    }
    if (result != sf::Result::Ok) {
        destroy(device, next);
        return result;
    }
    destroy(device, pipelines_);
    device.destroy(cullGroup_);
    device.destroy(pyramidGroup_);
    pipelines_ = std::move(next);
    cullGroup_ = cullGroup;
    pyramidGroup_ = pyramidGroup;
    return sf::Result::Ok;
}

sf::Result GpuDriven::createCulling(sf::Device& device, const sf::ShaderProgram& program,
                                    Pipelines* out) {
    if (!hasEntries(program, 10) || program.groups[0].entries[2].structStride != sizeof(RingObject))
        return sf::Result::InvalidArgument;
    const auto freeze = std::find_if(program.params.begin(), program.params.end(),
                                     [](const auto& param) { return param.name == "freeze"; });
    if (freeze == program.params.end()) return sf::Result::InvalidArgument;
    out->freezeOffset = freeze->offset;
    out->cullParamsBytes = program.paramsBytes;
    sf::Result result = out->cullLayout.init(device, program);
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->cullLayout, "resetMain", &out->reset);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->cullLayout, "cullMain", &out->cull);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->cullLayout, "drawsMain", &out->draws);
    }
    return result;
}

sf::Result GpuDriven::createPyramid(sf::Device& device, const sf::ShaderProgram& program,
                                    Pipelines* out) {
    if (!hasEntries(program, 2)) return sf::Result::InvalidArgument;
    // WebGPU can't filter depth
    sf::ShaderProgram layout;
    layout.groups = program.groups;
    layout.groups[0].entries[0].sampleType = sf::SampleType::UnfilterableFloat;
    layout.pushConstantBytes = program.pushConstantBytes;
    layout.pushConstantNativeSlot = program.pushConstantNativeSlot;
    sf::Result result = out->pyramidLayout.init(device, layout);
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->pyramidLayout, "firstMain", &out->firstLevel);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->pyramidLayout, "nextMain", &out->nextLevel);
    }
    return result;
}

sf::Result GpuDriven::createDrawing(sf::Device& device, const sf::ShaderProgram& program,
                                    sf::Format format, Pipelines* out) const {
    const bool bindless = textures_.size() > 1;
    if (!hasEntries(program, bindless ? 4 : 6) ||
        program.groups[0].entries[3].structStride != sizeof(Material)) {
        return sf::Result::InvalidArgument;
    }
    out->encodeSrgb = format != sf::Format::RGBA8UnormSrgb && format != sf::Format::BGRA8UnormSrgb;
    sf::Result result = out->drawLayout.init(device, program);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry entries[6];
    for (uint32_t i = 0; i < 6; ++i) entries[i].slot = i;
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(FrameConstants);
    entries[2].buffer = objects_;
    entries[3].buffer = materials_;
    entries[4].texture = textures_[0].view;
    entries[5].sampler = sampler_;
    sf::BindGroupDesc group;
    group.name = "ring drawing";
    group.layout = out->drawLayout.group(0);
    group.entries = {entries, program.groups[0].entries.size()};
    result = device.createBindGroup(group, &out->drawGroup);
    if (result != sf::Result::Ok) return result;

    sf::VertexBufferLayout buffers[2];
    buffers[0].stride = sizeof(RingVertex);
    buffers[1].stride = sizeof(uint32_t);
    buffers[1].perInstance = true;
    sf::VertexAttribute attributes[3];
    attributes[0].format = sf::Format::RGB32Float;
    attributes[0].offset = offsetof(RingVertex, position);
    attributes[0].semantic = "POSITION";
    attributes[1].location = 1;
    attributes[1].format = sf::Format::RGB32Float;
    attributes[1].offset = offsetof(RingVertex, normal);
    attributes[1].semantic = "NORMAL";
    attributes[2].location = 2;
    attributes[2].bufferSlot = 1;
    attributes[2].format = sf::Format::R32Uint;
    attributes[2].semantic = "INSTANCE";
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "ring objects";
    desc.vertex = shaderCode(program, "vertexMain");
    desc.fragment = shaderCode(program, "fragmentMain");
    desc.layout = out->drawLayout.pipelineLayout();
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    result = device.createRenderPipeline(desc, &out->objects);
    if (result != sf::Result::Ok) return result;
    desc.name = "ring sky";
    desc.vertex = shaderCode(program, "skyVertex");
    desc.fragment = shaderCode(program, "skyFragment");
    desc.vertexBuffers = {};
    desc.vertexAttributes = {};
    desc.cull = sf::CullMode::None;
    desc.depthWrite = false;
    desc.depthCompare = sf::CompareOp::GreaterEqual;
    return device.createRenderPipeline(desc, &out->sky);
}

sf::Result GpuDriven::createSizedGroups(sf::Device& device, const Pipelines& pipelines,
                                        sf::BindGroupHandle* cull,
                                        sf::BindGroupHandle* pyramid) const {
    sf::BindGroupEntry entries[10];
    for (uint32_t i = 0; i < 10; ++i) entries[i].slot = i;
    entries[0].buffer = device.transientBuffer();
    entries[0].size = pipelines.cullParamsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(FrameConstants);
    entries[2].buffer = objects_;
    entries[3].buffer = meshes_;
    entries[4].buffer = pyramid_;
    entries[5].buffer = seen_;
    entries[6].buffer = counts_;
    entries[7].buffer = instances_;
    entries[8].buffer = draws_;
    entries[9].buffer = drawCounts_;
    sf::BindGroupDesc desc;
    desc.name = "ring culling";
    desc.layout = pipelines.cullLayout.group(0);
    desc.entries = entries;
    sf::Result result = device.createBindGroup(desc, cull);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry depthEntries[2];
    depthEntries[0].texture = depth_.view;
    depthEntries[1].slot = 1;
    depthEntries[1].buffer = pyramid_;
    desc.name = "ring pyramid";
    desc.layout = pipelines.pyramidLayout.group(0);
    desc.entries = depthEntries;
    result = device.createBindGroup(desc, pyramid);
    if (result != sf::Result::Ok) device.destroy(*cull);
    return result;
}

void GpuDriven::destroy(sf::Device& device, Pipelines& pipelines) {
    for (const sf::PipelineHandle pipeline :
         {pipelines.reset, pipelines.cull, pipelines.draws, pipelines.firstLevel,
          pipelines.nextLevel, pipelines.objects, pipelines.sky}) {
        device.destroy(pipeline);
    }
    device.destroy(pipelines.drawGroup);
    pipelines.cullLayout.shutdown(device);
    pipelines.pyramidLayout.shutdown(device);
    pipelines.drawLayout.shutdown(device);
}

sf::Result GpuDriven::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroySized(device);
    sf::TextureDesc depthDesc;
    depthDesc.name = "ring depth";
    depthDesc.format = sf::Format::Depth32Float;
    depthDesc.size = {width, height, 1};
    depthDesc.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::Sampled;
    sf::Result result = device.createTexture(depthDesc, &depth_.texture);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc viewDesc;
    viewDesc.texture = depth_.texture;
    result = device.createTextureView(viewDesc, &depth_.view);
    if (result != sf::Result::Ok) return result;

    uint32_t texels = 0;
    depthSize_.width = width;
    depthSize_.height = height;
    Level level = depthSize_;
    do {
        level.start = texels;
        level.width = (level.width + 1) / 2;
        level.height = (level.height + 1) / 2;
        texels += level.width * level.height;
        levels_.push_back(level);
    } while ((level.width > 1 || level.height > 1) && levels_.size() < kMaxLevels);
    sf::BufferDesc bufferDesc;
    bufferDesc.name = "ring depth pyramid";
    bufferDesc.size = uint64_t{texels} * sizeof(float);
    bufferDesc.usage = sf::BufferUsage::Storage;
    result = device.createBuffer(bufferDesc, &pyramid_);
    if (result != sf::Result::Ok) return result;
    return createSizedGroups(device, pipelines_, &cullGroup_, &pyramidGroup_);
}

void GpuDriven::destroySized(sf::Device& device) {
    device.destroy(cullGroup_);
    device.destroy(pyramidGroup_);
    device.destroy(pyramid_);
    device.destroy(depth_.view);
    device.destroy(depth_.texture);
    cullGroup_ = {};
    pyramidGroup_ = {};
    pyramid_ = {};
    depth_ = {};
    levels_.clear();
}

void GpuDriven::shutdown(sf::Device& device) {
    // reads that are still waiting point at this demo
    device.waitIdle();
    destroySized(device);
    destroy(device, pipelines_);
    for (const Readback& readback : readbacks_) device.destroy(readback.buffer);
    for (const sf::BufferHandle buffer : {vertices_, indices_, objects_, meshes_, materials_, seen_,
                                          counts_, instances_, draws_, drawCounts_}) {
        device.destroy(buffer);
    }
    for (const Texture& texture : textures_) {
        device.destroy(texture.view);
        device.destroy(texture.texture);
    }
    device.destroy(sampler_);
    *this = GpuDriven(objectCount_);
}

// every culling shader binds all of these as writable
void GpuDriven::waitForWrites(sf::CommandList& cmd) const {
    constexpr sf::Access kWrite = sf::Access::ComputeWrite;
    const sf::BufferBarrier barriers[] = {{seen_, kWrite, kWrite},
                                          {counts_, kWrite, kWrite},
                                          {instances_, kWrite, kWrite},
                                          {draws_, kWrite, kWrite},
                                          {drawCounts_, kWrite, kWrite}};
    cmd.barrier(barriers, {});
}

void GpuDriven::cull(sf::CommandList& cmd, uint32_t pass, const uint32_t* offsets) const {
    constexpr sf::Access kWrite = sf::Access::ComputeWrite;
    const sf::BufferBarrier before[] = {{seen_, kWrite, kWrite},
                                        {counts_, sf::Access::CopyRead | kWrite, kWrite},
                                        {instances_, sf::Access::VertexRead, kWrite},
                                        {draws_, sf::Access::IndirectRead, kWrite},
                                        {drawCounts_, sf::Access::IndirectRead, kWrite}};
    cmd.barrier(before, {});
    const auto dispatch = [&](sf::PipelineHandle pipeline, uint32_t groups) {
        cmd.setPipeline(pipeline);
        cmd.setBindGroup(0, cullGroup_, {offsets, 2});
        cmd.setPushConstants(&pass, sizeof(pass));
        cmd.dispatch(groups, 1, 1);
    };
    if (pass == 0) {
        dispatch(pipelines_.reset, groupsFor(kBuckets * kPasses, 64));
        waitForWrites(cmd);
    }
    dispatch(pipelines_.cull, groupsFor(static_cast<uint32_t>(scene_->objects.size()), 64));
    waitForWrites(cmd);
    dispatch(pipelines_.draws, groupsFor(kBuckets, 64));
    const sf::BufferBarrier after[] = {{instances_, kWrite, sf::Access::VertexRead},
                                       {draws_, kWrite, sf::Access::IndirectRead},
                                       {drawCounts_, kWrite, sf::Access::IndirectRead}};
    cmd.barrier(after, {});
}

void GpuDriven::buildPyramid(sf::CommandList& cmd) const {
    sf::BufferBarrier barrier[] = {{pyramid_, sf::Access::ComputeRead, sf::Access::ComputeWrite}};
    cmd.barrier(barrier, {});
    barrier[0].before = sf::Access::ComputeWrite;
    struct {
        Level from;
        Level to;
    } push;
    for (size_t i = 0; i < levels_.size(); ++i) {
        if (i > 0) cmd.barrier(barrier, {});
        push.from = i > 0 ? levels_[i - 1] : depthSize_;
        push.to = levels_[i];
        cmd.setPipeline(i == 0 ? pipelines_.firstLevel : pipelines_.nextLevel);
        cmd.setBindGroup(0, pyramidGroup_);
        cmd.setPushConstants(&push, sizeof(push));
        cmd.dispatch(groupsFor(push.to.width, kPyramidGroupSize),
                     groupsFor(push.to.height, kPyramidGroupSize), 1);
    }
    barrier[0].after = sf::Access::ComputeRead;
    cmd.barrier(barrier, {});
}

void GpuDriven::draw(sf::CommandList& cmd, uint32_t pass, const uint32_t* offsets,
                     const DemoTarget& target) const {
    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].load = pass == 0 ? sf::LoadOp::Clear : sf::LoadOp::Load;
    sf::RenderPassDesc desc;
    desc.name = pass == 0 ? "draw seen before" : "draw newly seen";
    desc.colors = colors;
    desc.depth.view = depth_.view;
    desc.depth.load = pass == 0 ? sf::LoadOp::Clear : sf::LoadOp::Load;
    desc.depth.store = pass == 0 ? sf::StoreOp::Store : sf::StoreOp::DontCare;
    desc.timestamps = target.timer->pass(desc.name);
    cmd.beginRenderPass(desc);
    cmd.setPipeline(pipelines_.objects);
    cmd.setBindGroup(0, pipelines_.drawGroup, {offsets, 2});
    cmd.setVertexBuffer(0, vertices_, 0);
    cmd.setVertexBuffer(1, instances_, 0);
    cmd.setIndexBuffer(indices_, 0, sf::IndexType::Uint32);
    if (sf::hasAny(device_->caps().features, sf::Feature::DrawIndirectCount)) {
        cmd.drawIndexedIndirectCount(draws_, uint64_t{pass} * kDrawBytes, drawCounts_,
                                     pass * sizeof(uint32_t), kBuckets);
    } else {
        cmd.drawIndexedIndirect(draws_, uint64_t{pass} * kDrawBytes, kBuckets);
    }
    if (pass == 1) {
        sf::DrawArgs sky;
        sky.vertexCount = 3;
        cmd.setPipeline(pipelines_.sky);
        cmd.setBindGroup(0, pipelines_.drawGroup, {offsets, 2});
        cmd.draw(sky);
    }
    cmd.endRenderPass();
}

void GpuDriven::onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    auto* readback = static_cast<Readback*>(user);
    readback->state = Readback::State::Free;
    if (result != sf::Result::Ok || size != kCountBytes) return;
    const auto* counts = static_cast<const uint32_t*>(data);
    Stats stats;
    for (uint32_t i = 0; i < kBuckets; ++i) {
        stats.objects += counts[i];
        stats.triangles += uint64_t{counts[i]} * (readback->demo->scene_->meshes[i].indexCount / 3);
    }
    readback->demo->stats_ = stats;
}

std::string GpuDriven::status() const {
    if (stats_.objects == 0) return {};
    char text[96];
    std::snprintf(text, sizeof(text), "drew %u objects, %.2f million triangles", stats_.objects,
                  static_cast<double>(stats_.triangles) / 1e6);
    return text;
}

void GpuDriven::readStats() {
    for (Readback& readback : readbacks_) {
        if (readback.state != Readback::State::Copied) continue;
        readback.state = Readback::State::Reading;
        if (device_->readBuffer(readback.buffer, 0, kCountBytes, onRead, &readback) !=
            sf::Result::Ok) {
            readback.state = Readback::State::Free;
        }
    }
}

void GpuDriven::copyStats(sf::CommandList& cmd) {
    const auto free = std::find_if(readbacks_.begin(), readbacks_.end(), [](const Readback& item) {
        return item.state == Readback::State::Free;
    });
    if (free == readbacks_.end()) return;
    const sf::BufferBarrier barriers[] = {{counts_, sf::Access::ComputeWrite, sf::Access::CopyRead},
                                          {free->buffer, sf::Access::None, sf::Access::CopyWrite}};
    cmd.barrier(barriers, {});
    cmd.copyBuffer(free->buffer, 0, counts_, 0, kCountBytes);
    free->state = Readback::State::Copied;
}

void GpuDriven::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    // the copy in the frame before has been submitted by now
    readStats();
    const std::vector<uint8_t>& cullParams = target.params[0];
    const std::vector<uint8_t>& drawParams = target.params[2];
    const sf::TransientAlloc cullMemory = cmd.allocTransient(cullParams.size());
    const sf::TransientAlloc drawMemory = cmd.allocTransient(drawParams.size());
    const sf::TransientAlloc frameMemory = cmd.allocTransient(sizeof(FrameConstants));
    sf::TextureBarrier textures[2];
    textures[0].texture = depth_.texture;
    textures[0].after = sf::Access::DepthWrite;
    textures[1].texture = target.texture;
    textures[1].after = sf::Access::ColorTarget;
    cmd.barrier({}, textures);
    if (!cullMemory.cpu || !drawMemory.cpu || !frameMemory.cpu) return;

    FrameConstants constants = {};
    fillCamera(frame.camera, target.width, target.height, &constants);
    const double seconds = static_cast<double>(frame.number) / 60.0;
    constants.eye = sf::vec4(frame.camera.position, static_cast<float>(seconds));
    constants.screen[0] = target.width;
    constants.screen[1] = target.height;
    constants.screen[2] = static_cast<uint32_t>(levels_.size());
    constants.screen[3] = pipelines_.encodeSrgb ? 1 : 0;
    std::memcpy(constants.levels, levels_.data(), levels_.size() * sizeof(Level));
    for (uint32_t i = 0; i < kRingBands; ++i) {
        const double turns = seconds * double{scene_->bandTurnsPerSecond[i]};
        const auto angle = static_cast<float>((turns - std::floor(turns)) * 2.0) * sf::kPi;
        constants.bands[i][0] = std::cos(angle);
        constants.bands[i][1] = std::sin(angle);
    }
    std::memcpy(frameMemory.cpu, &constants, sizeof(constants));
    std::memcpy(cullMemory.cpu, cullParams.data(), cullParams.size());
    std::memcpy(drawMemory.cpu, drawParams.data(), drawParams.size());
    const auto frameOffset = static_cast<uint32_t>(frameMemory.offset);
    const uint32_t cullOffsets[] = {static_cast<uint32_t>(cullMemory.offset), frameOffset};
    const uint32_t drawOffsets[] = {static_cast<uint32_t>(drawMemory.offset), frameOffset};

    // frozen frames draw the last lists again, so you can fly around and see what was culled
    uint32_t freeze = 0;
    std::memcpy(&freeze, &cullParams[pipelines_.freezeOffset], sizeof(freeze));
    const bool culling = freeze == 0 || !culled_;
    sf::ComputePassDesc pass;
    if (culling) {
        pass.name = "cull seen before";
        pass.timestamps = target.timer->pass(pass.name);
        cmd.beginComputePass(pass);
        cull(cmd, 0, cullOffsets);
        cmd.endComputePass();
    }
    draw(cmd, 0, drawOffsets, target);
    if (culling) {
        textures[0].before = sf::Access::DepthWrite;
        textures[0].after = sf::Access::ComputeRead;
        cmd.barrier({}, {textures, 1});
        pass.name = "cull the rest";
        pass.timestamps = target.timer->pass(pass.name);
        cmd.beginComputePass(pass);
        buildPyramid(cmd);
        cull(cmd, 1, cullOffsets);
        cmd.endComputePass();
        copyStats(cmd);
        culled_ = true;
    }
    textures[0].before = textures[0].after;
    textures[0].after = sf::Access::DepthWrite;
    textures[1].before = sf::Access::ColorTarget;
    cmd.barrier({}, textures);
    draw(cmd, 1, drawOffsets, target);
}
