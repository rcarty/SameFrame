#include "user_shader.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include "gpu_upload.h"
#include "maths.h"
#include "user_shader_files.h"

namespace sf = sameframe;

namespace {

constexpr float kFramesPerSecond = 60.0f;
constexpr uint32_t kClearThreads = 256;  // same as clear_buffer.slang
constexpr uint32_t kClearBytes = 16;     // for each of them
constexpr sf::Access kAnyRead = sf::Access::ComputeRead | sf::Access::GraphicsRead;

// same as Frame in sameframe.slang
struct FrameData {
    float resolution[2];
    float time;
    uint32_t number;
    sf::Vec4 cameraPosition;
    sf::Vec4 cameraRight;
    sf::Vec4 cameraUp;
    sf::Vec4 cameraForward;
};
static_assert(sizeof(FrameData) == 80);

FrameData frameData(const DemoFrame& frame, const DemoTarget& target) {
    const auto width = static_cast<float>(target.width);
    const auto height = static_cast<float>(target.height);
    const float up = std::tan(frame.camera.fovY * 0.5f);
    FrameData data = {};
    data.resolution[0] = width;
    data.resolution[1] = height;
    data.time = static_cast<float>(frame.number) / kFramesPerSecond;
    data.number = static_cast<uint32_t>(frame.number);
    data.cameraPosition = sf::vec4(frame.camera.position, 1.0f);
    data.cameraRight = sf::vec4(frame.camera.right() * (up * width / height), 0.0f);
    data.cameraUp = sf::vec4(frame.camera.up() * up, 0.0f);
    data.cameraForward = sf::vec4(frame.camera.forward(), 0.0f);
    return data;
}

uint32_t countStages(const sf::ShaderProgram& program, sf::ShaderStage stage) {
    uint32_t count = 0;
    for (const sf::ShaderEntryPoint& entry : program.entryPoints) {
        if (entry.stage == stage) ++count;
    }
    return count;
}

}

UserShader::UserShader(const std::string& path) : path_(path.empty() ? "example" : path) {
    names_[0] = path_.c_str();
    names_[1] = "blit";
    names_[2] = "clear_buffer";
}

std::string UserShader::checkBinding(const sf::BindGroupLayoutEntry& entry,
                                     const sf::ShaderBinding& binding, Resource* out) {
    const std::string name = "\"" + binding.name + "\" ";
    out->slot = entry.slot;
    out->stride = std::max(entry.structStride, 4u);
    out->count = binding.count;
    switch (entry.type) {
        case sf::BindingType::UniformBufferDynamic:
            out->kind = binding.name == "params" ? Kind::Params : Kind::Frame;
            if (binding.name == "params") return {};
            if (binding.name != "frame") {
                return name + "has to be called params, for sliders, or be the Frame.";
            }
            if (binding.bytes <= sizeof(FrameData)) return {};
            return "The frame buffer has to be the Frame from sameframe.slang.";
        case sf::BindingType::StorageTextureWrite:
            out->kind = Kind::Output;
            if (binding.name == "output" && entry.textureKind == sf::TextureKind::Tex2D &&
                entry.storageFormat == sf::Format::RGBA32Float) {
                return {};
            }
            return name + "can't be written to. Only an RWTexture2D<float4> output can.";
        case sf::BindingType::SampledTexture:
            out->kind = Kind::Picture;
            if (entry.textureKind == sf::TextureKind::Tex2D &&
                entry.sampleType == sf::SampleType::Float) {
                return {};
            }
            return name + "has to be a Texture2D of floats.";
        case sf::BindingType::Sampler:
            out->kind = Kind::Sampler;
            return {};
        case sf::BindingType::StorageBufferRead:
            out->kind = Kind::Data;
            if (!binding.file.empty()) return {};
            return name + "needs a [File(\"name.bin\")] to fill it, or to be a RWStructuredBuffer.";
        case sf::BindingType::StorageBufferReadWrite:
            out->kind = Kind::Scratch;
            if (!binding.file.empty()) return name + "can't have a file, as it starts at 0.";
            if (binding.perPixel != (binding.count > 0)) return {};
            return name + "needs a [Count(100)] or a [PerPixel] to say how big it is.";
        default:
            return name + "is a kind of binding that isn't supported yet.";
    }
}

// what's wrong with it, or empty
std::string UserShader::checkProgram(const sf::ShaderProgram& program, const sf::Caps& caps,
                                     Pipelines* out) {
    const uint32_t vertex = countStages(program, sf::ShaderStage::Vertex);
    const uint32_t fragment = countStages(program, sf::ShaderStage::Fragment);
    const uint32_t compute = countStages(program, sf::ShaderStage::Compute);
    if (fragment + compute == 0 || fragment > 1 || vertex > fragment) {
        return "This file needs a function marked [shader(\"fragment\")] or [shader(\"compute\")]. "
               "It can have several compute shaders, but only one fragment and one vertex shader.";
    }
    if (program.pushConstantBytes > 0) return "Put the constant buffer in a ParameterBlock.";
    if (program.find(sf::ShaderStage::Mesh) || program.find(sf::ShaderStage::Task)) {
        return "Shaders of your own can't use mesh shaders yet.";
    }
    if (program.bindless) return "Shaders of your own can't use bindless handles yet.";
    if (program.groups.size() > sf::kMaxBindGroups) return "There are too many ParameterBlocks.";
    uint32_t outputs = 0;
    for (const sf::ShaderGroup& group : program.groups) {
        std::vector<Resource>& resources = out->resources.emplace_back();
        for (size_t i = 0; i < group.entries.size(); ++i) {
            Resource& item = resources.emplace_back();
            const std::string error = checkBinding(group.entries[i], group.bindings[i], &item);
            if (!error.empty()) return error;
            if (item.kind == Kind::Output) ++outputs;
        }
    }
    if (outputs != (fragment == 0 ? 1U : 0U)) {
        return fragment == 0 ? "Without a fragment shader, this needs one RWTexture2D<float4> "
                               "output to write its picture to."
                             : "With a fragment shader, there's no need for an output texture.";
    }
    out->showsOutput = outputs == 1;
    out->paramsBytes = program.paramsBytes;
    for (const sf::ShaderEntryPoint& entry : program.entryPoints) {
        for (int i = 0; i < 3; ++i) {
            if (entry.threads[i] / entry.workgroupSize[i] < caps.maxWorkgroupsPerDimension)
                continue;
            return "[Run] asks for too many threads in " + entry.name + ".";
        }
    }
    return {};
}

sf::Result UserShader::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                  sf::Format format) {
    Pipelines next;
    error_ = checkProgram(programs[0], device.caps(), &next);
    if (error_.empty()) error_ = loadResources(device, programs[0], next);
    const sf::Result result =
        error_.empty() ? create(device, programs, format, &next) : sf::Result::InvalidArgument;
    destroy(device, result == sf::Result::Ok ? pipelines_ : next);
    if (result == sf::Result::Ok) pipelines_ = std::move(next);
    return result;
}

std::string UserShader::loadResources(sf::Device& device, const sf::ShaderProgram& program,
                                      Pipelines& pipelines) {
    GpuUpload upload(device);
    sf::Result result = sf::Result::Ok;
    for (size_t i = 0; i < pipelines.resources.size() && result == sf::Result::Ok; ++i) {
        for (size_t k = 0; k < pipelines.resources[i].size() && result == sf::Result::Ok; ++k) {
            Resource& item = pipelines.resources[i][k];
            const sf::ShaderBinding& binding = program.groups[i].bindings[k];
            if (item.kind == Kind::Sampler) {
                sf::SamplerDesc desc;
                if (binding.nearest) {
                    desc.minFilter = desc.magFilter = desc.mipFilter = sf::Filter::Nearest;
                }
                if (binding.clamp) {
                    desc.addressU = desc.addressV = desc.addressW = sf::AddressMode::ClampToEdge;
                }
                result = device.createSampler(desc, &item.sampler);
            } else if (item.kind == Kind::Picture) {
                sf::Image image = testPicture();
                std::string error =
                    binding.file.empty() ? std::string() : loadPicture(binding.file, &image);
                if (!error.empty()) return error;
                if (std::max(image.width, image.height) > device.caps().maxTextureSize2D) {
                    return "The picture for \"" + binding.name + "\" is too big for this GPU.";
                }
                sf::TextureDesc desc;
                desc.name = binding.name.c_str();
                desc.format = sf::Format::RGBA8Unorm;
                desc.size = {image.width, image.height, 1};
                desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
                result = device.createTexture(desc, &item.texture);
                if (result != sf::Result::Ok) break;
                sf::TextureViewDesc view;
                view.texture = item.texture;
                result = device.createTextureView(view, &item.view);
                if (result != sf::Result::Ok) break;
                result = upload.texture(item.texture, image.rgba.data(), image.width, image.height,
                                        1, 0, 4, kAnyRead);
            } else if (item.kind == Kind::Data) {
                std::vector<uint8_t> bytes;
                std::string error = loadBytes(binding.file, &bytes);
                if (!error.empty()) return error;
                item.bytes = bytes.size() / item.stride * item.stride;
                if (item.bytes == 0 || item.bytes > device.caps().maxStorageBindingSize) {
                    return "The file for \"" + binding.name + "\" is the wrong size.";
                }
                sf::BufferDesc desc;
                desc.name = binding.name.c_str();
                desc.size = item.bytes;
                desc.usage = sf::BufferUsage::Storage | sf::BufferUsage::CopyDst;
                result = device.createBuffer(desc, &item.buffer);
                if (result != sf::Result::Ok) break;
                result = upload.buffer(item.buffer, bytes.data(), item.bytes, kAnyRead);
            }
        }
    }
    if (result == sf::Result::Ok) result = upload.finish();
    return result == sf::Result::Ok ? std::string() : "The GPU couldn't load its files.";
}

sf::Result UserShader::createSteps(sf::Device& device, const sf::ShaderProgram& program,
                                   const sf::ShaderProgram& clear, Pipelines* out) {
    for (const sf::ShaderEntryPoint& entry : program.entryPoints) {
        if (entry.stage != sf::ShaderStage::Compute) continue;
        Step& step = out->steps.emplace_back();
        step.name = entry.name;
        std::copy_n(entry.workgroupSize, 3, step.workgroup);
        std::copy_n(entry.threads, 3, step.threads);
        sf::ComputePipelineDesc desc;
        desc.name = step.name.c_str();
        desc.shader = shaderCode(program, entry.name.c_str());
        desc.layout = out->layout.pipelineLayout();
        std::copy_n(entry.workgroupSize, 3, desc.workgroupSize);
        const sf::Result result = device.createComputePipeline(desc, &step.pipeline);
        if (result != sf::Result::Ok) return result;
    }
    const sf::Result result = out->clearLayout.init(device, clear);
    if (result != sf::Result::Ok) return result;
    sf::ComputePipelineDesc desc;
    desc.name = "clear buffer";
    desc.shader = shaderCode(clear, sf::ShaderStage::Compute);
    desc.layout = out->clearLayout.pipelineLayout();
    desc.workgroupSize[0] = kClearThreads;
    return device.createComputePipeline(desc, &out->clear);
}

sf::Result UserShader::create(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                              sf::Format format, Pipelines* out) {
    const sf::ShaderProgram& program = programs[0];
    const sf::ShaderProgram& show = programs[1];
    sf::Result result = out->layout.init(device, program);
    if (result == sf::Result::Ok) result = createSteps(device, program, programs[2], out);
    if (result != sf::Result::Ok) return result;

    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc draw;
    draw.name = "your shader";
    draw.cull = sf::CullMode::None;
    draw.colorTargets = targets;
    draw.vertex =
        shaderCode(program.find(sf::ShaderStage::Vertex) ? program : show, sf::ShaderStage::Vertex);
    draw.fragment = shaderCode(out->showsOutput ? show : program, sf::ShaderStage::Fragment);
    draw.layout = out->layout.pipelineLayout();
    if (out->showsOutput) {
        // 32-bit floats can't be filtered everywhere
        sf::ShaderProgram layout;
        layout.groups = show.groups;
        layout.groups[0].entries[0].sampleType = sf::SampleType::UnfilterableFloat;
        result = out->showLayout.init(device, layout);
        if (result != sf::Result::Ok) return result;
        draw.name = "show output";
        draw.layout = out->showLayout.pipelineLayout();
    }
    result = device.createRenderPipeline(draw, &out->draw);
    if (result != sf::Result::Ok) return result;
    return output_ ? createGroups(device, *out) : sf::Result::Ok;
}

sf::Result UserShader::createScratch(sf::Device& device, const Pipelines& pipelines,
                                     Resource& item) const {
    const uint64_t count = item.count > 0 ? item.count : uint64_t{width_} * height_;
    item.bytes = count * item.stride;
    const sf::Caps& caps = device.caps();
    // so that it can be cleared in one go
    const uint64_t most =
        std::min(caps.maxStorageBindingSize,
                 uint64_t{caps.maxWorkgroupsPerDimension} * kClearThreads * kClearBytes);
    if (item.bytes > most) return sf::Result::OutOfMemory;
    sf::BufferDesc desc;
    desc.name = "scratch";
    desc.size = (item.bytes + kClearBytes - 1) / kClearBytes * kClearBytes;
    desc.usage = sf::BufferUsage::Storage;
    const sf::Result result = device.createBuffer(desc, &item.buffer);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[1];
    entries[0].buffer = item.buffer;
    entries[0].size = desc.size;
    sf::BindGroupDesc group;
    group.name = "clear buffer";
    group.layout = pipelines.clearLayout.group(0);
    group.entries = entries;
    return device.createBindGroup(group, &item.clearGroup);
}

sf::Result UserShader::createGroups(sf::Device& device, Pipelines& pipelines) {
    destroyGroups(device, pipelines);
    for (size_t i = 0; i < pipelines.resources.size(); ++i) {
        std::vector<sf::BindGroupEntry> entries;
        for (Resource& item : pipelines.resources[i]) {
            sf::BindGroupEntry entry;
            entry.slot = item.slot;
            if (item.kind == Kind::Scratch) {
                const sf::Result result = createScratch(device, pipelines, item);
                if (result != sf::Result::Ok) return result;
            }
            entry.buffer = item.buffer;
            entry.size = item.bytes;
            entry.texture = item.kind == Kind::Output ? outputView_ : item.view;
            entry.sampler = item.sampler;
            if (item.kind == Kind::Frame || item.kind == Kind::Params) {
                entry.buffer = device.transientBuffer();
                entry.size = item.kind == Kind::Params ? pipelines.paramsBytes : sizeof(FrameData);
            }
            entries.push_back(entry);
        }
        sf::BindGroupDesc desc;
        desc.name = "your shader";
        desc.layout = pipelines.layout.group(i);
        desc.entries = {entries.data(), entries.size()};
        const sf::Result result = device.createBindGroup(desc, &pipelines.groups.emplace_back());
        if (result != sf::Result::Ok) return result;
    }
    if (!pipelines.showsOutput) return sf::Result::Ok;
    sf::BindGroupEntry entries[1];
    entries[0].texture = outputView_;
    sf::BindGroupDesc desc;
    desc.name = "show output";
    desc.layout = pipelines.showLayout.group(0);
    desc.entries = entries;
    return device.createBindGroup(desc, &pipelines.showGroup);
}

sf::Result UserShader::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroyGroups(device, pipelines_);
    destroyOutput(device);
    width_ = width;
    height_ = height;
    sf::TextureDesc desc;
    desc.name = "compute output";
    desc.format = sf::Format::RGBA32Float;
    desc.size = {width, height, 1};
    desc.usage =
        sf::TextureUsage::Storage | sf::TextureUsage::Sampled | sf::TextureUsage::RenderTarget;
    sf::Result result = device.createTexture(desc, &output_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = output_;
    result = device.createTextureView(view, &outputView_);
    return result == sf::Result::Ok ? createGroups(device, pipelines_) : result;
}

// the scratch buffers go too, as some depend on the size
void UserShader::destroyGroups(sf::Device& device, Pipelines& pipelines) {
    for (const sf::BindGroupHandle group : pipelines.groups) device.destroy(group);
    pipelines.groups.clear();
    device.destroy(pipelines.showGroup);
    pipelines.showGroup = {};
    for (std::vector<Resource>& group : pipelines.resources) {
        for (Resource& item : group) {
            if (item.kind != Kind::Scratch) continue;
            device.destroy(item.clearGroup);
            device.destroy(item.buffer);
            item.clearGroup = {};
            item.buffer = {};
        }
    }
}

void UserShader::destroy(sf::Device& device, Pipelines& pipelines) {
    destroyGroups(device, pipelines);
    for (const std::vector<Resource>& group : pipelines.resources) {
        for (const Resource& item : group) {
            device.destroy(item.buffer);
            device.destroy(item.view);
            device.destroy(item.texture);
            device.destroy(item.sampler);
        }
    }
    for (const Step& step : pipelines.steps) device.destroy(step.pipeline);
    device.destroy(pipelines.draw);
    device.destroy(pipelines.clear);
    pipelines.layout.shutdown(device);
    pipelines.showLayout.shutdown(device);
    pipelines.clearLayout.shutdown(device);
}

void UserShader::destroyOutput(sf::Device& device) {
    device.destroy(outputView_);
    device.destroy(output_);
    outputView_ = {};
    output_ = {};
}

void UserShader::shutdown(sf::Device& device) {
    destroy(device, pipelines_);
    pipelines_ = {};
    destroyOutput(device);
}

bool UserShader::setGroups(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    const FrameData data = frameData(frame, target);
    const std::vector<uint8_t>& params = target.params[0];
    for (size_t i = 0; i < pipelines_.resources.size(); ++i) {
        std::vector<uint32_t> offsets;
        for (const Resource& item : pipelines_.resources[i]) {
            if (item.kind != Kind::Frame && item.kind != Kind::Params) continue;
            const bool isParams = item.kind == Kind::Params;
            const size_t bytes = isParams ? params.size() : sizeof(data);
            const sf::TransientAlloc memory = cmd.allocTransient(bytes);
            if (!memory.cpu) return false;
            if (bytes > 0) {
                std::memcpy(memory.cpu, isParams ? static_cast<const void*>(params.data()) : &data,
                            bytes);
            }
            offsets.push_back(static_cast<uint32_t>(memory.offset));
        }
        cmd.setBindGroup(static_cast<uint32_t>(i), pipelines_.groups[i],
                         {offsets.data(), offsets.size()});
    }
    return true;
}

void UserShader::scratchBarrier(sf::CommandList& cmd, sf::Access before, sf::Access after) {
    std::vector<sf::BufferBarrier> barriers;
    for (const std::vector<Resource>& group : pipelines_.resources) {
        for (const Resource& item : group) {
            if (item.kind == Kind::Scratch) barriers.push_back({item.buffer, before, after});
        }
    }
    if (!barriers.empty()) cmd.barrier({barriers.data(), barriers.size()}, {});
}

bool UserShader::hasScratch() const {
    for (const std::vector<Resource>& group : pipelines_.resources) {
        for (const Resource& item : group) {
            if (item.kind == Kind::Scratch) return true;
        }
    }
    return false;
}

void UserShader::clearScratch(sf::CommandList& cmd) {
    if (!hasScratch()) return;
    scratchBarrier(cmd, sf::Access::None, sf::Access::ComputeWrite);
    sf::ComputePassDesc pass;
    pass.name = "clear buffers";
    cmd.beginComputePass(pass);
    cmd.setPipeline(pipelines_.clear);
    for (const std::vector<Resource>& group : pipelines_.resources) {
        for (const Resource& item : group) {
            if (item.kind != Kind::Scratch) continue;
            constexpr uint64_t kGroupBytes = uint64_t{kClearThreads} * kClearBytes;
            const auto count = static_cast<uint32_t>((item.bytes + kClearBytes - 1) / kClearBytes);
            cmd.setBindGroup(0, item.clearGroup);
            cmd.setPushConstants(&count, sizeof(count));
            cmd.dispatch(static_cast<uint32_t>((item.bytes + kGroupBytes - 1) / kGroupBytes), 1, 1);
        }
    }
    cmd.endComputePass();
}

void UserShader::clearOutput(sf::CommandList& cmd) {
    sf::TextureBarrier barrier[1];
    barrier[0].texture = output_;
    barrier[0].after = sf::Access::ColorTarget;
    cmd.barrier({}, barrier);
    // or pixels the shader skips would hold anything
    sf::ColorAttachment black[1];
    black[0].view = outputView_;
    sf::RenderPassDesc clear;
    clear.name = "clear output";
    clear.colors = black;
    cmd.beginRenderPass(clear);
    cmd.endRenderPass();
    barrier[0].before = sf::Access::ColorTarget;
    barrier[0].after = sf::Access::ComputeWrite;
    cmd.barrier({}, barrier);
}

void UserShader::recordSteps(sf::CommandList& cmd, const DemoFrame& frame,
                             const DemoTarget& target) {
    sf::TextureBarrier output[1];
    output[0].texture = output_;
    output[0].before = sf::Access::ComputeWrite;
    output[0].after = sf::Access::ComputeWrite;
    for (size_t i = 0; i < pipelines_.steps.size(); ++i) {
        const Step& step = pipelines_.steps[i];
        // each step sees everything the last one wrote
        scratchBarrier(cmd, sf::Access::ComputeWrite, sf::Access::ComputeWrite);
        if (i > 0 && pipelines_.showsOutput) cmd.barrier({}, output);
        sf::ComputePassDesc pass;
        pass.name = step.name.c_str();
        pass.timestamps = target.timer->pass(pass.name);
        cmd.beginComputePass(pass);
        cmd.setPipeline(step.pipeline);
        if (setGroups(cmd, frame, target)) {
            const bool perPixel = step.threads[0] == 0;
            const uint32_t pixels[3] = {target.width, target.height, 1};
            uint32_t groups[3];
            for (int k = 0; k < 3; ++k) {
                const uint32_t threads = perPixel ? pixels[k] : step.threads[k];
                groups[k] = (threads + step.workgroup[k] - 1) / step.workgroup[k];
            }
            cmd.dispatch(groups[0], groups[1], groups[2]);
        }
        cmd.endComputePass();
    }
    if (!pipelines_.showsOutput) return;
    output[0].after = sf::Access::GraphicsRead;
    cmd.barrier({}, output);
}

void UserShader::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    clearScratch(cmd);
    if (pipelines_.showsOutput) clearOutput(cmd);
    recordSteps(cmd, frame, target);
    if (!pipelines_.showsOutput) {
        scratchBarrier(cmd, sf::Access::ComputeWrite, sf::Access::GraphicsWrite);
    }

    sf::TextureBarrier toTarget[1];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    cmd.barrier({}, toTarget);
    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = pipelines_.showsOutput ? "show output" : "your shader";
    pass.colors = colors;
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginRenderPass(pass);
    cmd.setPipeline(pipelines_.draw);
    bool ready = true;
    if (pipelines_.showsOutput) {
        cmd.setBindGroup(0, pipelines_.showGroup);
    } else {
        ready = setGroups(cmd, frame, target);
    }
    if (ready) {
        sf::DrawArgs args;
        args.vertexCount = 3;
        cmd.draw(args);
    }
    cmd.endRenderPass();
}
