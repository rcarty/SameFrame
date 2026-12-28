#include <algorithm>
#include <utility>

#include "opengl/opengl_internal.h"

namespace sameframe {

namespace {

GLint toOpengl(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:
            return GL_REPEAT;
        case AddressMode::MirrorRepeat:
            return GL_MIRRORED_REPEAT;
        case AddressMode::ClampToEdge:
            return GL_CLAMP_TO_EDGE;
    }
    return GL_REPEAT;
}

GLenum toOpengl(Topology topology) {
    switch (topology) {
        case Topology::TriangleList:
            return GL_TRIANGLES;
        case Topology::TriangleStrip:
            return GL_TRIANGLE_STRIP;
        case Topology::LineList:
            return GL_LINES;
        case Topology::PointList:
            return GL_POINTS;
    }
    return GL_TRIANGLES;
}

GLint minFilter(Filter filter, Filter mips) {
    if (mips == Filter::Linear) {
        return filter == Filter::Linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
    }
    return filter == Filter::Linear ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST;
}

GLenum glStage(ShaderStage stage) {
    if (stage == ShaderStage::Vertex) return GL_VERTEX_SHADER;
    return stage == ShaderStage::Fragment ? GL_FRAGMENT_SHADER : GL_COMPUTE_SHADER;
}

// uniform blocks are always whole vectors
uint64_t roundUp(uint64_t size) { return (size + 15) / 16 * 16; }

void label(GLenum kind, GLuint object, const char* name) {
    if (name && *name) glObjectLabel(kind, object, -1, name);
}

template <typename Get, typename GetLog>
std::string infoLog(GLuint object, Get get, GetLog getLog) {
    GLint size = 0;
    get(object, GL_INFO_LOG_LENGTH, &size);
    std::string text(static_cast<size_t>(std::max(size, 1)), ' ');
    getLog(object, size, nullptr, text.data());
    return text;
}

bool setAttributes(GLuint vertexArray, const RenderPipelineDesc& desc) {
    for (const VertexAttribute& item : desc.vertexAttributes) {
        const OpenglFormat format = toOpengl(item.format);
        if (item.bufferSlot >= desc.vertexBuffers.count || format.type == 0) return false;
        GLint count = 4;
        if (format.layout == GL_RED || format.layout == GL_RED_INTEGER) count = 1;
        if (format.layout == GL_RG || format.layout == GL_RG_INTEGER) count = 2;
        if (format.layout == GL_RGB) count = 3;
        if (format.layout == GL_BGRA) count = GL_BGRA;
        glEnableVertexArrayAttrib(vertexArray, item.location);
        glVertexArrayAttribBinding(vertexArray, item.location, item.bufferSlot);
        if (isInteger(item.format)) {
            glVertexArrayAttribIFormat(vertexArray, item.location, count, format.type, item.offset);
        } else {
            glVertexArrayAttribFormat(vertexArray, item.location, count, format.type, GL_TRUE,
                                      item.offset);
        }
    }
    for (size_t i = 0; i < desc.vertexBuffers.count; ++i) {
        glVertexArrayBindingDivisor(vertexArray, static_cast<GLuint>(i),
                                    desc.vertexBuffers[i].perInstance ? 1 : 0);
    }
    return true;
}

}

Result OpenglDevice::createMappedBuffer(const BufferDesc& desc, GLbitfield access,
                                        BufferHandle* out) {
    OpenglBuffer buffer;
    buffer.size = desc.size;
    bool ok = false;
    onThread([&] {
        const auto size = static_cast<GLsizeiptr>(roundUp(desc.size));
        const GLbitfield flags =
            access == 0 ? 0 : access | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glCreateBuffers(1, &buffer.buffer);
        label(GL_BUFFER, buffer.buffer, desc.name);
        glNamedBufferStorage(buffer.buffer, size, nullptr, flags);
        if (access != 0) {
            buffer.mapped =
                static_cast<char*>(glMapNamedBufferRange(buffer.buffer, 0, size, flags));
        }
        ok = succeeded("creating a buffer") && (access == 0 || buffer.mapped);
        if (!ok) glDeleteBuffers(1, &buffer.buffer);
    });
    if (!ok) return Result::OutOfMemory;
    *out = buffers.add(buffer);
    if (*out) return Result::Ok;
    onThread([&] { glDeleteBuffers(1, &buffer.buffer); });
    return Result::OutOfMemory;
}

Result OpenglDevice::createBuffer(const BufferDesc& desc, BufferHandle* out) {
    *out = {};
    if (desc.size == 0 || desc.usage == BufferUsage::None) {
        log(LogLevel::Error, "buffer \"%s\" needs a size and a usage", desc.name);
        return Result::InvalidArgument;
    }
    if (desc.size > caps_.maxBufferSize) {
        log(LogLevel::Error, "buffer \"%s\" is bigger than maxBufferSize", desc.name);
        return Result::OutOfMemory;
    }
    return createMappedBuffer(desc, desc.memory == Memory::Readback ? GL_MAP_READ_BIT : 0, out);
}

Result OpenglDevice::createTexture(const TextureDesc& desc, TextureHandle* out) {
    *out = {};
    const bool multisampled = desc.sampleCount == 4 && desc.kind == TextureKind::Tex2D;
    const OpenglFormat format = toOpengl(desc.format);
    if (format.internal == 0 || desc.usage == TextureUsage::None ||
        (desc.sampleCount != 1 && !multisampled)) {
        log(LogLevel::Error, "texture \"%s\" needs a format, a usage and 1 or 4 samples",
            desc.name);
        return Result::InvalidArgument;
    }
    OpenglTexture texture;
    texture.target = multisampled ? GL_TEXTURE_2D_MULTISAMPLE : sameframe::toOpengl(desc.kind);
    texture.format = desc.format;
    texture.size = desc.size;
    texture.mipCount = desc.mipCount;
    bool ok = false;
    onThread([&] {
        const auto width = static_cast<GLsizei>(desc.size.width);
        const auto height = static_cast<GLsizei>(desc.size.height);
        const auto depth = static_cast<GLsizei>(desc.size.depthOrLayers);
        const auto mips = static_cast<GLsizei>(desc.mipCount);
        glCreateTextures(texture.target, 1, &texture.texture);
        label(GL_TEXTURE, texture.texture, desc.name);
        if (multisampled) {
            glTextureStorage2DMultisample(texture.texture, 4, format.internal, width, height,
                                          GL_TRUE);
        } else if (desc.kind == TextureKind::Tex2D || desc.kind == TextureKind::TexCube) {
            glTextureStorage2D(texture.texture, mips, format.internal, width, height);
        } else {
            glTextureStorage3D(texture.texture, mips, format.internal, width, height, depth);
        }
        ok = succeeded("creating a texture");
        if (!ok) glDeleteTextures(1, &texture.texture);
    });
    if (!ok) return Result::OutOfMemory;
    *out = textures.add(texture);
    if (*out) return Result::Ok;
    onThread([&] { glDeleteTextures(1, &texture.texture); });
    return Result::OutOfMemory;
}

Result OpenglDevice::createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) {
    *out = {};
    const OpenglTexture* found = textures.get(desc.texture);
    if (!found) {
        log(LogLevel::Error, "createTextureView() got a texture that doesn't exist");
        return Result::InvalidArgument;
    }
    const OpenglTexture texture = *found;
    const bool multisampled = texture.target == GL_TEXTURE_2D_MULTISAMPLE;
    const uint32_t layers =
        texture.target == GL_TEXTURE_3D ? 1 : std::max(texture.size.depthOrLayers, 1u);
    GLuint layerCount = desc.layerCount == kRemaining ? layers - desc.baseLayer : desc.layerCount;
    if (desc.kind == TextureKind::Tex2D) layerCount = 1;
    const GLuint mipCount =
        desc.mipCount == kRemaining ? texture.mipCount - desc.baseMip : desc.mipCount;
    OpenglTextureView view;
    view.format = desc.format == Format::Unknown ? texture.format : desc.format;
    view.width = std::max(texture.size.width >> desc.baseMip, 1u);
    view.height = std::max(texture.size.height >> desc.baseMip, 1u);
    bool ok = false;
    onThread([&] {
        glGenTextures(1, &view.texture);
        glTextureView(view.texture, multisampled ? texture.target : sameframe::toOpengl(desc.kind),
                      texture.texture, toOpengl(view.format).internal, desc.baseMip, mipCount,
                      desc.baseLayer, layerCount);
        ok = succeeded("creating a texture view");
        if (!ok) glDeleteTextures(1, &view.texture);
    });
    if (!ok) return Result::InvalidArgument;
    *out = views.add(view);
    if (*out) return Result::Ok;
    onThread([&] { glDeleteTextures(1, &view.texture); });
    return Result::OutOfMemory;
}

Result OpenglDevice::createSampler(const SamplerDesc& desc, SamplerHandle* out) {
    *out = {};
    OpenglSampler sampler;
    bool ok = false;
    onThread([&] {
        glCreateSamplers(1, &sampler.sampler);
        const auto set = [&](GLenum name, GLint value) {
            glSamplerParameteri(sampler.sampler, name, value);
        };
        set(GL_TEXTURE_WRAP_S, toOpengl(desc.addressU));
        set(GL_TEXTURE_WRAP_T, toOpengl(desc.addressV));
        set(GL_TEXTURE_WRAP_R, toOpengl(desc.addressW));
        set(GL_TEXTURE_MIN_FILTER, minFilter(desc.minFilter, desc.mipFilter));
        set(GL_TEXTURE_MAG_FILTER, desc.magFilter == Filter::Linear ? GL_LINEAR : GL_NEAREST);
        glSamplerParameterf(sampler.sampler, GL_TEXTURE_MAX_ANISOTROPY,
                            static_cast<float>(std::clamp(desc.maxAnisotropy, 1u, 16u)));
        if (desc.comparison) {
            set(GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            set(GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(sameframe::toOpengl(desc.compare)));
        }
        ok = succeeded("creating a sampler");
        if (!ok) glDeleteSamplers(1, &sampler.sampler);
    });
    if (!ok) return Result::OutOfMemory;
    *out = samplers.add(sampler);
    if (*out) return Result::Ok;
    onThread([&] { glDeleteSamplers(1, &sampler.sampler); });
    return Result::OutOfMemory;
}

Result OpenglDevice::createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                           BindGroupLayoutHandle* out) {
    *out = {};
    OpenglBindGroupLayout layout;
    layout.entries.assign(desc.entries.begin(), desc.entries.end());
    uint32_t dynamicCount = 0;
    for (const BindGroupLayoutEntry& entry : desc.entries) {
        if (entry.type == BindingType::UniformBufferDynamic) ++dynamicCount;
        if (entry.type != BindingType::AccelStruct) continue;
        log(LogLevel::Error, "bind group layout \"%s\" needs Feature::RayQuery", desc.name);
        return Result::Unsupported;
    }
    if (dynamicCount > kMaxDynamicOffsets) {
        log(LogLevel::Error, "bind group layout \"%s\" has too many dynamic buffers", desc.name);
        return Result::InvalidArgument;
    }
    *out = layouts.add(layout);
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result OpenglDevice::createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) {
    *out = {};
    const OpenglBindGroupLayout* layout = layouts.get(desc.layout);
    if (!layout || layout->entries.size() != desc.entries.count) {
        log(LogLevel::Error, "bind group \"%s\" doesn't match its layout", desc.name);
        return Result::InvalidArgument;
    }
    auto group = std::make_shared<OpenglBindGroup>();
    for (const BindGroupLayoutEntry& wanted : layout->entries) {
        const BindGroupEntry* entry =
            std::find_if(desc.entries.begin(), desc.entries.end(),
                         [&](const BindGroupEntry& item) { return item.slot == wanted.slot; });
        OpenglBinding binding;
        binding.type = wanted.type;
        bool valid = entry != desc.entries.end();
        if (valid && (wanted.type == BindingType::Sampler ||
                      wanted.type == BindingType::ComparisonSampler)) {
            const OpenglSampler* sampler = samplers.get(entry->sampler);
            valid = sampler != nullptr;
            if (valid) binding.object = sampler->sampler;
        } else if (valid && (wanted.type == BindingType::SampledTexture ||
                             wanted.type == BindingType::StorageTextureWrite ||
                             wanted.type == BindingType::StorageTextureReadWrite)) {
            const OpenglTextureView* view = views.get(entry->texture);
            valid = view != nullptr;
            if (valid) binding.object = view->texture;
            if (valid) binding.format = toOpengl(view->format).internal;
        } else if (valid) {
            const OpenglBuffer* buffer = buffers.get(entry->buffer);
            const bool dynamic = wanted.type == BindingType::UniformBufferDynamic;
            if (dynamic) binding.dynamicIndex = group->dynamicCount++;
            // a dynamic offset moves the range, so it can't reach the end of the buffer
            valid =
                buffer && entry->offset < buffer->size && !(dynamic && entry->size == kRemaining);
            if (valid) {
                binding.object = buffer->buffer;
                binding.offset = entry->offset;
                binding.size =
                    entry->size == kRemaining ? buffer->size - entry->offset : entry->size;
                if (dynamic || wanted.type == BindingType::UniformBuffer) {
                    binding.size = roundUp(binding.size);
                }
            }
        }
        if (!valid) {
            log(LogLevel::Error, "bind group \"%s\" has a bad entry for slot %u", desc.name,
                wanted.slot);
            return Result::InvalidArgument;
        }
        group->bindings.push_back(binding);
    }
    *out = groups.add(group);
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result OpenglDevice::findSlots(const PipelineLayout& layout, std::vector<OpenglSlot>* slots) {
    const auto position = [&](uint32_t set, uint32_t* binding) {
        const OpenglBindGroupLayout* found =
            set < layout.groups.count ? layouts.get(layout.groups[set]) : nullptr;
        if (!found) return false;
        const auto entry = std::find_if(found->entries.begin(), found->entries.end(),
                                        [&](const auto& item) { return item.slot == *binding; });
        *binding = static_cast<uint32_t>(entry - found->entries.begin());
        return entry != found->entries.end();
    };
    for (OpenglSlot& slot : *slots) {
        if (slot.kind == OpenglSlotKind::PushConstants) continue;
        if (position(slot.set, &slot.binding) &&
            (slot.samplerSet == OpenglSlot::kNone ||
             position(slot.samplerSet, &slot.samplerBinding))) {
            continue;
        }
        log(LogLevel::Error, "a shader uses set %u binding %u, which isn't in its layout", slot.set,
            slot.binding);
        return Result::InvalidArgument;
    }
    return Result::Ok;
}

Result OpenglDevice::createProgram(const char* name, Span<const Stage> stages,
                                   const PipelineLayout& layout, OpenglPipeline* out) {
    if (layout.bindless) {
        log(LogLevel::Error, "a bindless pipeline needs Feature::Bindless");
        return Result::Unsupported;
    }
    if (layout.groups.count > kMaxBindGroups || layout.pushConstantBytes > kMaxPushConstantBytes) {
        log(LogLevel::Error, "pipeline \"%s\" has too many bind groups or push constants", name);
        return Result::InvalidArgument;
    }
    std::vector<std::string> sources(stages.count);
    for (size_t i = 0; i < stages.count; ++i) {
        std::string error;
        if (translateShader(*stages[i].shader, stages[i].stage, glslOptions_, &out->slots,
                            &sources[i], &error)) {
            continue;
        }
        log(LogLevel::Error, "can't turn shader \"%s\" into GLSL: %s", stages[i].shader->entryPoint,
            error.c_str());
        return Result::InvalidArgument;
    }
    const Result result = findSlots(layout, &out->slots);
    if (result != Result::Ok) return result;

    bool ok = true;
    onThread([&] {
        out->program = glCreateProgram();
        label(GL_PROGRAM, out->program, name);
        for (size_t i = 0; i < stages.count; ++i) {
            const GLuint shader = glCreateShader(glStage(stages[i].stage));
            const char* source = sources[i].c_str();
            glShaderSource(shader, 1, &source, nullptr);
            glCompileShader(shader);
            GLint compiled = 0;
            glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
            if (compiled == 0) {
                log(LogLevel::Error, "shader \"%s\": %s", stages[i].shader->entryPoint,
                    infoLog(shader, glGetShaderiv, glGetShaderInfoLog).c_str());
                ok = false;
            }
            glAttachShader(out->program, shader);
            // goes once the program does
            glDeleteShader(shader);
        }
        GLint linked = 0;
        if (ok) glLinkProgram(out->program);
        if (ok) glGetProgramiv(out->program, GL_LINK_STATUS, &linked);
        if (ok && linked == 0) {
            log(LogLevel::Error, "pipeline \"%s\": %s", name,
                infoLog(out->program, glGetProgramiv, glGetProgramInfoLog).c_str());
            ok = false;
        }
        if (!ok) glDeleteProgram(out->program);
    });
    return ok ? Result::Ok : Result::InvalidArgument;
}

Result OpenglDevice::addPipeline(OpenglPipeline pipeline, PipelineHandle* out) {
    const auto shared = std::make_shared<const OpenglPipeline>(std::move(pipeline));
    *out = pipelines.add(shared);
    if (*out) return Result::Ok;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].pipelines.push_back(shared);
    return Result::OutOfMemory;
}

Result OpenglDevice::createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    OpenglPipeline pipeline;
    const Stage stages[] = {{&desc.shader, ShaderStage::Compute}};
    const Result result = createProgram(desc.name, stages, desc.layout, &pipeline);
    return result == Result::Ok ? addPipeline(std::move(pipeline), out) : result;
}

Result OpenglDevice::createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    if (desc.mesh.code.count > 0) {
        log(LogLevel::Error, "pipeline \"%s\" needs Feature::MeshShader", desc.name);
        return Result::Unsupported;
    }
    if (desc.colorTargets.count > kMaxColorTargets ||
        desc.vertexBuffers.count > kMaxVertexBuffers) {
        log(LogLevel::Error, "pipeline \"%s\" has too many colour targets or vertex buffers",
            desc.name);
        return Result::InvalidArgument;
    }
    OpenglPipeline pipeline;
    pipeline.topology = toOpengl(desc.topology);
    pipeline.cull = desc.cull;
    pipeline.frontCounterClockwise = desc.frontCounterClockwise;
    pipeline.depthTest = desc.depthFormat != Format::Unknown;
    pipeline.depthWrite = pipeline.depthTest && desc.depthWrite;
    pipeline.depthCompare = sameframe::toOpengl(desc.depthCompare);
    for (const ColorTargetState& target : desc.colorTargets) {
        pipeline.blends[pipeline.colorCount++] = target.blend;
    }
    for (const VertexBufferLayout& layout : desc.vertexBuffers) {
        pipeline.strides[pipeline.vertexBufferCount++] = static_cast<GLsizei>(layout.stride);
    }
    const Stage stages[] = {{&desc.vertex, ShaderStage::Vertex},
                            {&desc.fragment, ShaderStage::Fragment}};
    const size_t stageCount = desc.fragment.code.count > 0 ? 2 : 1;
    const Result result = createProgram(desc.name, {stages, stageCount}, desc.layout, &pipeline);
    if (result != Result::Ok) return result;
    bool ok = false;
    onThread([&] {
        glCreateVertexArrays(1, &pipeline.vertexArray);
        ok = setAttributes(pipeline.vertexArray, desc) && succeeded("creating a vertex array");
        if (ok) return;
        glDeleteVertexArrays(1, &pipeline.vertexArray);
        glDeleteProgram(pipeline.program);
    });
    if (ok) return addPipeline(std::move(pipeline), out);
    log(LogLevel::Error, "pipeline \"%s\" has a bad vertex attribute", desc.name);
    return Result::InvalidArgument;
}

Result OpenglDevice::createTimestampHeap(uint32_t count, TimestampHeapHandle* out) {
    *out = {};
    OpenglTimestampHeap heap;
    heap.queries.resize(count);
    onThread(
        [&] { glCreateQueries(GL_TIMESTAMP, static_cast<GLsizei>(count), heap.queries.data()); });
    *out = timestampHeaps.add(heap);
    if (*out) return Result::Ok;
    onThread([&] { glDeleteQueries(static_cast<GLsizei>(count), heap.queries.data()); });
    return Result::OutOfMemory;
}

Result OpenglDevice::pipelineStatus(PipelineHandle pipeline) {
    return pipelines.get(pipeline) ? Result::Ok : Result::InvalidArgument;
}

void OpenglDevice::destroy(BufferHandle handle) {
    OpenglBuffer item;
    if (!buffers.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].buffers.push_back(item.buffer);
}

void OpenglDevice::destroy(TextureHandle handle) {
    OpenglTexture item;
    if (!textures.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].textures.push_back(item.texture);
}

void OpenglDevice::destroy(TextureViewHandle handle) {
    OpenglTextureView item;
    if (!views.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].textures.push_back(item.texture);
}

void OpenglDevice::destroy(SamplerHandle handle) {
    OpenglSampler item;
    if (!samplers.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].samplers.push_back(item.sampler);
}

void OpenglDevice::destroy(BindGroupLayoutHandle handle) {
    OpenglBindGroupLayout item;
    layouts.remove(handle, &item);
}

void OpenglDevice::destroy(BindGroupHandle handle) {
    std::shared_ptr<const OpenglBindGroup> item;
    if (!groups.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].groups.push_back(std::move(item));
}

void OpenglDevice::destroy(PipelineHandle handle) {
    std::shared_ptr<const OpenglPipeline> item;
    if (!pipelines.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    garbage_[frameSlot_].pipelines.push_back(std::move(item));
}

void OpenglDevice::destroy(TimestampHeapHandle handle) {
    OpenglTimestampHeap item;
    if (!timestampHeaps.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    std::vector<GLuint>& queries = garbage_[frameSlot_].queries;
    queries.insert(queries.end(), item.queries.begin(), item.queries.end());
}

Result OpenglDevice::createAccelStruct(const AccelStructDesc& /*desc*/, AccelStructHandle* out) {
    *out = {};
    log(LogLevel::Error, "OpenGL has no ray tracing");
    return Result::Unsupported;
}

BindlessIndex OpenglDevice::bindlessIndex(TextureViewHandle /*view*/, bool /*writable*/) {
    log(LogLevel::Error, "the OpenGL backend has no bindless");
    return {};
}

BindlessIndex OpenglDevice::bindlessIndex(SamplerHandle /*sampler*/) {
    log(LogLevel::Error, "the OpenGL backend has no bindless");
    return {};
}

BindlessIndex OpenglDevice::bindlessIndex(BufferHandle /*buffer*/, uint32_t /*structStride*/,
                                          bool /*writable*/) {
    log(LogLevel::Error, "the OpenGL backend has no bindless");
    return {};
}

}
