#include "mpm.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace sf = sameframe;

namespace {

constexpr const char* kSortShaders = SAMEFRAME_BUILT_SHADER_DIR;
// same order as Shader
constexpr const char* kShaders[] = {"mpm", "mpm_draw", "mpm_splat", "mpm_splat_draw"};
enum Shader : uint32_t { Simulate, DrawBalls, ProjectSplats, DrawSplats };
constexpr uint32_t kStepsPerFrame = 8;
constexpr uint32_t kCellCount = 64 * 64 * 64;
constexpr uint32_t kGroupSize = 64;
constexpr uint32_t kParticleBytes = 192;  // Particle in mpm_common.slang
constexpr uint32_t kSplatBytes = 32;      // ScreenSplat in mpm_common.slang
constexpr uint32_t kDepthBits = 16;
constexpr sf::Access kParticlesRead = sf::Access::ComputeRead | sf::Access::GraphicsRead;

// matches View in mpm_common.slang
struct View {
    sf::Mat4 clipFromWorld;
    sf::Vec4 right;
    sf::Vec4 up;
    sf::Vec4 back;
    sf::Vec4 eye;
    float size[2];
    float focal[2];
    float depthRange[2];
    float unused[2];
};
static_assert(sizeof(View) == 160, "must match the shader");

View makeView(const sf::Camera& camera, uint32_t width, uint32_t height) {
    const sf::Vec3 gridMiddle = sf::vec3(0.0f, 1.8125f, 0.0f);
    constexpr float kReach = 3.5f;  // from there to the grid's corners
    const auto w = static_cast<float>(width);
    const auto h = static_cast<float>(height);
    const float focal = 0.5f * h / std::tan(camera.fovY * 0.5f);
    const float depth = sf::dot(gridMiddle - camera.position, camera.forward());
    View view = {};
    view.clipFromWorld = sf::cameraMatrices(camera, w / h).viewProj;
    view.right = sf::vec4(camera.right(), 0.0f);
    view.up = sf::vec4(camera.up(), 0.0f);
    view.back = sf::vec4(camera.forward() * -1.0f, 0.0f);
    view.eye = sf::vec4(camera.position, 1.0f);
    view.size[0] = w;
    view.size[1] = h;
    view.focal[0] = focal;
    view.focal[1] = focal;
    view.depthRange[0] = std::max(depth - kReach, 0.0f);
    view.depthRange[1] = std::max(depth + kReach, 1.0f);
    return view;
}

// entries go in the same order as the shader's block
sf::Result createGroup(sf::Device& device, const sf::ShaderProgram& program,
                       const ProgramLayout& layout, sf::Span<sf::BindGroupEntry> entries,
                       sf::BindGroupHandle* out) {
    if (program.groups.size() != 1 || program.groups[0].entries.size() != entries.count) {
        return sf::Result::InvalidArgument;
    }
    for (size_t i = 0; i < entries.count; ++i) entries[i].slot = program.groups[0].entries[i].slot;
    sf::BindGroupDesc desc;
    desc.name = program.groups[0].name.c_str();
    desc.layout = layout.group(0);
    desc.entries = {entries.data, entries.count};
    return device.createBindGroup(desc, out);
}

sf::Result createKernel(sf::Device& device, const sf::ShaderProgram& program,
                        const ProgramLayout& layout, const char* name, sf::PipelineHandle* out) {
    sf::ComputePipelineDesc desc;
    desc.name = name;
    desc.shader = shaderCode(program, name);
    desc.layout = layout.pipelineLayout();
    desc.workgroupSize[0] = kGroupSize;
    if (desc.shader.code.count == 0) return sf::Result::InvalidArgument;
    return device.createComputePipeline(desc, out);
}

uint32_t copyParams(sf::CommandList& cmd, const std::vector<uint8_t>& values, bool* ok) {
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    *ok = params.cpu != nullptr;
    if (*ok) std::memcpy(params.cpu, values.data(), values.size());
    return static_cast<uint32_t>(params.offset);
}

}

sf::Span<const char* const> Mpm::shaders() const { return kShaders; }

void Mpm::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    camera.fovY = sf::radians(40.0f);
    camera.rotation = sf::toRotation({0.5f, -0.32f});
    orbit.focus(camera, sf::vec3(0.0f, 1.2f, 0.0f), 5.5f);
}

sf::Result Mpm::init(sf::Device& device) {
    const std::vector<MpmStart> start = makeMarbleKnot(surfaceCount_);
    particleCount_ = static_cast<uint32_t>(start.size());
    sf::Result result = createBuffers(device);
    if (result == sf::Result::Ok) result = createSort(device);
    return result == sf::Result::Ok ? uploadStart(device, start) : result;
}

sf::Result Mpm::createSort(sf::Device& device) {
    sf::SortPlan plan;
    if (!sf::planRadixSort(particleCount_, true, kDepthBits, &plan)) return sf::Result::Unsupported;
    const sf::Result result = sort_.init(device, kSortShaders);
    return result == sf::Result::Ok ? sortJob_.init(device, sort_, plan, sorted_) : result;
}

sf::Result Mpm::createBuffers(sf::Device& device) {
    const struct {
        const char* name;
        uint64_t size;
        sf::BufferUsage usage;
        sf::BufferHandle* out;
    } buffers[] = {
        {"mpm start", particleCount_ * sizeof(MpmStart), sf::BufferUsage::CopyDst, &start_},
        {"mpm particles", uint64_t{particleCount_} * kParticleBytes, sf::BufferUsage::CopySrc,
         &particles_},
        {"mpm cells", uint64_t{kCellCount} * 16, sf::BufferUsage::None, &cells_},
        {"mpm velocities", uint64_t{kCellCount} * 16, sf::BufferUsage::None, &velocities_},
        {"mpm splats", uint64_t{particleCount_} * kSplatBytes, sf::BufferUsage::None, &splats_},
        {"mpm keys", uint64_t{particleCount_} * 4, sf::BufferUsage::None, &sorted_.keys},
        {"mpm temp keys", uint64_t{particleCount_} * 4, sf::BufferUsage::None, &sorted_.tempKeys},
        {"mpm order", uint64_t{particleCount_} * 4, sf::BufferUsage::None, &sorted_.values},
        {"mpm temp order", uint64_t{particleCount_} * 4, sf::BufferUsage::None,
         &sorted_.tempValues},
    };
    for (const auto& buffer : buffers) {
        sf::BufferDesc desc;
        desc.name = buffer.name;
        desc.size = buffer.size;
        desc.usage = sf::BufferUsage::Storage | buffer.usage;
        const sf::Result result = device.createBuffer(desc, buffer.out);
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

sf::Result Mpm::uploadStart(sf::Device& device, const std::vector<MpmStart>& start) {
    sf::Result result = device.beginFrame();
    if (result != sf::Result::Ok) return result;
    const uint64_t size = start.size() * sizeof(MpmStart);
    sf::CommandList* cmd = device.beginCommands("mpm upload");
    const sf::TransientAlloc upload = cmd ? cmd->allocTransient(size) : sf::TransientAlloc();
    if (upload.cpu) {
        std::memcpy(upload.cpu, start.data(), size);
        const sf::BufferBarrier before[] = {{start_, sf::Access::None, sf::Access::CopyWrite}};
        cmd->barrier(before, {});
        cmd->copyBuffer(start_, 0, upload.buffer, upload.offset, size);
        const sf::BufferBarrier after[] = {{start_, sf::Access::CopyWrite, kParticlesRead},
                                           {particles_, sf::Access::None, kParticlesRead}};
        cmd->barrier(after, {});
        sf::CommandList* const lists[] = {cmd};
        result = device.submit(lists);
    } else {
        result = sf::Result::OutOfMemory;
    }
    device.endFrame();
    return result;
}

sf::Result Mpm::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                           sf::Format format) {
    Pipelines next;
    sf::Result result = createKernels(device, programs[Simulate], &next);
    if (result == sf::Result::Ok) result = createBalls(device, programs[DrawBalls], format, &next);
    if (result == sf::Result::Ok) result = createProjection(device, programs[ProjectSplats], &next);
    if (result == sf::Result::Ok) {
        result = createSplats(device, programs[DrawSplats], format, &next);
    }
    destroy(device, result == sf::Result::Ok ? pipelines_ : next);
    if (result == sf::Result::Ok) pipelines_ = std::move(next);
    return result;
}

sf::Result Mpm::createKernels(sf::Device& device, const sf::ShaderProgram& program,
                              Pipelines* out) const {
    sf::Result result = out->simLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[5];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = start_;
    entries[2].buffer = particles_;
    entries[3].buffer = cells_;
    entries[4].buffer = velocities_;
    result = createGroup(device, program, out->simLayout, entries, &out->simGroup);
    if (result != sf::Result::Ok) return result;
    if (program.groups[0].entries[2].structStride != kParticleBytes) {
        return sf::Result::InvalidArgument;
    }

    // same order as Kernel
    constexpr const char* kNames[] = {"clearCells",  "resetParticles", "countParticles",
                                      "findVolumes", "scatter",        "updateGrid",
                                      "gather"};
    for (uint32_t i = 0; i < KernelCount && result == sf::Result::Ok; ++i) {
        result = createKernel(device, program, out->simLayout, kNames[i], &out->kernels[i]);
    }
    return result;
}

sf::Result Mpm::createBalls(sf::Device& device, const sf::ShaderProgram& program, sf::Format format,
                            Pipelines* out) const {
    sf::Result result = out->ballLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[4];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(View);
    entries[2].buffer = start_;
    entries[3].buffer = particles_;
    result = createGroup(device, program, out->ballLayout, entries, &out->ballGroup);
    if (result != sf::Result::Ok) return result;

    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "mpm balls";
    desc.vertex = shaderCode(program, "particleVertex");
    desc.fragment = shaderCode(program, "particleFragment");
    desc.layout = out->ballLayout.pipelineLayout();
    desc.cull = sf::CullMode::None;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    result = device.createRenderPipeline(desc, &out->balls);
    if (result != sf::Result::Ok) return result;
    desc.name = "mpm ball floor";
    desc.vertex = shaderCode(program, "floorVertex");
    desc.fragment = shaderCode(program, "floorFragment");
    desc.depthWrite = false;
    desc.depthCompare = sf::CompareOp::Always;
    return device.createRenderPipeline(desc, &out->ballFloor);
}

sf::Result Mpm::createProjection(sf::Device& device, const sf::ShaderProgram& program,
                                 Pipelines* out) const {
    const auto isSwitch = [](const sf::ShaderParam& param) { return param.name == "splats"; };
    const auto found = std::find_if(program.params.begin(), program.params.end(), isSwitch);
    if (found == program.params.end()) return sf::Result::InvalidArgument;
    out->switchOffset = found->offset;

    sf::Result result = out->projectLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[7];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(View);
    entries[2].buffer = start_;
    entries[3].buffer = particles_;
    entries[4].buffer = splats_;
    entries[5].buffer = sorted_.keys;
    entries[6].buffer = sorted_.values;
    result = createGroup(device, program, out->projectLayout, entries, &out->projectGroup);
    if (result != sf::Result::Ok) return result;
    if (program.groups[0].entries[4].structStride != kSplatBytes) {
        return sf::Result::InvalidArgument;
    }
    return createKernel(device, program, out->projectLayout, "projectSplats", &out->project);
}

sf::Result Mpm::createSplats(sf::Device& device, const sf::ShaderProgram& program,
                             sf::Format format, Pipelines* out) const {
    sf::Result result = out->splatLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[3];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = sizeof(View);
    entries[1].buffer = splats_;
    entries[2].buffer = sorted_.values;
    result = createGroup(device, program, out->splatLayout, entries, &out->splatGroup);
    if (result != sf::Result::Ok) return result;

    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "mpm splat floor";
    desc.vertex = shaderCode(program, "floorVertex");
    desc.fragment = shaderCode(program, "floorFragment");
    desc.layout = out->splatLayout.pipelineLayout();
    desc.cull = sf::CullMode::None;
    desc.colorTargets = targets;
    result = device.createRenderPipeline(desc, &out->splatFloor);
    if (result != sf::Result::Ok) return result;
    desc.name = "mpm splats";
    desc.vertex = shaderCode(program, "splatVertex");
    desc.fragment = shaderCode(program, "splatFragment");
    targets[0].blend = sf::BlendMode::PremultipliedAlpha;
    return device.createRenderPipeline(desc, &out->splats);
}

void Mpm::destroy(sf::Device& device, Pipelines& pipelines) {
    for (const sf::PipelineHandle pipeline :
         {pipelines.balls, pipelines.ballFloor, pipelines.project, pipelines.splats,
          pipelines.splatFloor}) {
        device.destroy(pipeline);
    }
    for (const sf::PipelineHandle kernel : pipelines.kernels) device.destroy(kernel);
    for (const sf::BindGroupHandle group :
         {pipelines.simGroup, pipelines.ballGroup, pipelines.projectGroup, pipelines.splatGroup}) {
        device.destroy(group);
    }
    pipelines.simLayout.shutdown(device);
    pipelines.ballLayout.shutdown(device);
    pipelines.projectLayout.shutdown(device);
    pipelines.splatLayout.shutdown(device);
}

sf::Result Mpm::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroyDepth(device);
    sf::TextureDesc desc;
    desc.name = "mpm depth";
    desc.format = sf::Format::Depth32Float;
    desc.size = {width, height, 1};
    desc.usage = sf::TextureUsage::RenderTarget;
    const sf::Result result = device.createTexture(desc, &depth_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc viewDesc;
    viewDesc.texture = depth_;
    return device.createTextureView(viewDesc, &depthView_);
}

void Mpm::destroyDepth(sf::Device& device) {
    device.destroy(depthView_);
    device.destroy(depth_);
    depthView_ = {};
    depth_ = {};
}

void Mpm::shutdown(sf::Device& device) {
    destroyDepth(device);
    destroy(device, pipelines_);
    sortJob_.shutdown(device);
    sort_.shutdown(device);
    for (const sf::BufferHandle buffer :
         {start_, particles_, cells_, velocities_, splats_, sorted_.keys, sorted_.tempKeys,
          sorted_.values, sorted_.tempValues}) {
        device.destroy(buffer);
    }
    *this = Mpm(surfaceCount_);
}

void Mpm::dispatch(sf::CommandList& cmd, Kernel kernel, uint32_t paramsOffset) const {
    constexpr sf::Access kWrite = sf::Access::ComputeWrite;
    // every kernel binds all three as writable
    const sf::BufferBarrier barriers[] = {
        {particles_, kWrite, kWrite}, {cells_, kWrite, kWrite}, {velocities_, kWrite, kWrite}};
    cmd.barrier(barriers, {});
    const uint32_t threads =
        kernel == ClearCells || kernel == UpdateGrid ? kCellCount : particleCount_;
    cmd.setPipeline(pipelines_.kernels[kernel]);
    cmd.setBindGroup(0, pipelines_.simGroup, {&paramsOffset, 1});
    cmd.setPushConstants(&particleCount_, sizeof(particleCount_));
    cmd.dispatch((threads + kGroupSize - 1) / kGroupSize, 1, 1);
}

void Mpm::simulate(sf::CommandList& cmd, uint64_t number, const DemoTarget& target) {
    bool ok = false;
    const uint32_t paramsOffset = copyParams(cmd, target.params[Simulate], &ok);
    if (!ok) return;
    if (number < simulated_) simulated_ = 0;
    const sf::BufferBarrier toWrite[] = {{particles_, kParticlesRead, sf::Access::ComputeWrite}};
    cmd.barrier(toWrite, {});
    sf::ComputePassDesc pass;
    pass.name = "mpm simulate";
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginComputePass(pass);
    if (simulated_ == 0) {
        for (const Kernel kernel :
             {ClearCells, ResetParticles, CountParticles, FindVolumes, ClearCells}) {
            dispatch(cmd, kernel, paramsOffset);
        }
    }
    for (uint64_t step = simulated_ * kStepsPerFrame; step < number * kStepsPerFrame; ++step) {
        for (const Kernel kernel : {Scatter, UpdateGrid, Gather}) {
            dispatch(cmd, kernel, paramsOffset);
        }
    }
    cmd.endComputePass();
    const sf::BufferBarrier toRead[] = {{particles_, sf::Access::ComputeWrite, kParticlesRead}};
    cmd.barrier(toRead, {});
    simulated_ = number;
}

bool Mpm::showsSplats(const DemoTarget& target) const {
    int32_t on = 0;
    std::memcpy(&on, &target.params[ProjectSplats][pipelines_.switchOffset], sizeof(on));
    return on != 0;
}

bool Mpm::prepareSplats(sf::CommandList& cmd, uint32_t viewOffset, const DemoTarget& target) const {
    bool ok = false;
    const uint32_t offsets[] = {copyParams(cmd, target.params[ProjectSplats], &ok), viewOffset};
    if (!ok) return false;
    constexpr sf::Access kWrite = sf::Access::ComputeWrite;
    const sf::BufferBarrier toWrite[] = {{splats_, sf::Access::None, kWrite},
                                         {sorted_.keys, sf::Access::None, kWrite},
                                         {sorted_.values, sf::Access::None, kWrite}};
    cmd.barrier(toWrite, {});
    sf::ComputePassDesc pass;
    pass.name = "mpm project";
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginComputePass(pass);
    cmd.setPipeline(pipelines_.project);
    cmd.setBindGroup(0, pipelines_.projectGroup, offsets);
    cmd.setPushConstants(&particleCount_, sizeof(particleCount_));
    cmd.dispatch((particleCount_ + kGroupSize - 1) / kGroupSize, 1, 1);
    cmd.endComputePass();
    const sf::Result result = sortJob_.record(cmd, kWrite, target.timer->pass("mpm sort"));
    const sf::BufferBarrier toRead[] = {{splats_, kWrite, sf::Access::GraphicsRead},
                                        {sorted_.values, kWrite, sf::Access::GraphicsRead}};
    cmd.barrier(toRead, {});
    return result == sf::Result::Ok;
}

void Mpm::draw(sf::CommandList& cmd, uint32_t viewOffset, bool splats,
               const DemoTarget& target) const {
    bool ok = splats;  // they have no params
    const uint32_t paramsOffset = ok ? 0 : copyParams(cmd, target.params[DrawBalls], &ok);
    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    sf::RenderPassDesc pass;
    pass.name = "mpm draw";
    pass.colors = colors;
    pass.timestamps = target.timer->pass(pass.name);
    if (!splats) pass.depth.view = depthView_;
    cmd.beginRenderPass(pass);
    if (ok) {
        const uint32_t offsets[] = {paramsOffset, viewOffset};
        const sf::BindGroupHandle group = splats ? pipelines_.splatGroup : pipelines_.ballGroup;
        const sf::Span<const uint32_t> groupOffsets =
            splats ? sf::Span<const uint32_t>(&viewOffset, 1) : sf::Span<const uint32_t>(offsets);
        sf::DrawArgs args;
        args.vertexCount = 3;
        cmd.setPipeline(splats ? pipelines_.splatFloor : pipelines_.ballFloor);
        cmd.setBindGroup(0, group, groupOffsets);
        cmd.draw(args);
        args.vertexCount = 6;
        args.instanceCount = particleCount_;
        cmd.setPipeline(splats ? pipelines_.splats : pipelines_.balls);
        cmd.setBindGroup(0, group, groupOffsets);
        cmd.draw(args);
    }
    cmd.endRenderPass();
}

void Mpm::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    simulate(cmd, frame.number, target);
    sf::TextureBarrier toTarget[2];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_;
    toTarget[1].after = sf::Access::DepthWrite;
    cmd.barrier({}, toTarget);
    const sf::TransientAlloc allocated = cmd.allocTransient(sizeof(View));
    if (!allocated.cpu) return;
    const View view = makeView(frame.camera, target.width, target.height);
    std::memcpy(allocated.cpu, &view, sizeof(view));
    const auto viewOffset = static_cast<uint32_t>(allocated.offset);
    const bool splats = showsSplats(target);
    if (splats && !prepareSplats(cmd, viewOffset, target)) return;
    draw(cmd, viewOffset, splats, target);
}
