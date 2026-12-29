#include "mini_nanite.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <numeric>
#include <utility>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

// the order that shaders() has them in
constexpr size_t kCull = 0;
constexpr size_t kArgs = 1;
constexpr size_t kPyramid = 2;
constexpr size_t kDraw = 3;
constexpr size_t kShade = 4;
constexpr size_t kRaster = 5;
constexpr size_t kMesh = 6;

// these match mini_nanite_common.slang
constexpr uint32_t kMaxBatches = 262144;
constexpr uint32_t kMaxVisible = 262144;
constexpr uint32_t kPasses = 2;
constexpr uint32_t kGroupSize = 64;
constexpr uint32_t kBatchCount = 0;
constexpr uint32_t kHardwareCount = 3;
constexpr uint32_t kComputeCount = 4;
constexpr uint32_t kHardwareTriangles = 7;
constexpr uint32_t kComputeTriangles = 8;
constexpr uint32_t kInstanceCount = 9;
constexpr uint32_t kCounts = 10;

struct Batch {
    uint32_t instance = 0;
    uint32_t firstCluster = 0;
    uint32_t clusters[2] = {};
};

struct Visible {
    uint32_t instance = 0;
    uint32_t cluster = 0;
};

// matches mini_nanite_args.slang
struct Args {
    sf::DispatchArgs clusters;
    sf::DispatchArgs raster;
    sf::DispatchArgs mesh;
    sf::DispatchArgs later;
    sf::DrawIndexedArgs draw;
    uint32_t padding[3] = {};
};
static_assert(sizeof(Args) == 80);

struct Push {
    uint32_t pass = 0;
    uint32_t step = 0;
};

constexpr uint32_t kPyramidGroupSize = 8;
constexpr uint32_t kReadbacks = 4;
constexpr uint64_t kCountBytes = uint64_t{kCounts} * sizeof(uint32_t);
constexpr sf::Format kIdFormat = sf::Format::R32Uint;
constexpr size_t kGeometryEntries = 7;

uint32_t groupsFor(uint32_t threads, uint32_t groupSize) {
    return (threads + groupSize - 1) / groupSize;
}

uint32_t switchAt(const std::vector<uint8_t>& params, uint32_t offset) {
    uint32_t value = 0;
    std::memcpy(&value, &params[offset], sizeof(value));
    return value;
}

bool hasEntries(const sf::ShaderProgram& program, size_t group, size_t count) {
    return program.groups.size() > group && program.groups[group].entries.size() == count;
}

// WebGPU can't filter depth
sf::ShaderProgram withPlainDepth(const sf::ShaderProgram& program, size_t group, size_t entry) {
    sf::ShaderProgram layout;
    layout.groups = program.groups;
    layout.groups[group].entries[entry].sampleType = sf::SampleType::UnfilterableFloat;
    layout.pushConstantBytes = program.pushConstantBytes;
    layout.pushConstantNativeSlot = program.pushConstantNativeSlot;
    return layout;
}

sf::Result createBindGroup(sf::Device& device, const char* name, sf::BindGroupLayoutHandle layout,
                           sf::Span<sf::BindGroupEntry> entries, sf::BindGroupHandle* out) {
    for (uint32_t i = 0; i < entries.count; ++i) entries[i].slot = i;
    sf::BindGroupDesc desc;
    desc.name = name;
    desc.layout = layout;
    desc.entries = {entries.data, entries.count};
    return device.createBindGroup(desc, out);
}

}

sf::Span<const char* const> MiniNanite::shaders() const {
    static constexpr const char* kBasic[] = {"mini_nanite_cull",    "mini_nanite_args",
                                             "mini_nanite_pyramid", "mini_nanite_draw",
                                             "mini_nanite_shade",   "mini_nanite_raster"};
    static constexpr const char* kFull[] = {
        "mini_nanite_cull",  "mini_nanite_args",     "mini_nanite_pyramid", "mini_nanite_draw",
        "mini_nanite_shade", "mini_nanite_raster64", "mini_nanite_mesh"};
    static constexpr const char* kMeshOnly[] = {
        "mini_nanite_cull",  "mini_nanite_args",   "mini_nanite_pyramid", "mini_nanite_draw",
        "mini_nanite_shade", "mini_nanite_raster", "mini_nanite_mesh"};
    if (hasAtomic64_) return {kFull, std::size(kFull) - (hasMeshes_ ? 0 : 1)};
    if (hasMeshes_) return kMeshOnly;
    return kBasic;
}

void MiniNanite::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    sf::lookAt(camera, sf::vec3(-2.3f, -2.4f, -4.9f));
    orbit.focus(camera, sf::vec3(-0.8f, 0.2f, -1.5f), 5.9f);
}

sf::Result MiniNanite::init(sf::Device& device) {
    device_ = &device;
    const sf::Feature features = device.caps().features;
    hasMeshes_ = sf::hasAny(features, sf::Feature::MeshShader);
    // Slang can't write these for WebGPU yet
    hasAtomic64_ = sf::hasAny(features, sf::Feature::Atomic64MinMax) &&
                   device.caps().backend != sf::Backend::WebGPU;
    scene_ = makeNaniteScene(instanceCount_, detail_);
    const sf::Result result = uploadScene(device);
    return result == sf::Result::Ok ? createWorkBuffers(device) : result;
}

sf::Result MiniNanite::uploadScene(sf::Device& device) {
    constexpr sf::BufferUsage kUsage = sf::BufferUsage::Storage;
    constexpr sf::Access kRead = sf::Access::ComputeRead | sf::Access::GraphicsRead;
    GpuUpload upload(device);
    sf::Result result =
        upload.create("nanite instances", scene_->instances, kUsage, kRead, &instances_);
    if (result != sf::Result::Ok) return result;
    result = upload.create("nanite sculptures", scene_->sculptures, kUsage, kRead, &sculptures_);
    if (result != sf::Result::Ok) return result;
    result = upload.create("nanite clusters", scene_->clusters, kUsage, kRead, &clusters_);
    if (result != sf::Result::Ok) return result;
    result = upload.create("nanite vertices", scene_->vertices, kUsage, kRead, &vertices_);
    if (result != sf::Result::Ok) return result;
    result = upload.create("nanite triangles", scene_->triangles, kUsage, kRead, &triangles_);
    if (result != sf::Result::Ok) return result;
    std::vector<uint32_t> numbers(size_t{kClusterTriangles} * 3);
    std::iota(numbers.begin(), numbers.end(), 0);
    result =
        upload.create("nanite corners", numbers, sf::BufferUsage::Index | sf::BufferUsage::Vertex,
                      sf::Access::IndexRead | sf::Access::VertexRead, &corners_);
    if (result != sf::Result::Ok) return result;
    numbers.resize(kMaxVisible);
    std::iota(numbers.begin(), numbers.end(), 0);
    result = upload.create("nanite numbers", numbers, sf::BufferUsage::Vertex,
                           sf::Access::VertexRead, &numbers_);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result MiniNanite::createWorkBuffers(sf::Device& device) {
    const struct {
        const char* name;
        uint64_t size;
        sf::BufferUsage usage;
        sf::BufferHandle* out;
    } buffers[] = {
        {"nanite batches", sizeof(Batch) * kMaxBatches * kPasses, sf::BufferUsage::None, &batches_},
        {"nanite later", scene_->instances.size() * sizeof(uint32_t), sf::BufferUsage::None,
         &later_},
        {"nanite visible", sizeof(Visible) * kMaxVisible * 2, sf::BufferUsage::None, &visible_},
        {"nanite counts", kCountBytes, sf::BufferUsage::CopySrc, &counts_},
        {"nanite args", sizeof(Args) * kPasses, sf::BufferUsage::Indirect, &args_},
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
        desc.name = "nanite readback";
        desc.size = kCountBytes;
        desc.usage = sf::BufferUsage::CopyDst;
        desc.memory = sf::Memory::Readback;
        const sf::Result result = device.createBuffer(desc, &readback.buffer);
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

sf::Result MiniNanite::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                  sf::Format format) {
    Pipelines next;
    SizedGroups groups;
    sf::Result result = createCulling(device, programs[kCull], &next);
    if (result == sf::Result::Ok) result = createArgs(device, programs[kArgs], &next);
    if (result == sf::Result::Ok) result = createPyramid(device, programs[kPyramid], &next);
    if (result == sf::Result::Ok) result = createDrawing(device, programs[kDraw], &next);
    if (result == sf::Result::Ok) result = createShading(device, programs[kShade], format, &next);
    if (result == sf::Result::Ok) result = createRaster(device, programs[kRaster], &next);
    if (result == sf::Result::Ok && hasMeshes_) {
        result = createMeshDrawing(device, programs[kMesh], &next);
    }
    if (result == sf::Result::Ok && pyramid_) result = createSizedGroups(device, next, &groups);
    if (result != sf::Result::Ok) {
        destroy(device, groups);
        destroy(device, next);
        return result;
    }
    destroy(device, pipelines_);
    destroy(device, sizedGroups_);
    pipelines_ = std::move(next);
    sizedGroups_ = groups;
    return sf::Result::Ok;
}

sf::Result MiniNanite::createCulling(sf::Device& device, const sf::ShaderProgram& program,
                                     Pipelines* out) {
    if (!hasEntries(program, 0, 10) ||
        program.groups[0].entries[2].structStride != sizeof(SculptureInstance) ||
        program.groups[0].entries[3].structStride != sizeof(Sculpture) ||
        program.groups[0].entries[4].structStride != sizeof(Cluster) ||
        !findParam(program, "freeze", sf::ParamType::Uint, &out->freezeOffset) ||
        !findParam(program, "occlusion", sf::ParamType::Uint, &out->occlusionOffset) ||
        !findParam(program, "computeRaster", sf::ParamType::Uint, &out->computeRasterOffset)) {
        return sf::Result::InvalidArgument;
    }
    out->cullParamsBytes = program.paramsBytes;
    const ProgramLayout& layout = out->cullLayout;
    sf::Result result = out->cullLayout.init(device, program);
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "resetMain", &out->reset);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "instancesMain", &out->instances);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "clustersMain", &out->clusters);
    }
    return result;
}

sf::Result MiniNanite::createArgs(sf::Device& device, const sf::ShaderProgram& program,
                                  Pipelines* out) const {
    sf::Result result = out->argsLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[2];
    entries[0].buffer = counts_;
    entries[1].buffer = args_;
    result = createGroup(device, program, out->argsLayout, entries, &out->argsGroup);
    if (result != sf::Result::Ok) return result;
    return createKernel(device, program, out->argsLayout, "argsMain", &out->args);
}

sf::Result MiniNanite::createPyramid(sf::Device& device, const sf::ShaderProgram& program,
                                     Pipelines* out) {
    if (!hasEntries(program, 0, 3)) return sf::Result::InvalidArgument;
    const ProgramLayout& layout = out->pyramidLayout;
    sf::Result result = out->pyramidLayout.init(device, withPlainDepth(program, 0, 0));
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "firstMain", &out->firstLevel);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "nextMain", &out->nextLevel);
    }
    return result;
}

sf::Result MiniNanite::createGeometry(sf::Device& device, const sf::ShaderProgram& program,
                                      const ProgramLayout& layout, size_t index,
                                      sf::BindGroupHandle* out) const {
    if (!hasEntries(program, index, kGeometryEntries)) return sf::Result::InvalidArgument;
    sf::BindGroupEntry entries[kGeometryEntries];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = sizeof(FrameConstants);
    entries[1].buffer = instances_;
    entries[2].buffer = clusters_;
    entries[3].buffer = vertices_;
    entries[4].buffer = triangles_;
    entries[5].buffer = visible_;
    entries[6].buffer = counts_;
    return createBindGroup(device, "nanite geometry", layout.group(index), entries, out);
}

sf::Result MiniNanite::createDrawing(sf::Device& device, const sf::ShaderProgram& program,
                                     Pipelines* out) const {
    if (program.groups.size() != 1) return sf::Result::InvalidArgument;
    sf::Result result = out->drawLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    result = createGeometry(device, program, out->drawLayout, 0, &out->drawGeometry);
    if (result != sf::Result::Ok) return result;
    sf::VertexBufferLayout buffers[2];
    buffers[0].stride = sizeof(uint32_t);
    buffers[1].stride = sizeof(uint32_t);
    buffers[1].perInstance = true;
    sf::VertexAttribute attributes[2];
    attributes[0].format = sf::Format::R32Uint;
    attributes[0].semantic = "CORNER";
    attributes[1].location = 1;
    attributes[1].bufferSlot = 1;
    attributes[1].format = sf::Format::R32Uint;
    attributes[1].semantic = "NUMBER";
    sf::ColorTargetState targets[1];
    targets[0].format = kIdFormat;
    sf::RenderPipelineDesc desc;
    desc.name = "nanite clusters";
    desc.vertex = shaderCode(program, "vertexMain");
    desc.fragment = shaderCode(program, "fragmentMain");
    desc.layout = out->drawLayout.pipelineLayout();
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    return device.createRenderPipeline(desc, &out->draw);
}

sf::Result MiniNanite::createRaster(sf::Device& device, const sf::ShaderProgram& program,
                                    Pipelines* out) const {
    if (!hasEntries(program, 0, 1)) return sf::Result::InvalidArgument;
    const ProgramLayout& layout = out->rasterLayout;
    sf::Result result = out->rasterLayout.init(device, program);
    if (result == sf::Result::Ok) {
        result = createGeometry(device, program, layout, 1, &out->rasterGeometry);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "clearMain", &out->clear);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "rasterMain", &out->raster);
    }
    return result;
}

sf::Result MiniNanite::createShading(sf::Device& device, const sf::ShaderProgram& program,
                                     sf::Format format, Pipelines* out) const {
    if (!hasEntries(program, 0, 4)) return sf::Result::InvalidArgument;
    out->encodeSrgb = format != sf::Format::RGBA8UnormSrgb && format != sf::Format::BGRA8UnormSrgb;
    out->shadeParamsBytes = program.paramsBytes;
    sf::Result result = out->shadeLayout.init(device, withPlainDepth(program, 0, 1));
    if (result != sf::Result::Ok) return result;
    result = createGeometry(device, program, out->shadeLayout, 1, &out->shadeGeometry);
    if (result != sf::Result::Ok) return result;
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "nanite shading";
    desc.vertex = shaderCode(program, "screenVertex");
    desc.fragment = shaderCode(program, "shadeMain");
    desc.layout = out->shadeLayout.pipelineLayout();
    desc.colorTargets = targets;
    desc.cull = sf::CullMode::None;
    return device.createRenderPipeline(desc, &out->shade);
}

sf::Result MiniNanite::createMeshDrawing(sf::Device& device, const sf::ShaderProgram& program,
                                         Pipelines* out) const {
    if (!hasEntries(program, 0, 1) ||
        !findParam(program, "meshShaders", sf::ParamType::Uint, &out->meshShadersOffset)) {
        return sf::Result::InvalidArgument;
    }
    sf::Result result = out->meshLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    result = createGeometry(device, program, out->meshLayout, 1, &out->meshGeometry);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[1];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    result = createBindGroup(device, "nanite mesh settings", out->meshLayout.group(0), entries,
                             &out->meshSettings);
    if (result != sf::Result::Ok) return result;
    sf::ColorTargetState targets[1];
    targets[0].format = kIdFormat;
    sf::RenderPipelineDesc desc;
    desc.name = "nanite cluster meshes";
    setMeshShaders(program, nullptr, "meshMain", &desc);
    desc.fragment = shaderCode(program, "meshFragment");
    desc.layout = out->meshLayout.pipelineLayout();
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    return device.createRenderPipeline(desc, &out->mesh);
}

sf::Result MiniNanite::createSizedGroups(sf::Device& device, const Pipelines& pipelines,
                                         SizedGroups* out) const {
    sf::BindGroupEntry culling[10];
    culling[0].buffer = device.transientBuffer();
    culling[0].size = pipelines.cullParamsBytes;
    culling[1].buffer = device.transientBuffer();
    culling[1].size = sizeof(FrameConstants);
    const sf::BufferHandle buffers[] = {instances_, sculptures_, clusters_, pyramid_,
                                        batches_,   later_,      visible_,  counts_};
    for (size_t i = 0; i < std::size(buffers); ++i) culling[i + 2].buffer = buffers[i];
    sf::Result result = createBindGroup(device, "nanite culling", pipelines.cullLayout.group(0),
                                        culling, &out->cull);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry pyramid[3];
    pyramid[0].texture = depth_.view;
    pyramid[1].buffer = pixels_;
    pyramid[2].buffer = pyramid_;
    result = createBindGroup(device, "nanite pyramid", pipelines.pyramidLayout.group(0), pyramid,
                             &out->pyramid);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry raster[1];
    raster[0].buffer = pixels_;
    result = createBindGroup(device, "nanite raster", pipelines.rasterLayout.group(0), raster,
                             &out->raster);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry shading[4];
    shading[0].buffer = device.transientBuffer();
    shading[0].size = pipelines.shadeParamsBytes;
    shading[1].texture = depth_.view;
    shading[2].texture = ids_.view;
    shading[3].buffer = pixels_;
    return createBindGroup(device, "nanite shading", pipelines.shadeLayout.group(0), shading,
                           &out->shade);
}

void MiniNanite::destroy(sf::Device& device, const SizedGroups& groups) {
    for (const sf::BindGroupHandle group :
         {groups.cull, groups.pyramid, groups.raster, groups.shade}) {
        device.destroy(group);
    }
}

void MiniNanite::destroy(sf::Device& device, Pipelines& pipelines) {
    for (const sf::PipelineHandle pipeline :
         {pipelines.reset, pipelines.instances, pipelines.clusters, pipelines.args,
          pipelines.firstLevel, pipelines.nextLevel, pipelines.draw, pipelines.clear,
          pipelines.raster, pipelines.shade, pipelines.mesh}) {
        device.destroy(pipeline);
    }
    for (const sf::BindGroupHandle group :
         {pipelines.argsGroup, pipelines.drawGeometry, pipelines.rasterGeometry,
          pipelines.shadeGeometry, pipelines.meshGeometry, pipelines.meshSettings}) {
        device.destroy(group);
    }
    for (ProgramLayout* layout :
         {&pipelines.cullLayout, &pipelines.argsLayout, &pipelines.pyramidLayout,
          &pipelines.drawLayout, &pipelines.rasterLayout, &pipelines.shadeLayout,
          &pipelines.meshLayout}) {
        layout->shutdown(device);
    }
}

sf::Result MiniNanite::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroySized(device);
    sf::Result result =
        createDepth(device, "nanite depth", width, height, &depth_, sf::TextureUsage::Sampled);
    if (result != sf::Result::Ok) return result;
    sf::TextureDesc ids;
    ids.name = "nanite IDs";
    ids.format = kIdFormat;
    ids.size = {width, height, 1};
    ids.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::Sampled;
    result = createTexture(device, ids, &ids_);
    if (result != sf::Result::Ok) return result;

    uint32_t texels = 0;
    size_.width = width;
    size_.height = height;
    Level level = size_;
    do {
        level.start = texels;
        level.width = (level.width + 1) / 2;
        level.height = (level.height + 1) / 2;
        texels += level.width * level.height;
        levels_.push_back(level);
    } while ((level.width > 1 || level.height > 1) && levels_.size() < kPixelLevels);
    sf::BufferDesc desc;
    desc.name = "nanite depth pyramid";
    desc.size = uint64_t{texels} * sizeof(float);
    desc.usage = sf::BufferUsage::Storage;
    result = device.createBuffer(desc, &pyramid_);
    if (result != sf::Result::Ok) return result;
    desc.name = "nanite pixels";
    desc.size = uint64_t{width} * height * sizeof(uint64_t);
    result = device.createBuffer(desc, &pixels_);
    if (result != sf::Result::Ok) return result;
    hasPyramid_ = false;
    frozen_ = false;
    return createSizedGroups(device, pipelines_, &sizedGroups_);
}

void MiniNanite::destroySized(sf::Device& device) {
    destroy(device, sizedGroups_);
    device.destroy(pyramid_);
    device.destroy(pixels_);
    ::destroy(device, depth_);
    ::destroy(device, ids_);
    sizedGroups_ = {};
    pyramid_ = {};
    pixels_ = {};
    levels_.clear();
}

void MiniNanite::shutdown(sf::Device& device) {
    // reads that are still waiting point at this demo
    device.waitIdle();
    destroySized(device);
    destroy(device, pipelines_);
    for (const Readback& readback : readbacks_) device.destroy(readback.buffer);
    for (const sf::BufferHandle buffer :
         {instances_, sculptures_, clusters_, vertices_, triangles_, corners_, numbers_, batches_,
          later_, visible_, counts_, args_}) {
        device.destroy(buffer);
    }
    *this = MiniNanite(instanceCount_, detail_);
}

void MiniNanite::cull(sf::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const {
    constexpr sf::Access kWrite = sf::Access::ComputeWrite;
    constexpr sf::Access kRead = sf::Access::ComputeRead | sf::Access::GraphicsRead;
    const sf::BufferBarrier before[] = {{batches_, kWrite, kWrite},
                                        {later_, kWrite, kWrite},
                                        {visible_, kRead, kWrite},
                                        {counts_, kRead | sf::Access::CopyRead, kWrite}};
    const sf::BufferBarrier written[] = {{batches_, kWrite, kWrite},
                                         {later_, kWrite, kWrite},
                                         {visible_, kWrite, kWrite},
                                         {counts_, kWrite, kWrite}};
    const sf::BufferBarrier argsBefore[] = {{args_, sf::Access::IndirectRead, kWrite}};
    const sf::BufferBarrier argsAfter[] = {{args_, kWrite, sf::Access::IndirectRead}};
    const uint64_t start = uint64_t{pass} * sizeof(Args);
    const auto use = [&](sf::PipelineHandle pipeline) {
        cmd.setPipeline(pipeline);
        cmd.setBindGroup(0, sizedGroups_.cull, offsets.cull);
        cmd.setPushConstants(&pass, sizeof(pass));
    };
    const auto writeArgs = [&] {
        cmd.barrier(written, {});
        cmd.barrier(argsBefore, {});
        cmd.setPipeline(pipelines_.args);
        cmd.setBindGroup(0, pipelines_.argsGroup);
        cmd.setPushConstants(&pass, sizeof(pass));
        cmd.dispatch(1, 1, 1);
        cmd.barrier(argsAfter, {});
    };
    cmd.barrier(before, {});
    if (pass == 0) {
        use(pipelines_.reset);
        cmd.dispatch(1, 1, 1);
        cmd.barrier(written, {});
        use(pipelines_.instances);
        cmd.dispatch(groupsFor(static_cast<uint32_t>(scene_->instances.size()), kGroupSize), 1, 1);
    } else {
        // the first pass counted what it left for this one
        use(pipelines_.instances);
        cmd.dispatchIndirect(args_, offsetof(Args, later));
    }
    writeArgs();
    cmd.barrier(written, {});
    use(pipelines_.clusters);
    cmd.dispatchIndirect(args_, start + offsetof(Args, clusters));
    writeArgs();
    const sf::BufferBarrier after[] = {{visible_, kWrite, kRead}, {counts_, kWrite, kRead}};
    cmd.barrier(after, {});
}

void MiniNanite::raster(sf::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const {
    constexpr sf::Access kWrite = sf::Access::ComputeWrite;
    constexpr sf::Access kRead = sf::Access::ComputeRead | sf::Access::GraphicsRead;
    const sf::BufferBarrier before[] = {{pixels_, kRead, kWrite}};
    const sf::BufferBarrier written[] = {{pixels_, kWrite, kWrite}};
    const sf::BufferBarrier after[] = {{pixels_, kWrite, kRead}};
    Push push;
    push.pass = pass;
    const auto use = [&](sf::PipelineHandle pipeline) {
        cmd.setPipeline(pipeline);
        cmd.setBindGroup(0, sizedGroups_.raster);
        cmd.setBindGroup(1, pipelines_.rasterGeometry, {&offsets.cull[1], 1});
        cmd.setPushConstants(&push, sizeof(push));
    };
    cmd.barrier(before, {});
    if (pass == 0) {
        use(pipelines_.clear);
        cmd.dispatch(groupsFor(size_.width, kGroupSize), size_.height, 1);
        cmd.barrier(written, {});
    }
    for (push.step = 0; push.step < (hasAtomic64_ ? 1u : 2u); ++push.step) {
        if (push.step > 0) cmd.barrier(written, {});
        use(pipelines_.raster);
        cmd.dispatchIndirect(args_, uint64_t{pass} * sizeof(Args) + offsetof(Args, raster));
    }
    cmd.barrier(after, {});
}

void MiniNanite::buildPyramid(sf::CommandList& cmd) const {
    sf::BufferBarrier barrier[] = {{pyramid_, sf::Access::ComputeRead, sf::Access::ComputeWrite}};
    cmd.barrier(barrier, {});
    barrier[0].before = sf::Access::ComputeWrite;
    struct {
        Level from;
        Level to;
    } push;
    for (size_t i = 0; i < levels_.size(); ++i) {
        if (i > 0) cmd.barrier(barrier, {});
        push.from = i > 0 ? levels_[i - 1] : size_;
        push.to = levels_[i];
        cmd.setPipeline(i == 0 ? pipelines_.firstLevel : pipelines_.nextLevel);
        cmd.setBindGroup(0, sizedGroups_.pyramid);
        cmd.setPushConstants(&push, sizeof(push));
        cmd.dispatch(groupsFor(push.to.width, kPyramidGroupSize),
                     groupsFor(push.to.height, kPyramidGroupSize), 1);
    }
    barrier[0].after = sf::Access::ComputeRead;
    cmd.barrier(barrier, {});
}

void MiniNanite::draw(sf::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets,
                      bool usesMeshes, const DemoTarget& target) const {
    sf::ColorAttachment colors[1];
    colors[0].view = ids_.view;
    colors[0].load = pass == 0 ? sf::LoadOp::Clear : sf::LoadOp::Load;
    sf::RenderPassDesc desc;
    desc.name = pass == 0 ? "draw seen before" : "draw newly seen";
    desc.colors = colors;
    desc.depth.view = depth_.view;
    desc.depth.load = pass == 0 ? sf::LoadOp::Clear : sf::LoadOp::Load;
    desc.depth.store = sf::StoreOp::Store;
    desc.timestamps = target.timer->pass(desc.name);
    cmd.beginRenderPass(desc);
    const uint64_t start = uint64_t{pass} * sizeof(Args);
    if (usesMeshes) {
        cmd.setPipeline(pipelines_.mesh);
        cmd.setBindGroup(0, pipelines_.meshSettings, {&offsets.mesh, 1});
        cmd.setBindGroup(1, pipelines_.meshGeometry, {&offsets.cull[1], 1});
        cmd.setPushConstants(&pass, sizeof(pass));
        cmd.drawMeshIndirect(args_, start + offsetof(Args, mesh), 1);
    } else {
        cmd.setPipeline(pipelines_.draw);
        cmd.setBindGroup(0, pipelines_.drawGeometry, {&offsets.cull[1], 1});
        cmd.setVertexBuffer(0, corners_, 0);
        cmd.setVertexBuffer(1, numbers_, 0);
        cmd.setIndexBuffer(corners_, 0, sf::IndexType::Uint32);
        cmd.drawIndexedIndirect(args_, start + offsetof(Args, draw), 1);
    }
    cmd.endRenderPass();
}

void MiniNanite::shade(sf::CommandList& cmd, const FrameOffsets& offsets,
                       const DemoTarget& target) const {
    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].load = sf::LoadOp::DontCare;
    sf::RenderPassDesc desc;
    desc.name = "shade";
    desc.colors = colors;
    desc.timestamps = target.timer->pass(desc.name);
    cmd.beginRenderPass(desc);
    cmd.setPipeline(pipelines_.shade);
    cmd.setBindGroup(0, sizedGroups_.shade, {&offsets.shade, 1});
    cmd.setBindGroup(1, pipelines_.shadeGeometry, {&offsets.cull[1], 1});
    sf::DrawArgs args;
    args.vertexCount = 3;
    cmd.draw(args);
    cmd.endRenderPass();
}

void MiniNanite::onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    auto* readback = static_cast<Readback*>(user);
    readback->state = Readback::State::Free;
    if (result != sf::Result::Ok || size != kCountBytes) return;
    const auto* counts = static_cast<const uint32_t*>(data);
    Stats stats;
    stats.instances = counts[kInstanceCount];
    stats.clusters = counts[kHardwareCount] + counts[kComputeCount];
    stats.hardwareTriangles = counts[kHardwareTriangles];
    stats.computeTriangles = counts[kComputeTriangles];
    stats.ranOut = std::max(counts[kBatchCount], counts[kBatchCount + 1]) > kMaxBatches ||
                   std::max(counts[kHardwareCount], counts[kComputeCount]) > kMaxVisible;
    readback->demo->stats_ = stats;
}

std::string MiniNanite::status() const {
    const uint32_t triangles = stats_.hardwareTriangles + stats_.computeTriangles;
    if (triangles == 0) return {};
    if (stats_.ranOut) return "too many triangles, so some are missing";
    char text[128];
    std::snprintf(
        text, sizeof(text), "drew %.2f million of %.1f billion triangles, %.0f%% in compute",
        static_cast<double>(triangles) / 1e6, static_cast<double>(scene_->triangleCount) / 1e9,
        100.0 * static_cast<double>(stats_.computeTriangles) / triangles);
    return text;
}

void MiniNanite::readStats() {
    for (Readback& readback : readbacks_) {
        if (readback.state != Readback::State::Copied) continue;
        readback.state = Readback::State::Reading;
        if (device_->readBuffer(readback.buffer, 0, kCountBytes, onRead, &readback) !=
            sf::Result::Ok) {
            readback.state = Readback::State::Free;
        }
    }
}

void MiniNanite::copyStats(sf::CommandList& cmd) {
    const auto free = std::find_if(readbacks_.begin(), readbacks_.end(), [](const Readback& item) {
        return item.state == Readback::State::Free;
    });
    if (free == readbacks_.end()) return;
    constexpr sf::Access kRead = sf::Access::ComputeRead | sf::Access::GraphicsRead;
    const sf::BufferBarrier barriers[] = {
        {free->buffer, sf::Access::None, sf::Access::CopyWrite},
        {counts_, kRead | sf::Access::CopyRead, kRead | sf::Access::CopyRead}};
    cmd.barrier(barriers, {});
    cmd.copyBuffer(free->buffer, 0, counts_, 0, kCountBytes);
    free->state = Readback::State::Copied;
}

bool MiniNanite::copyConstants(sf::CommandList& cmd, const DemoFrame& frame,
                               const DemoTarget& target, bool culling, FrameOffsets* out) {
    const sf::Camera& camera = frame.camera;
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const sf::CameraMatrices matrices = sf::cameraMatrices(camera, aspect);
    const float x = matrices.proj.Elements[0][0];
    const float y = matrices.proj.Elements[1][1];
    FrameConstants constants;
    View& view = constants.now;
    view.clipFromWorld = matrices.viewProj;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) {
            view.rows[row].Elements[column] = matrices.view.Elements[column][row];
        }
    }
    // the sculptures turn, so this has to stay small enough to be exact
    view.eye =
        sf::vec4(camera.position, static_cast<float>(static_cast<double>(frame.number) / 60.0));
    view.sides[0] = x / std::sqrt(1.0f + x * x);
    view.sides[1] = 1.0f / std::sqrt(1.0f + x * x);
    view.sides[2] = y / std::sqrt(1.0f + y * y);
    view.sides[3] = 1.0f / std::sqrt(1.0f + y * y);
    view.projection[0] = x;
    view.projection[1] = y;
    view.projection[2] = camera.nearPlane;
    view.projection[3] = y * static_cast<float>(target.height) * 0.5f;
    constants.before = before_;
    constants.right = sf::vec4(camera.right() * (1.0f / x), 0.0f);
    constants.up = sf::vec4(camera.up() * (1.0f / y), 0.0f);
    constants.forward = sf::vec4(camera.forward(), 0.0f);
    constants.screen[0] = target.width;
    constants.screen[1] = target.height;
    constants.screen[2] = static_cast<uint32_t>(levels_.size());
    constants.screen[3] = pipelines_.encodeSrgb ? 1 : 0;
    std::copy(levels_.begin(), levels_.end(), constants.levels);
    constants.options[0] = static_cast<uint32_t>(scene_->instances.size());
    constants.options[1] = hasPyramid_ ? 1 : 0;
    if (culling) before_ = view;

    std::vector<uint8_t> cullParams = target.params[kCull];
    if (switchAt(cullParams, pipelines_.freezeOffset) != 0) {
        // you can fly up to frozen triangles, and big ones are slow in compute
        std::memset(&cullParams[pipelines_.computeRasterOffset], 0, sizeof(uint32_t));
    }
    const std::vector<uint8_t>& shadeParams = target.params[kShade];
    return copyForFrame(cmd, cullParams.data(), cullParams.size(), &out->cull[0]) &&
           copyForFrame(cmd, &constants, sizeof(constants), &out->cull[1]) &&
           copyForFrame(cmd, shadeParams.data(), shadeParams.size(), &out->shade) &&
           (!hasMeshes_ || copyForFrame(cmd, target.params[kMesh].data(),
                                        target.params[kMesh].size(), &out->mesh));
}

void MiniNanite::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    // the copy in the frame before has been submitted by now
    readStats();
    const bool freeze = switchAt(target.params[kCull], pipelines_.freezeOffset) != 0;
    // frozen frames draw the last lists again, so you can fly around and see what was picked
    const bool culling = !freeze || !frozen_;
    FrameOffsets offsets;
    if (!copyConstants(cmd, frame, target, culling, &offsets)) return;
    const bool usesMeshes =
        hasMeshes_ && switchAt(target.params[kMesh], pipelines_.meshShadersOffset) != 0;

    sf::TextureBarrier textures[3];
    textures[0].texture = depth_.texture;
    textures[0].after = sf::Access::DepthWrite;
    textures[1].texture = ids_.texture;
    textures[1].after = sf::Access::ColorTarget;
    textures[2].texture = target.texture;
    textures[2].after = sf::Access::ColorTarget;
    cmd.barrier({}, textures);

    const auto compute = [&](const char* name, const auto& body) {
        sf::ComputePassDesc desc;
        desc.name = name;
        desc.timestamps = target.timer->pass(name);
        cmd.beginComputePass(desc);
        body();
        cmd.endComputePass();
    };
    if (culling) compute("cull seen before", [&] { cull(cmd, 0, offsets); });
    // this also clears the pixels, so frozen frames need it too
    compute("compute raster", [&] { raster(cmd, 0, offsets); });
    draw(cmd, 0, offsets, usesMeshes, target);
    if (culling) {
        textures[0].before = sf::Access::DepthWrite;
        textures[0].after = sf::Access::ComputeRead;
        cmd.barrier({}, {textures, 1});
        compute("cull the rest", [&] {
            buildPyramid(cmd);
            cull(cmd, 1, offsets);
        });
        textures[0].before = sf::Access::ComputeRead;
        textures[0].after = sf::Access::DepthWrite;
        cmd.barrier({}, {textures, 1});
        // the next frame looks for what's hidden in this
        hasPyramid_ = true;
    }
    compute("compute raster, rest", [&] { raster(cmd, 1, offsets); });
    draw(cmd, 1, offsets, usesMeshes, target);
    frozen_ = freeze;

    textures[0].before = sf::Access::DepthWrite;
    textures[0].after = sf::Access::GraphicsRead;
    textures[1].before = sf::Access::ColorTarget;
    textures[1].after = sf::Access::GraphicsRead;
    cmd.barrier({}, {textures, 2});
    shade(cmd, offsets, target);
    copyStats(cmd);
}
