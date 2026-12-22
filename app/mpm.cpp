#include "mpm.h"

#include <cstring>
#include <utility>

namespace sf = sameframe;

namespace {

constexpr const char* kShaders[] = {"mpm", "mpm_draw"};
constexpr uint32_t kStepsPerFrame = 8;
constexpr uint32_t kCellCount = 64 * 64 * 64;
constexpr uint32_t kGroupSize = 64;
constexpr uint32_t kParticleBytes = 192;  // Particle in mpm_common.slang

// matches View in mpm_draw.slang
struct View {
    sf::Mat4 clipFromWorld;
    sf::Vec4 right;
    sf::Vec4 up;
    sf::Vec4 back;
};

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

uint32_t copyParams(sf::CommandList& cmd, const std::vector<uint8_t>& values, bool* ok) {
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    *ok = params.cpu != nullptr;
    if (*ok) std::memcpy(params.cpu, values.data(), values.size());
    return static_cast<uint32_t>(params.offset);
}

}

sf::Span<const char* const> Mpm::shaders() const { return kShaders; }

void Mpm::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    sf::lookAt(camera, camera.position + sf::vec3(-0.4f, -0.35f, -1.0f));
    orbit.focus(camera, sf::vec3(0.0f, 1.0f, 0.0f), 3.8f);
}

sf::Result Mpm::init(sf::Device& device) {
    const std::vector<MpmStart> start = makeMarbleKnot(surfaceCount_);
    particleCount_ = static_cast<uint32_t>(start.size());
    const sf::Result result = createBuffers(device);
    return result == sf::Result::Ok ? uploadStart(device, start) : result;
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
        const sf::BufferBarrier after[] = {
            {start_, sf::Access::CopyWrite, sf::Access::ComputeRead | sf::Access::GraphicsRead},
            {particles_, sf::Access::None, sf::Access::GraphicsRead}};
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
    sf::Result result = createKernels(device, programs[0], &next);
    if (result == sf::Result::Ok) result = createDrawing(device, programs[1], format, &next);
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
        sf::ComputePipelineDesc desc;
        desc.name = kNames[i];
        desc.shader = shaderCode(program, kNames[i]);
        desc.layout = out->simLayout.pipelineLayout();
        desc.workgroupSize[0] = kGroupSize;
        result = desc.shader.code.count == 0 ? sf::Result::InvalidArgument
                                             : device.createComputePipeline(desc, &out->kernels[i]);
    }
    return result;
}

sf::Result Mpm::createDrawing(sf::Device& device, const sf::ShaderProgram& program,
                              sf::Format format, Pipelines* out) const {
    sf::Result result = out->drawLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[4];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(View);
    entries[2].buffer = start_;
    entries[3].buffer = particles_;
    result = createGroup(device, program, out->drawLayout, entries, &out->drawGroup);
    if (result != sf::Result::Ok) return result;

    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "mpm particles";
    desc.vertex = shaderCode(program, "particleVertex");
    desc.fragment = shaderCode(program, "particleFragment");
    desc.layout = out->drawLayout.pipelineLayout();
    desc.cull = sf::CullMode::None;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    result = device.createRenderPipeline(desc, &out->particles);
    if (result != sf::Result::Ok) return result;
    desc.name = "mpm floor";
    desc.vertex = shaderCode(program, "floorVertex");
    desc.fragment = shaderCode(program, "floorFragment");
    return device.createRenderPipeline(desc, &out->floor);
}

void Mpm::destroy(sf::Device& device, Pipelines& pipelines) {
    device.destroy(pipelines.floor);
    device.destroy(pipelines.particles);
    for (const sf::PipelineHandle kernel : pipelines.kernels) device.destroy(kernel);
    device.destroy(pipelines.drawGroup);
    device.destroy(pipelines.simGroup);
    pipelines.drawLayout.shutdown(device);
    pipelines.simLayout.shutdown(device);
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
    for (const sf::BufferHandle buffer : {start_, particles_, cells_, velocities_}) {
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
    const uint32_t paramsOffset = copyParams(cmd, target.params[0], &ok);
    if (!ok) return;
    if (number < simulated_) simulated_ = 0;
    const sf::BufferBarrier toWrite[] = {
        {particles_, sf::Access::GraphicsRead, sf::Access::ComputeWrite}};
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
    const sf::BufferBarrier toRead[] = {
        {particles_, sf::Access::ComputeWrite, sf::Access::GraphicsRead}};
    cmd.barrier(toRead, {});
    simulated_ = number;
}

void Mpm::draw(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) const {
    bool ok = false;
    const uint32_t paramsOffset = copyParams(cmd, target.params[1], &ok);
    const sf::TransientAlloc view = cmd.allocTransient(sizeof(View));
    sf::TextureBarrier toTarget[2];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_;
    toTarget[1].after = sf::Access::DepthWrite;
    cmd.barrier({}, toTarget);

    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[0] = 0.05f;
    colors[0].clear[1] = 0.05f;
    colors[0].clear[2] = 0.08f;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "mpm draw";
    pass.colors = colors;
    pass.timestamps = target.timer->pass(pass.name);
    pass.depth.view = depthView_;
    cmd.beginRenderPass(pass);
    if (ok && view.cpu) {
        const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
        View data;
        data.clipFromWorld = sf::cameraMatrices(frame.camera, aspect).viewProj;
        data.right = sf::vec4(frame.camera.right(), 0.0f);
        data.up = sf::vec4(frame.camera.up(), 0.0f);
        data.back = sf::vec4(frame.camera.forward() * -1.0f, 0.0f);
        std::memcpy(view.cpu, &data, sizeof(data));
        const uint32_t offsets[] = {paramsOffset, static_cast<uint32_t>(view.offset)};
        sf::DrawArgs args;
        args.vertexCount = 6;
        cmd.setPipeline(pipelines_.floor);
        cmd.setBindGroup(0, pipelines_.drawGroup, offsets);
        cmd.draw(args);
        args.instanceCount = particleCount_;
        cmd.setPipeline(pipelines_.particles);
        cmd.setBindGroup(0, pipelines_.drawGroup, offsets);
        cmd.draw(args);
    }
    cmd.endRenderPass();
}

void Mpm::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    simulate(cmd, frame.number, target);
    draw(cmd, frame, target);
}
