#include <algorithm>
#include <iterator>

#include "webgpu/webgpu_internal.h"

namespace sameframe {

namespace {

constexpr WGPUErrorFilter kErrorFilters[] = {
    WGPUErrorFilter_Validation,
    WGPUErrorFilter_OutOfMemory,
    WGPUErrorFilter_Internal,
};

WGPUBufferUsage bufferUsage(BufferUsage usage) {
    WGPUBufferUsage flags = WGPUBufferUsage_None;
    if (hasAny(usage, BufferUsage::CopySrc)) flags |= WGPUBufferUsage_CopySrc;
    if (hasAny(usage, BufferUsage::CopyDst)) flags |= WGPUBufferUsage_CopyDst;
    if (hasAny(usage, BufferUsage::Vertex)) flags |= WGPUBufferUsage_Vertex;
    if (hasAny(usage, BufferUsage::Index)) flags |= WGPUBufferUsage_Index;
    if (hasAny(usage, BufferUsage::Uniform)) flags |= WGPUBufferUsage_Uniform;
    if (hasAny(usage, BufferUsage::Storage)) flags |= WGPUBufferUsage_Storage;
    if (hasAny(usage, BufferUsage::Indirect)) flags |= WGPUBufferUsage_Indirect;
    return flags;
}

WGPUTextureUsage textureUsage(TextureUsage usage) {
    WGPUTextureUsage flags = WGPUTextureUsage_None;
    if (hasAny(usage, TextureUsage::CopySrc)) flags |= WGPUTextureUsage_CopySrc;
    if (hasAny(usage, TextureUsage::CopyDst)) flags |= WGPUTextureUsage_CopyDst;
    if (hasAny(usage, TextureUsage::Sampled)) flags |= WGPUTextureUsage_TextureBinding;
    if (hasAny(usage, TextureUsage::Storage)) flags |= WGPUTextureUsage_StorageBinding;
    if (hasAny(usage, TextureUsage::RenderTarget)) flags |= WGPUTextureUsage_RenderAttachment;
    return flags;
}

WGPUAddressMode toWebgpu(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:
            return WGPUAddressMode_Repeat;
        case AddressMode::MirrorRepeat:
            return WGPUAddressMode_MirrorRepeat;
        case AddressMode::ClampToEdge:
            return WGPUAddressMode_ClampToEdge;
    }
    return WGPUAddressMode_Repeat;
}

WGPUFilterMode toWebgpu(Filter filter) {
    return filter == Filter::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
}

WGPUTextureSampleType toWebgpu(SampleType type) {
    switch (type) {
        case SampleType::Float:
            return WGPUTextureSampleType_Float;
        case SampleType::UnfilterableFloat:
            return WGPUTextureSampleType_UnfilterableFloat;
        case SampleType::Uint:
            return WGPUTextureSampleType_Uint;
        case SampleType::Depth:
            return WGPUTextureSampleType_Depth;
    }
    return WGPUTextureSampleType_Float;
}

WGPUPrimitiveTopology toWebgpu(Topology topology) {
    switch (topology) {
        case Topology::TriangleList:
            return WGPUPrimitiveTopology_TriangleList;
        case Topology::TriangleStrip:
            return WGPUPrimitiveTopology_TriangleStrip;
        case Topology::LineList:
            return WGPUPrimitiveTopology_LineList;
        case Topology::PointList:
            return WGPUPrimitiveTopology_PointList;
    }
    return WGPUPrimitiveTopology_TriangleList;
}

WGPUCullMode toWebgpu(CullMode mode) {
    switch (mode) {
        case CullMode::None:
            return WGPUCullMode_None;
        case CullMode::Front:
            return WGPUCullMode_Front;
        case CullMode::Back:
            return WGPUCullMode_Back;
    }
    return WGPUCullMode_None;
}

WGPUBlendState blendState(BlendMode mode) {
    WGPUBlendState state = WGPU_BLEND_STATE_INIT;
    state.color.operation = WGPUBlendOperation_Add;
    state.alpha.operation = WGPUBlendOperation_Add;
    state.color.srcFactor =
        mode == BlendMode::Alpha ? WGPUBlendFactor_SrcAlpha : WGPUBlendFactor_One;
    state.alpha.srcFactor = WGPUBlendFactor_One;
    const WGPUBlendFactor dst =
        mode == BlendMode::Additive ? WGPUBlendFactor_One : WGPUBlendFactor_OneMinusSrcAlpha;
    state.color.dstFactor = dst;
    state.alpha.dstFactor = dst;
    return state;
}

WGPUBindGroupLayoutEntry layoutEntry(const BindGroupLayoutEntry& entry) {
    WGPUBindGroupLayoutEntry native = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    native.binding = entry.slot;
    native.visibility = toWebgpu(entry.stages);
    switch (entry.type) {
        case BindingType::UniformBufferDynamic:
            native.buffer.hasDynamicOffset = WGPU_TRUE;
            [[fallthrough]];
        case BindingType::UniformBuffer:
            native.buffer.type = WGPUBufferBindingType_Uniform;
            break;
        case BindingType::StorageBufferRead:
            native.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
            break;
        case BindingType::StorageBufferReadWrite:
            native.buffer.type = WGPUBufferBindingType_Storage;
            break;
        case BindingType::SampledTexture:
            native.texture.sampleType = toWebgpu(entry.sampleType);
            native.texture.viewDimension = toWebgpu(entry.textureKind);
            break;
        case BindingType::StorageTextureWrite:
        case BindingType::StorageTextureReadWrite:
            native.storageTexture.access = entry.type == BindingType::StorageTextureWrite
                                               ? WGPUStorageTextureAccess_WriteOnly
                                               : WGPUStorageTextureAccess_ReadWrite;
            native.storageTexture.format = toWebgpu(entry.storageFormat);
            native.storageTexture.viewDimension = toWebgpu(entry.textureKind);
            break;
        case BindingType::Sampler:
            native.sampler.type = WGPUSamplerBindingType_Filtering;
            break;
        case BindingType::ComparisonSampler:
            native.sampler.type = WGPUSamplerBindingType_Comparison;
            break;
        case BindingType::AccelStruct:
            break;
    }
    return native;
}

}

struct WebgpuDevice::PendingPipeline {
    WebgpuDevice* self = nullptr;
    PipelineHandle handle;
};

WGPUBuffer WebgpuDevice::createNativeBuffer(const char* name, uint64_t size,
                                            WGPUBufferUsage usage) {
    WGPUBufferDescriptor info = WGPU_BUFFER_DESCRIPTOR_INIT;
    info.label = toWebgpu(name);
    // copies and storage bindings work in whole words
    info.size = (size + 3) / 4 * 4;
    info.usage = usage;
    return wgpuDeviceCreateBuffer(device, &info);
}

Result WebgpuDevice::createBuffer(const BufferDesc& desc, BufferHandle* out) {
    *out = {};
    WGPUBufferUsage usage = bufferUsage(desc.usage);
    if (desc.size == 0 || usage == WGPUBufferUsage_None) {
        log(LogLevel::Error, "buffer \"%s\" needs a size and a usage", desc.name);
        return Result::InvalidArgument;
    }
    if (desc.size > caps_.maxBufferSize) {
        log(LogLevel::Error, "buffer \"%s\" is bigger than maxBufferSize", desc.name);
        return Result::OutOfMemory;
    }
    if (desc.memory == Memory::Readback) usage |= WGPUBufferUsage_CopySrc;
    WebgpuBuffer buffer;
    buffer.buffer = createNativeBuffer(desc.name, desc.size, usage);
    if (!buffer.buffer) return Result::OutOfMemory;
    buffer.size = desc.size;
    buffer.memory = desc.memory;
    *out = buffers.add(buffer);
    if (*out) return Result::Ok;
    wgpuBufferRelease(buffer.buffer);
    return Result::OutOfMemory;
}

Result WebgpuDevice::createTexture(const TextureDesc& desc, TextureHandle* out) {
    *out = {};
    WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
    info.label = toWebgpu(desc.name);
    info.usage = textureUsage(desc.usage);
    info.dimension =
        desc.kind == TextureKind::Tex3D ? WGPUTextureDimension_3D : WGPUTextureDimension_2D;
    info.size = {desc.size.width, desc.size.height, desc.size.depthOrLayers};
    info.format = sameframe::toWebgpu(desc.format);
    info.mipLevelCount = desc.mipCount;
    info.sampleCount = desc.sampleCount;
    const bool badSamples = desc.sampleCount != 1 && desc.sampleCount != 4;
    if (info.format == WGPUTextureFormat_Undefined || info.usage == WGPUTextureUsage_None ||
        badSamples) {
        log(LogLevel::Error, "texture \"%s\" needs a format, a usage and 1 or 4 samples",
            desc.name);
        return Result::InvalidArgument;
    }
    WebgpuTexture texture;
    texture.texture = wgpuDeviceCreateTexture(device, &info);
    if (!texture.texture) return Result::OutOfMemory;
    texture.format = desc.format;
    *out = textures.add(texture);
    if (*out) return Result::Ok;
    wgpuTextureRelease(texture.texture);
    return Result::OutOfMemory;
}

Result WebgpuDevice::createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) {
    *out = {};
    const WebgpuTexture* texture = textures.get(desc.texture);
    if (!texture) {
        log(LogLevel::Error, "createTextureView() got a texture that doesn't exist");
        return Result::InvalidArgument;
    }
    WGPUTextureViewDescriptor info = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    info.format =
        sameframe::toWebgpu(desc.format == Format::Unknown ? texture->format : desc.format);
    info.dimension = sameframe::toWebgpu(desc.kind);
    info.baseMipLevel = desc.baseMip;
    info.baseArrayLayer = desc.baseLayer;
    if (desc.mipCount != kRemaining) info.mipLevelCount = desc.mipCount;
    if (desc.layerCount != kRemaining) info.arrayLayerCount = desc.layerCount;
    if (desc.kind == TextureKind::Tex2D) info.arrayLayerCount = 1;
    WebgpuTextureView view;
    view.view = wgpuTextureCreateView(texture->texture, &info);
    if (!view.view) return Result::InvalidArgument;
    *out = views.add(view);
    if (*out) return Result::Ok;
    wgpuTextureViewRelease(view.view);
    return Result::OutOfMemory;
}

Result WebgpuDevice::createSampler(const SamplerDesc& desc, SamplerHandle* out) {
    *out = {};
    WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
    info.addressModeU = toWebgpu(desc.addressU);
    info.addressModeV = toWebgpu(desc.addressV);
    info.addressModeW = toWebgpu(desc.addressW);
    info.minFilter = toWebgpu(desc.minFilter);
    info.magFilter = toWebgpu(desc.magFilter);
    info.mipmapFilter = desc.mipFilter == Filter::Linear ? WGPUMipmapFilterMode_Linear
                                                         : WGPUMipmapFilterMode_Nearest;
    if (desc.comparison) info.compare = sameframe::toWebgpu(desc.compare);
    // WebGPU only allows anisotropy when every filter is linear
    const bool allLinear = desc.minFilter == Filter::Linear && desc.magFilter == Filter::Linear &&
                           desc.mipFilter == Filter::Linear;
    if (allLinear)
        info.maxAnisotropy = static_cast<uint16_t>(std::clamp(desc.maxAnisotropy, 1u, 16u));
    WebgpuSampler sampler;
    sampler.sampler = wgpuDeviceCreateSampler(device, &info);
    if (!sampler.sampler) return Result::OutOfMemory;
    *out = samplers.add(sampler);
    if (*out) return Result::Ok;
    wgpuSamplerRelease(sampler.sampler);
    return Result::OutOfMemory;
}

Result WebgpuDevice::createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                           BindGroupLayoutHandle* out) {
    *out = {};
    std::vector<WGPUBindGroupLayoutEntry> entries;
    WebgpuBindGroupLayout layout;
    for (const BindGroupLayoutEntry& entry : desc.entries) {
        if (entry.type == BindingType::AccelStruct) {
            log(LogLevel::Error, "bind group layout \"%s\" needs Feature::RayQuery", desc.name);
            return Result::Unsupported;
        }
        entries.push_back(layoutEntry(entry));
        layout.entries.push_back(entry);
    }
    WGPUBindGroupLayoutDescriptor info = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    info.label = toWebgpu(desc.name);
    info.entryCount = entries.size();
    info.entries = entries.data();
    layout.layout = wgpuDeviceCreateBindGroupLayout(device, &info);
    if (!layout.layout) return Result::OutOfMemory;
    *out = layouts.add(layout);
    if (*out) return Result::Ok;
    wgpuBindGroupLayoutRelease(layout.layout);
    return Result::OutOfMemory;
}

Result WebgpuDevice::createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) {
    *out = {};
    const WebgpuBindGroupLayout* layout = layouts.get(desc.layout);
    if (!layout || layout->entries.size() != desc.entries.count) {
        log(LogLevel::Error, "bind group \"%s\" doesn't match its layout", desc.name);
        return Result::InvalidArgument;
    }
    std::vector<WGPUBindGroupEntry> entries;
    WebgpuBindGroup group;
    for (const BindGroupEntry& entry : desc.entries) {
        const auto found = std::find_if(layout->entries.begin(), layout->entries.end(),
                                        [&](const auto& item) { return item.slot == entry.slot; });
        const WebgpuBuffer* buffer = buffers.get(entry.buffer);
        const WebgpuTextureView* view = views.get(entry.texture);
        const WebgpuSampler* sampler = samplers.get(entry.sampler);
        WGPUBindGroupEntry native = WGPU_BIND_GROUP_ENTRY_INIT;
        native.binding = entry.slot;
        bool valid = found != layout->entries.end();
        if (valid) {
            switch (found->type) {
                case BindingType::UniformBufferDynamic:
                    ++group.dynamicCount;
                    // a dynamic offset moves the range, so it can't reach the end of the buffer
                    valid = entry.size != kRemaining;
                    [[fallthrough]];
                case BindingType::UniformBuffer:
                case BindingType::StorageBufferRead:
                case BindingType::StorageBufferReadWrite:
                    valid = valid && buffer;
                    if (!valid) break;
                    native.buffer = buffer->buffer;
                    native.offset = entry.offset;
                    if (entry.size != kRemaining) native.size = entry.size;
                    break;
                case BindingType::SampledTexture:
                case BindingType::StorageTextureWrite:
                case BindingType::StorageTextureReadWrite:
                    valid = view != nullptr;
                    if (valid) native.textureView = view->view;
                    break;
                case BindingType::Sampler:
                case BindingType::ComparisonSampler:
                    valid = sampler != nullptr;
                    if (valid) native.sampler = sampler->sampler;
                    break;
                case BindingType::AccelStruct:
                    valid = false;
                    break;
            }
        }
        if (!valid) {
            log(LogLevel::Error, "bind group \"%s\" has a bad entry for slot %u", desc.name,
                entry.slot);
            return Result::InvalidArgument;
        }
        entries.push_back(native);
    }
    WGPUBindGroupDescriptor info = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    info.label = toWebgpu(desc.name);
    info.layout = layout->layout;
    info.entryCount = entries.size();
    info.entries = entries.data();
    group.group = wgpuDeviceCreateBindGroup(device, &info);
    if (!group.group) return Result::OutOfMemory;
    *out = groups.add(group);
    if (*out) return Result::Ok;
    wgpuBindGroupRelease(group.group);
    return Result::OutOfMemory;
}

Result WebgpuDevice::createPipelineLayout(const PipelineLayout& desc, WGPUPipelineLayout* out) {
    if (desc.bindless) {
        log(LogLevel::Error, "a bindless pipeline needs Feature::Bindless");
        return Result::Unsupported;
    }
    if (desc.groups.count > kMaxBindGroups || desc.pushConstantBytes > kMaxPushConstantBytes ||
        desc.pushConstantBytes % 4 != 0) {
        log(LogLevel::Error, "pipeline has too many bind groups or a bad push constant size");
        return Result::InvalidArgument;
    }
    WGPUBindGroupLayout natives[kMaxBindGroups] = {};
    for (size_t i = 0; i < desc.groups.count; ++i) {
        const WebgpuBindGroupLayout* layout = layouts.get(desc.groups[i]);
        if (!layout) {
            log(LogLevel::Error, "pipeline bind group layout %zu doesn't exist", i);
            return Result::InvalidArgument;
        }
        natives[i] = layout->layout;
    }
    WGPUPipelineLayoutDescriptor info = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    info.bindGroupLayoutCount = desc.groups.count;
    info.bindGroupLayouts = natives;
    info.immediateSize = desc.pushConstantBytes;
    *out = wgpuDeviceCreatePipelineLayout(device, &info);
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result WebgpuDevice::createShaderModule(const ShaderCode& shader, WGPUShaderModule* out) {
    if (shader.code.count == 0) {
        log(LogLevel::Error, "shader \"%s\" has no WGSL", shader.entryPoint);
        return Result::InvalidArgument;
    }
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code.data = reinterpret_cast<const char*>(shader.code.data);
    source.code.length = shader.code.count;
    WGPUShaderModuleDescriptor info = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    info.nextInChain = &source.chain;
    info.label = toWebgpu(shader.entryPoint);
    *out = wgpuDeviceCreateShaderModule(device, &info);
    if (!*out) return Result::OutOfMemory;
    return !canBlock_ || shaderParsed(*out) ? Result::Ok : Result::InvalidArgument;
}

// without validation, Dawn crashes on a pipeline whose shader didn't parse
bool WebgpuDevice::shaderParsed(WGPUShaderModule module) {
    bool parsed = false;
    WGPUCompilationInfoCallbackInfo callback = WGPU_COMPILATION_INFO_CALLBACK_INFO_INIT;
    callback.mode = callbackMode();
    callback.userdata1 = &parsed;
    callback.callback = [](WGPUCompilationInfoRequestStatus status, const WGPUCompilationInfo* info,
                           void* user, void* /*unused*/) {
        if (status != WGPUCompilationInfoRequestStatus_Success) return;
        bool ok = true;
        for (size_t i = 0; i < info->messageCount; ++i) {
            ok = ok && info->messages[i].type != WGPUCompilationMessageType_Error;
        }
        *static_cast<bool*>(user) = ok;
    };
    return wait(wgpuShaderModuleGetCompilationInfo(module, callback), UINT64_MAX) && parsed;
}

WebgpuDevice::PendingPipeline* WebgpuDevice::addPipeline(PipelineHandle* out) {
    *out = pipelines.add({});
    if (!*out) return nullptr;
    auto* pending = new PendingPipeline();
    pending->self = this;
    pending->handle = *out;
    return pending;
}

void WebgpuDevice::pipelineReady(void* user, WGPUCreatePipelineAsyncStatus status,
                                 WebgpuPipeline pipeline, WGPUStringView message) {
    const std::unique_ptr<PendingPipeline> pending(static_cast<PendingPipeline*>(user));
    if (status == WGPUCreatePipelineAsyncStatus_CallbackCancelled) return;
    const bool ok = status == WGPUCreatePipelineAsyncStatus_Success;
    if (!ok) pending->self->log(LogLevel::Error, "%s", toString(message).c_str());
    pipeline.status = ok ? Result::Ok : Result::InvalidArgument;
    WebgpuPipeline* slot = pending->self->pipelines.get(pending->handle);
    if (slot) {
        *slot = pipeline;
        return;
    }
    if (pipeline.render) wgpuRenderPipelineRelease(pipeline.render);
    if (pipeline.compute) wgpuComputePipelineRelease(pipeline.compute);
}

// Dawn leaves a thread behind for each pipeline made the async way
void WebgpuDevice::catchErrors() {
    for (const WGPUErrorFilter filter : kErrorFilters) wgpuDevicePushErrorScope(device, filter);
}

Result WebgpuDevice::finishPipeline(WebgpuPipeline pipeline, PipelineHandle* out) {
    struct Caught {
        bool failed = false;
        std::string message;
    } caught;
    for (size_t i = 0; i < std::size(kErrorFilters); ++i) {
        WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.mode = callbackMode();
        callback.userdata1 = &caught;
        callback.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type,
                               WGPUStringView message, void* user, void* /*unused*/) {
            if (status == WGPUPopErrorScopeStatus_Success && type == WGPUErrorType_NoError) return;
            auto* error = static_cast<Caught*>(user);
            error->failed = true;
            error->message = toString(message);
        };
        if (!wait(wgpuDevicePopErrorScope(device, callback), UINT64_MAX)) caught.failed = true;
    }
    Result result = Result::OutOfMemory;
    if (caught.failed) {
        log(LogLevel::Error, "%s", caught.message.c_str());
        result = lost_ ? Result::DeviceLost : Result::InvalidArgument;
    } else {
        pipeline.status = Result::Ok;
        *out = pipelines.add(pipeline);
        if (*out) return Result::Ok;
    }
    if (pipeline.render) wgpuRenderPipelineRelease(pipeline.render);
    if (pipeline.compute) wgpuComputePipelineRelease(pipeline.compute);
    return result;
}

Result WebgpuDevice::createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    info.label = toWebgpu(desc.name);
    info.compute.entryPoint = toWebgpu(desc.shader.entryPoint);
    WGPUPipelineLayout layout = nullptr;
    WGPUShaderModule module = nullptr;
    Result result = createPipelineLayout(desc.layout, &layout);
    if (result == Result::Ok) result = createShaderModule(desc.shader, &module);
    info.layout = layout;
    info.compute.module = module;
    if (result == Result::Ok && canBlock_) {
        catchErrors();
        WebgpuPipeline pipeline;
        pipeline.compute = wgpuDeviceCreateComputePipeline(device, &info);
        result = finishPipeline(pipeline, out);
    } else if (result == Result::Ok) {
        PendingPipeline* pending = addPipeline(out);
        if (!pending) result = Result::OutOfMemory;
        WGPUCreateComputePipelineAsyncCallbackInfo callback =
            WGPU_CREATE_COMPUTE_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
        callback.mode = callbackMode();
        callback.userdata1 = pending;
        callback.callback = [](WGPUCreatePipelineAsyncStatus status, WGPUComputePipeline native,
                               WGPUStringView message, void* user, void* /*unused*/) {
            WebgpuPipeline pipeline;
            pipeline.compute = native;
            pipelineReady(user, status, pipeline, message);
        };
        if (pending) wgpuDeviceCreateComputePipelineAsync(device, &info, callback);
    }
    if (module) wgpuShaderModuleRelease(module);
    if (layout) wgpuPipelineLayoutRelease(layout);
    return result;
}

Result WebgpuDevice::createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    if (desc.mesh.code.count > 0) {
        log(LogLevel::Error, "pipeline \"%s\" needs Feature::MeshShader", desc.name);
        return Result::Unsupported;
    }
    if (desc.colorTargets.count > kMaxColorTargets) {
        log(LogLevel::Error, "pipeline \"%s\" has too many colour targets", desc.name);
        return Result::InvalidArgument;
    }

    std::vector<std::vector<WGPUVertexAttribute>> attributes(desc.vertexBuffers.count);
    for (const VertexAttribute& item : desc.vertexAttributes) {
        WGPUVertexAttribute attribute = WGPU_VERTEX_ATTRIBUTE_INIT;
        attribute.format = toVertexFormat(item.format);
        attribute.offset = item.offset;
        attribute.shaderLocation = item.location;
        if (item.bufferSlot >= attributes.size() || attribute.format == WGPUVertexFormat{}) {
            log(LogLevel::Error, "pipeline \"%s\" has a bad vertex attribute", desc.name);
            return Result::InvalidArgument;
        }
        attributes[item.bufferSlot].push_back(attribute);
    }
    std::vector<WGPUVertexBufferLayout> vertexBuffers;
    for (const VertexBufferLayout& item : desc.vertexBuffers) {
        const std::vector<WGPUVertexAttribute>& own = attributes[vertexBuffers.size()];
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode =
            item.perInstance ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
        buffer.arrayStride = item.stride;
        buffer.attributeCount = own.size();
        buffer.attributes = own.data();
        vertexBuffers.push_back(buffer);
    }

    WGPUBlendState blends[kMaxColorTargets];
    WGPUColorTargetState targets[kMaxColorTargets];
    for (size_t i = 0; i < desc.colorTargets.count; ++i) {
        const ColorTargetState& target = desc.colorTargets[i];
        targets[i] = WGPU_COLOR_TARGET_STATE_INIT;
        targets[i].format = sameframe::toWebgpu(target.format);
        if (target.blend == BlendMode::Opaque) continue;
        blends[i] = blendState(target.blend);
        targets[i].blend = &blends[i];
    }

    WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    info.label = toWebgpu(desc.name);
    info.vertex.entryPoint = toWebgpu(desc.vertex.entryPoint);
    info.vertex.bufferCount = vertexBuffers.size();
    info.vertex.buffers = vertexBuffers.data();
    info.primitive.topology = toWebgpu(desc.topology);
    if (desc.topology == Topology::TriangleStrip) {
        info.primitive.stripIndexFormat = desc.stripIndexType == IndexType::Uint16
                                              ? WGPUIndexFormat_Uint16
                                              : WGPUIndexFormat_Uint32;
    }
    info.primitive.frontFace = desc.frontCounterClockwise ? WGPUFrontFace_CCW : WGPUFrontFace_CW;
    info.primitive.cullMode = toWebgpu(desc.cull);
    info.multisample.count = desc.sampleCount;
    WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
    if (desc.depthFormat != Format::Unknown) {
        depth.format = sameframe::toWebgpu(desc.depthFormat);
        depth.depthWriteEnabled = desc.depthWrite ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        depth.depthCompare = sameframe::toWebgpu(desc.depthCompare);
        info.depthStencil = &depth;
    }

    WGPUPipelineLayout layout = nullptr;
    WGPUShaderModule vertex = nullptr;
    WGPUShaderModule fragment = nullptr;
    Result result = createPipelineLayout(desc.layout, &layout);
    if (result == Result::Ok) result = createShaderModule(desc.vertex, &vertex);
    info.layout = layout;
    info.vertex.module = vertex;
    WGPUFragmentState fragmentState = WGPU_FRAGMENT_STATE_INIT;
    if (result == Result::Ok && desc.fragment.code.count > 0) {
        result = createShaderModule(desc.fragment, &fragment);
        fragmentState.module = fragment;
        fragmentState.entryPoint = toWebgpu(desc.fragment.entryPoint);
        fragmentState.targetCount = desc.colorTargets.count;
        fragmentState.targets = targets;
        info.fragment = &fragmentState;
    }
    if (result == Result::Ok && canBlock_) {
        catchErrors();
        WebgpuPipeline pipeline;
        pipeline.render = wgpuDeviceCreateRenderPipeline(device, &info);
        result = finishPipeline(pipeline, out);
    } else if (result == Result::Ok) {
        PendingPipeline* pending = addPipeline(out);
        if (!pending) result = Result::OutOfMemory;
        WGPUCreateRenderPipelineAsyncCallbackInfo callback =
            WGPU_CREATE_RENDER_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
        callback.mode = callbackMode();
        callback.userdata1 = pending;
        callback.callback = [](WGPUCreatePipelineAsyncStatus status, WGPURenderPipeline native,
                               WGPUStringView message, void* user, void* /*unused*/) {
            WebgpuPipeline pipeline;
            pipeline.render = native;
            pipelineReady(user, status, pipeline, message);
        };
        if (pending) wgpuDeviceCreateRenderPipelineAsync(device, &info, callback);
    }
    if (fragment) wgpuShaderModuleRelease(fragment);
    if (vertex) wgpuShaderModuleRelease(vertex);
    if (layout) wgpuPipelineLayoutRelease(layout);
    return result;
}

Result WebgpuDevice::createTimestampHeap(uint32_t count, TimestampHeapHandle* out) {
    *out = {};
    if (!hasAny(caps_.features, Feature::Timestamps)) return Result::Unsupported;
    WGPUQuerySetDescriptor info = WGPU_QUERY_SET_DESCRIPTOR_INIT;
    info.type = WGPUQueryType_Timestamp;
    info.count = count;
    WebgpuTimestampHeap heap;
    heap.count = count;
    heap.set = wgpuDeviceCreateQuerySet(device, &info);
    if (!heap.set) return Result::OutOfMemory;
    heap.resolve = createNativeBuffer("timestamps", count * sizeof(uint64_t),
                                      WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
    if (heap.resolve) *out = timestampHeaps.add(heap);
    if (*out) return Result::Ok;
    if (heap.resolve) wgpuBufferRelease(heap.resolve);
    wgpuQuerySetRelease(heap.set);
    return Result::OutOfMemory;
}

Result WebgpuDevice::pipelineStatus(PipelineHandle pipeline) {
    const WebgpuPipeline* found = pipelines.get(pipeline);
    return found ? found->status : Result::InvalidArgument;
}

void WebgpuDevice::destroy(BufferHandle handle) {
    WebgpuBuffer item;
    if (!buffers.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    oldBuffers_.push_back(item.buffer);
}

void WebgpuDevice::destroy(TextureHandle handle) {
    WebgpuTexture item;
    if (!textures.remove(handle, &item)) return;
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    oldTextures_.push_back(item.texture);
}

// WebGPU keeps the rest alive for as long as a list uses them
void WebgpuDevice::destroy(TextureViewHandle handle) {
    WebgpuTextureView item;
    if (views.remove(handle, &item)) wgpuTextureViewRelease(item.view);
}

void WebgpuDevice::destroy(SamplerHandle handle) {
    WebgpuSampler item;
    if (samplers.remove(handle, &item)) wgpuSamplerRelease(item.sampler);
}

void WebgpuDevice::destroy(BindGroupLayoutHandle handle) {
    WebgpuBindGroupLayout item;
    if (layouts.remove(handle, &item)) wgpuBindGroupLayoutRelease(item.layout);
}

void WebgpuDevice::destroy(BindGroupHandle handle) {
    WebgpuBindGroup item;
    if (groups.remove(handle, &item)) wgpuBindGroupRelease(item.group);
}

void WebgpuDevice::destroy(PipelineHandle handle) {
    WebgpuPipeline item;
    if (!pipelines.remove(handle, &item)) return;
    if (item.render) wgpuRenderPipelineRelease(item.render);
    if (item.compute) wgpuComputePipelineRelease(item.compute);
}

void WebgpuDevice::destroy(TimestampHeapHandle handle) {
    WebgpuTimestampHeap item;
    if (!timestampHeaps.remove(handle, &item)) return;
    wgpuQuerySetRelease(item.set);
    wgpuBufferRelease(item.resolve);
}

Result WebgpuDevice::createAccelStruct(const AccelStructDesc& /*desc*/, AccelStructHandle* out) {
    *out = {};
    log(LogLevel::Error, "WebGPU has no ray tracing");
    return Result::Unsupported;
}

BindlessIndex WebgpuDevice::bindlessIndex(TextureViewHandle /*view*/, bool /*writable*/) {
    log(LogLevel::Error, "WebGPU has no bindless");
    return {};
}

BindlessIndex WebgpuDevice::bindlessIndex(SamplerHandle /*sampler*/) {
    log(LogLevel::Error, "WebGPU has no bindless");
    return {};
}

BindlessIndex WebgpuDevice::bindlessIndex(BufferHandle /*buffer*/, uint32_t /*structStride*/,
                                          bool /*writable*/) {
    log(LogLevel::Error, "WebGPU has no bindless");
    return {};
}

}
