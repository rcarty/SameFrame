#include "strict/gpu.h"

#include <algorithm>
#include <cstring>

#include "gpu_upload.h"
#include "program_layout.h"

namespace sf = sameframe;

namespace {

using sf::Access;

constexpr uint64_t kArgumentBytes = sizeof(sf::DispatchArgs);

void onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    if (result != sf::Result::Ok) return;
    auto* out = static_cast<Words*>(user);
    out->resize(size / sizeof(uint32_t));
    std::memcpy(out->data(), data, size);
}

uint64_t bytesOf(const Words& words) { return words.size() * sizeof(uint32_t); }

uint32_t rowPitch(const Draw& draw) {
    const uint32_t bytes = draw.size * draw.texelBytes;
    return (bytes + sf::kTextureRowAlignment - 1) / sf::kTextureRowAlignment *
           sf::kTextureRowAlignment;
}

sf::BufferBarrier barrierFor(sf::BufferHandle buffer, Access before, Access after) {
    sf::BufferBarrier barrier;
    barrier.buffer = buffer;
    barrier.before = before;
    barrier.after = after;
    return barrier;
}

sf::TextureBarrier barrierFor(sf::TextureHandle texture, Access before, Access after) {
    sf::TextureBarrier barrier;
    barrier.texture = texture;
    barrier.before = before;
    barrier.after = after;
    return barrier;
}

}

float asFloat(uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

uint32_t asUint(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

Words asWords(const std::vector<float>& values) {
    Words words(values.size());
    std::transform(values.begin(), values.end(), words.begin(), asUint);
    return words;
}

struct Gpu::Job {
    ProgramLayout layout;
    sf::BindGroupHandle group;
    bool uniform = false;
    std::vector<sf::PipelineHandle> pipelines;
    sf::BufferHandle input;
    sf::BufferHandle output;
    sf::BufferHandle counters;
    sf::BufferHandle arguments;
    sf::BufferHandle readback;
    sf::TextureHandle texture;
    sf::TextureViewHandle textureView;
    sf::SamplerHandle sampler;
    sf::TextureHandle target;
    sf::TextureViewHandle targetView;
    sf::TextureHandle depth;
    sf::TextureViewHandle depthView;
};

Gpu::Gpu(sf::Device& device, const std::string& shaders, bool broken)
    : device_(device), compiler_(broken ? shaders + "/broken" : shaders) {}

Gpu::~Gpu() = default;

bool Gpu::ok(sf::Result result, const char* what) {
    if (result == sf::Result::Ok) return true;
    if (problem_.empty()) problem_ = std::string("can't make the ") + what;
    return false;
}

const sf::ShaderProgram* Gpu::program(const char* file) {
    const auto found = programs_.find(file);
    if (found != programs_.end()) return &found->second;
    sf::ShaderProgram compiled;
    std::string messages;
    if (!compiler_.compile(device_.caps().backend, file, &compiled, &messages)) {
        problem_ = messages;
        return nullptr;
    }
    return &programs_.emplace(file, std::move(compiled)).first->second;
}

bool Gpu::makeBuffer(const char* name, uint64_t bytes, sf::BufferUsage usage, sf::Memory memory,
                     sf::BufferHandle* out) {
    sf::BufferDesc desc;
    desc.name = name;
    desc.size = bytes;
    desc.usage = usage;
    desc.memory = memory;
    return ok(device_.createBuffer(desc, out), name);
}

bool Gpu::makeTexture(const TestTexture& texture, Job* job) {
    sf::TextureDesc desc;
    desc.name = "test texture";
    desc.format = texture.format;
    desc.size = {texture.size, texture.size, 1};
    desc.mipCount = texture.mipCount;
    desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
    if (!ok(device_.createTexture(desc, &job->texture), "texture")) return false;
    sf::TextureViewDesc view;
    view.texture = job->texture;
    GpuUpload upload(device_);
    return ok(device_.createTextureView(view, &job->textureView), "texture view") &&
           ok(upload.texture(job->texture, texture.texels.data(), texture.size, texture.size,
                             texture.mipCount, 0, texture.texelBytes),
              "texture upload") &&
           ok(upload.finish(), "texture upload");
}

// every test shader names its buffers the same way, so the type says which one to use
bool Gpu::makeGroup(const sf::ShaderProgram& program, Job* job) {
    if (!ok(job->layout.init(device_, program), "layout")) return false;
    std::vector<sf::BindGroupEntry> entries;
    bool haveOutput = false;
    for (const sf::BindGroupLayoutEntry& wanted : program.groups[0].entries) {
        sf::BindGroupEntry entry;
        entry.slot = wanted.slot;
        switch (wanted.type) {
            case sf::BindingType::UniformBufferDynamic:
                entry.buffer = device_.transientBuffer();
                entry.size = sf::kUniformAlignment;
                job->uniform = true;
                break;
            case sf::BindingType::StorageBufferRead:
                entry.buffer = job->input;
                break;
            case sf::BindingType::StorageBufferReadWrite:
                entry.buffer = haveOutput ? job->counters : job->output;
                haveOutput = true;
                break;
            case sf::BindingType::SampledTexture:
                entry.texture = job->textureView;
                break;
            default:
                entry.sampler = job->sampler;
                break;
        }
        entries.push_back(entry);
    }
    sf::BindGroupDesc desc;
    desc.name = "strict test";
    desc.layout = job->layout.group(0);
    desc.entries = {entries.data(), entries.size()};
    return ok(device_.createBindGroup(desc, &job->group), "bind group");
}

void Gpu::recordSteps(sf::CommandList& cmd, const Compute& compute, const Job& job) {
    uint32_t offset = 0;
    if (job.uniform) {
        const sf::TransientAlloc memory = cmd.allocTransient(sf::kUniformAlignment);
        if (!memory.cpu) return;
        std::memcpy(memory.cpu, compute.uniform.data(), bytesOf(compute.uniform));
        offset = static_cast<uint32_t>(memory.offset);
    }
    if (job.texture) {
        const sf::TextureBarrier barrier[] = {
            barrierFor(job.texture, Access::GraphicsRead, Access::ComputeRead)};
        cmd.barrier({}, barrier);
    }
    for (size_t i = 0; i < compute.steps.size(); ++i) {
        const Step& step = compute.steps[i];
        if (step.indirect) {
            const sf::BufferBarrier toCopy[] = {
                barrierFor(job.counters, Access::ComputeWrite, Access::CopyRead),
                barrierFor(job.arguments, Access::None, Access::CopyWrite)};
            cmd.barrier(toCopy, {});
            cmd.copyBuffer(job.arguments, 0, job.counters, 0, kArgumentBytes);
            const sf::BufferBarrier toRun[] = {
                barrierFor(job.counters, Access::CopyRead, Access::ComputeWrite),
                barrierFor(job.arguments, Access::CopyWrite, Access::IndirectRead)};
            cmd.barrier(toRun, {});
        }
        sf::ComputePassDesc pass;
        pass.name = step.entry;
        cmd.beginComputePass(pass);
        cmd.setPipeline(job.pipelines[i]);
        const uint32_t offsets[] = {offset};
        cmd.setBindGroup(0, job.group, {offsets, job.uniform ? size_t{1} : size_t{0}});
        if (step.indirect) {
            cmd.dispatchIndirect(job.arguments, 0);
        } else {
            cmd.dispatch(step.groups, 1, 1);
        }
        cmd.endComputePass();
        const bool last = i + 1 == compute.steps.size();
        const Access next = last ? Access::CopyRead : Access::ComputeWrite;
        const sf::BufferBarrier after[] = {barrierFor(job.output, Access::ComputeWrite, next),
                                           barrierFor(job.counters, Access::ComputeWrite, next)};
        cmd.barrier(after, {});
    }
    const uint64_t outputBytes = uint64_t{compute.outputWords} * sizeof(uint32_t);
    cmd.copyBuffer(job.readback, 0, job.output, 0, outputBytes);
    cmd.copyBuffer(job.readback, outputBytes, job.counters, 0, bytesOf(compute.counters));
}

Words Gpu::finish(sf::CommandList* cmd, sf::BufferHandle readback, uint64_t bytes) {
    Words words;
    sf::CommandList* const lists[] = {cmd};
    bool good = ok(device_.submit(lists), "submit");
    good = good && ok(device_.readBuffer(readback, 0, bytes, onRead, &words), "read");
    device_.endFrame();
    good = ok(device_.waitIdle(), "wait") && good;
    if (good && bytesOf(words) != bytes) ok(sf::Result::DeviceLost, "read");
    return words;
}

Words Gpu::run(const Compute& compute) {
    counters_.assign(compute.counters.size(), 0);
    const sf::ShaderProgram* compiled = program(compute.file);
    if (!compiled) return Words(compute.outputWords);
    using Usage = sf::BufferUsage;
    const uint64_t outputBytes = uint64_t{compute.outputWords} * sizeof(uint32_t);
    const uint64_t bytes = outputBytes + bytesOf(compute.counters);
    const Usage storage = Usage::Storage | Usage::CopySrc | Usage::CopyDst;
    Job job;
    bool good =
        makeBuffer("input", bytesOf(compute.input), storage, sf::Memory::Device, &job.input) &&
        makeBuffer("output", outputBytes, storage, sf::Memory::Device, &job.output) &&
        makeBuffer("counters", bytesOf(compute.counters), storage, sf::Memory::Device,
                   &job.counters) &&
        makeBuffer("arguments", kArgumentBytes, Usage::Indirect | Usage::CopyDst,
                   sf::Memory::Device, &job.arguments) &&
        makeBuffer("readback", bytes, Usage::CopyDst, sf::Memory::Readback, &job.readback);
    if (good && compute.texture.size != 0) {
        good = makeTexture(compute.texture, &job) &&
               ok(device_.createSampler(compute.sampler, &job.sampler), "sampler");
    }
    good = good && makeGroup(*compiled, &job);
    for (const Step& step : compute.steps) {
        const sf::ShaderEntryPoint* entry = good ? compiled->find(step.entry) : nullptr;
        if (!entry) {
            good = ok(sf::Result::InvalidArgument, step.entry);
            break;
        }
        sf::ComputePipelineDesc desc;
        desc.name = step.entry;
        desc.shader = shaderCode(*compiled, step.entry);
        desc.layout = job.layout.pipelineLayout();
        std::copy(std::begin(entry->workgroupSize), std::end(entry->workgroupSize),
                  desc.workgroupSize);
        good = ok(device_.createComputePipeline(desc, &job.pipelines.emplace_back()), step.entry);
    }
    if (good) {
        const Words zeros(compute.outputWords);
        GpuUpload upload(device_);
        good = ok(upload.buffer(job.input, compute.input.data(), bytesOf(compute.input),
                                Access::ComputeRead),
                  "input") &&
               ok(upload.buffer(job.output, zeros.data(), outputBytes, Access::ComputeWrite),
                  "output") &&
               ok(upload.buffer(job.counters, compute.counters.data(), bytesOf(compute.counters),
                                Access::ComputeWrite),
                  "counters") &&
               ok(upload.finish(), "upload");
    }
    Words words;
    if (good && ok(device_.beginFrame(), "frame")) {
        sf::CommandList* cmd = device_.beginCommands("strict test");
        recordSteps(*cmd, compute, job);
        words = finish(cmd, job.readback, bytes);
    }
    destroy(job);
    if (!problem_.empty()) return Words(compute.outputWords);
    counters_.assign(words.begin() + static_cast<ptrdiff_t>(compute.outputWords), words.end());
    words.resize(compute.outputWords);
    return words;
}

Words Gpu::run(const char* file, const char* entry, const Words& input, size_t outputWords,
               uint32_t groups) {
    Compute compute;
    compute.file = file;
    compute.steps = {{entry, groups}};
    compute.input = input;
    compute.outputWords = outputWords;
    return run(compute);
}

bool Gpu::makeTargets(const Draw& draw, Job* job) {
    sf::TextureDesc desc;
    desc.name = "target";
    desc.format = draw.format;
    desc.size = {draw.size, draw.size, 1};
    desc.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::CopySrc;
    sf::TextureViewDesc view;
    if (!ok(device_.createTexture(desc, &job->target), "target")) return false;
    view.texture = job->target;
    if (!ok(device_.createTextureView(view, &job->targetView), "target view")) return false;
    if (!draw.depth) return true;
    desc.name = "depth";
    desc.format = sf::Format::Depth32Float;
    desc.usage = sf::TextureUsage::RenderTarget;
    if (!ok(device_.createTexture(desc, &job->depth), "depth")) return false;
    view.texture = job->depth;
    return ok(device_.createTextureView(view, &job->depthView), "depth view");
}

void Gpu::recordDraw(sf::CommandList& cmd, const Draw& draw, const Job& job) {
    std::vector<sf::TextureBarrier> toDraw = {
        barrierFor(job.target, Access::None, Access::ColorTarget)};
    if (draw.depth) toDraw.push_back(barrierFor(job.depth, Access::None, Access::DepthWrite));
    cmd.barrier({}, {toDraw.data(), toDraw.size()});
    sf::ColorAttachment colors[1];
    colors[0].view = job.targetView;
    std::copy(std::begin(draw.clear), std::end(draw.clear), colors[0].clear);
    sf::RenderPassDesc pass;
    pass.name = draw.fragment;
    pass.colors = colors;
    pass.depth.view = job.depthView;
    cmd.beginRenderPass(pass);
    cmd.setPipeline(job.pipelines[0]);
    cmd.setBindGroup(0, job.group);
    for (const sf::DrawArgs& args : draw.draws) cmd.draw(args);
    cmd.endRenderPass();
    const sf::TextureBarrier toCopy[] = {
        barrierFor(job.target, Access::ColorTarget, Access::CopyRead)};
    cmd.barrier({}, toCopy);
    sf::BufferTextureCopy copy;
    copy.buffer = job.readback;
    copy.bytesPerRow = rowPitch(draw);
    copy.rowsPerImage = draw.size;
    copy.texture = job.target;
    copy.size = {draw.size, draw.size, 1};
    cmd.copyTextureToBuffer(copy);
}

Words Gpu::draw(const Draw& draw) {
    const size_t rowWords = size_t{draw.size} * draw.texelBytes / sizeof(uint32_t);
    const sf::ShaderProgram* compiled = program("strict_draw");
    if (!compiled) return Words(rowWords * draw.size);
    using Usage = sf::BufferUsage;
    const uint64_t bytes = uint64_t{rowPitch(draw)} * draw.size;
    Job job;
    bool good =
        makeBuffer("input", bytesOf(draw.input), Usage::Storage | Usage::CopyDst,
                   sf::Memory::Device, &job.input) &&
        makeBuffer("readback", bytes, Usage::CopyDst, sf::Memory::Readback, &job.readback) &&
        makeTargets(draw, &job) && makeGroup(*compiled, &job);
    if (good) {
        sf::ColorTargetState targets[1];
        targets[0].format = draw.format;
        targets[0].blend = draw.blend;
        sf::RenderPipelineDesc desc;
        desc.name = draw.fragment;
        desc.vertex = shaderCode(*compiled, draw.vertex);
        desc.fragment = shaderCode(*compiled, draw.fragment);
        desc.layout = job.layout.pipelineLayout();
        desc.cull = sf::CullMode::None;
        desc.colorTargets = targets;
        if (draw.depth) {
            desc.depthFormat = sf::Format::Depth32Float;
            desc.depthWrite = true;
            desc.depthCompare = sf::CompareOp::Greater;
        }
        good = ok(device_.createRenderPipeline(desc, &job.pipelines.emplace_back()), draw.fragment);
    }
    if (good) {
        GpuUpload upload(device_);
        good = ok(upload.buffer(job.input, draw.input.data(), bytesOf(draw.input),
                                Access::GraphicsRead),
                  "input") &&
               ok(upload.finish(), "upload");
    }
    Words padded;
    if (good && ok(device_.beginFrame(), "frame")) {
        sf::CommandList* cmd = device_.beginCommands("strict test");
        recordDraw(*cmd, draw, job);
        padded = finish(cmd, job.readback, bytes);
    }
    destroy(job);
    if (!problem_.empty()) return Words(rowWords * draw.size);
    Words words;
    for (size_t y = 0; y < draw.size; ++y) {
        const auto row = padded.begin() + static_cast<ptrdiff_t>(y * rowPitch(draw) / 4);
        words.insert(words.end(), row, row + static_cast<ptrdiff_t>(rowWords));
    }
    return words;
}

void Gpu::destroy(Job& job) {
    for (const sf::PipelineHandle pipeline : job.pipelines) device_.destroy(pipeline);
    device_.destroy(job.group);
    job.layout.shutdown(device_);
    for (const sf::BufferHandle buffer :
         {job.input, job.output, job.counters, job.arguments, job.readback}) {
        device_.destroy(buffer);
    }
    device_.destroy(job.sampler);
    for (const sf::TextureViewHandle view : {job.textureView, job.targetView, job.depthView}) {
        device_.destroy(view);
    }
    for (const sf::TextureHandle texture : {job.texture, job.target, job.depth}) {
        device_.destroy(texture);
    }
}
