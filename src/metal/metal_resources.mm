#include <algorithm>
#include <cstring>

#include "metal/metal_internal.h"

namespace sameframe {

namespace {

MTLSamplerAddressMode toMetal(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:
            return MTLSamplerAddressModeRepeat;
        case AddressMode::MirrorRepeat:
            return MTLSamplerAddressModeMirrorRepeat;
        case AddressMode::ClampToEdge:
            return MTLSamplerAddressModeClampToEdge;
    }
    return MTLSamplerAddressModeRepeat;
}

MTLSamplerMinMagFilter toMetal(Filter filter) {
    return filter == Filter::Linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
}

MTLPrimitiveType toMetal(Topology topology) {
    switch (topology) {
        case Topology::TriangleList:
            return MTLPrimitiveTypeTriangle;
        case Topology::TriangleStrip:
            return MTLPrimitiveTypeTriangleStrip;
        case Topology::LineList:
            return MTLPrimitiveTypeLine;
        case Topology::PointList:
            return MTLPrimitiveTypePoint;
    }
    return MTLPrimitiveTypeTriangle;
}

MTLCullMode toMetal(CullMode mode) {
    switch (mode) {
        case CullMode::None:
            return MTLCullModeNone;
        case CullMode::Front:
            return MTLCullModeFront;
        case CullMode::Back:
            return MTLCullModeBack;
    }
    return MTLCullModeNone;
}

MTLSize toSize(const uint32_t (&size)[3]) { return MTLSizeMake(size[0], size[1], size[2]); }

void setBlend(MTL4RenderPipelineColorAttachmentDescriptor* out, BlendMode mode) {
    if (mode == BlendMode::Opaque) return;
    out.blendingState = MTL4BlendStateEnabled;
    out.sourceRGBBlendFactor =
        mode == BlendMode::Alpha ? MTLBlendFactorSourceAlpha : MTLBlendFactorOne;
    out.sourceAlphaBlendFactor = MTLBlendFactorOne;
    const MTLBlendFactor destination =
        mode == BlendMode::Additive ? MTLBlendFactorOne : MTLBlendFactorOneMinusSourceAlpha;
    out.destinationRGBBlendFactor = destination;
    out.destinationAlphaBlendFactor = destination;
}

template <typename T>
uint64_t resourceId(T object) {
    const MTLResourceID id = object.gpuResourceID;
    static_assert(sizeof(id) == sizeof(uint64_t));
    uint64_t value = 0;
    std::memcpy(&value, &id, sizeof(value));
    return value;
}

}

Result MetalDevice::createBuffer(const BufferDesc& desc, BufferHandle* out) {
    return allocateBuffer(desc, false, out);
}

Result MetalDevice::allocateBuffer(const BufferDesc& desc, bool cpuWrites, BufferHandle* out) {
    *out = {};
    if (desc.size == 0 || desc.usage == BufferUsage::None) {
        log(LogLevel::Error, "buffer \"%s\" needs a size and a usage", desc.name);
        return Result::InvalidArgument;
    }
    MTLResourceOptions options = MTLResourceStorageModePrivate;
    if (desc.memory == Memory::Readback) options = MTLResourceStorageModeShared;
    if (cpuWrites) options = MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined;
    @autoreleasepool {
        MetalBuffer buffer;
        buffer.buffer = [device newBufferWithLength:desc.size options:options];
        if (!buffer.buffer) {
            log(LogLevel::Error, "no memory for buffer \"%s\"", desc.name);
            return Result::OutOfMemory;
        }
        buffer.buffer.label = toString(desc.name);
        buffer.size = desc.size;
        buffer.memory = desc.memory;
        *out = buffers.add(buffer);
        if (!*out) return Result::OutOfMemory;
        makeResident(buffer.buffer);
    }
    return Result::Ok;
}

Result MetalDevice::createTexture(const TextureDesc& desc, TextureHandle* out) {
    *out = {};
    const bool badSamples = desc.sampleCount != 1 && desc.sampleCount != 4;
    if (toMetal(desc.format) == MTLPixelFormatInvalid || desc.usage == TextureUsage::None ||
        badSamples) {
        log(LogLevel::Error, "texture \"%s\" needs a format, a usage and 1 or 4 samples",
            desc.name);
        return Result::InvalidArgument;
    }
    const bool is3D = desc.kind == TextureKind::Tex3D;
    @autoreleasepool {
        MTLTextureDescriptor* info = [MTLTextureDescriptor new];
        info.textureType = desc.sampleCount > 1 ? MTLTextureType2DMultisample : toMetal(desc.kind);
        info.pixelFormat = toMetal(desc.format);
        info.width = desc.size.width;
        info.height = desc.size.height;
        info.depth = is3D ? desc.size.depthOrLayers : 1;
        if (desc.kind == TextureKind::Tex2DArray) info.arrayLength = desc.size.depthOrLayers;
        info.mipmapLevelCount = desc.mipCount;
        info.sampleCount = desc.sampleCount;
        info.storageMode = MTLStorageModePrivate;
        info.usage = MTLTextureUsageUnknown;
        if (hasAny(desc.usage, TextureUsage::Sampled)) info.usage |= MTLTextureUsageShaderRead;
        if (hasAny(desc.usage, TextureUsage::Storage)) {
            info.usage |= MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        }
        if (hasAny(desc.usage, TextureUsage::RenderTarget)) {
            info.usage |= MTLTextureUsageRenderTarget;
        }
        MetalTexture texture;
        texture.texture = [device newTextureWithDescriptor:info];
        if (!texture.texture) {
            log(LogLevel::Error, "no memory for texture \"%s\"", desc.name);
            return Result::OutOfMemory;
        }
        texture.texture.label = toString(desc.name);
        texture.format = desc.format;
        texture.size = desc.size;
        texture.is3D = is3D;
        *out = textures.add(texture);
        if (!*out) return Result::OutOfMemory;
        makeResident(texture.texture);
    }
    return Result::Ok;
}

Result MetalDevice::createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) {
    *out = {};
    const MetalTexture* texture = textures.get(desc.texture);
    if (!texture) {
        log(LogLevel::Error, "createTextureView() got a texture that doesn't exist");
        return Result::InvalidArgument;
    }
    const uint32_t mips = static_cast<uint32_t>(texture->texture.mipmapLevelCount);
    uint32_t layers = texture->is3D ? 1 : texture->size.depthOrLayers;
    if (desc.baseMip >= mips || desc.baseLayer >= layers) {
        log(LogLevel::Error, "createTextureView() starts outside its texture");
        return Result::InvalidArgument;
    }
    layers = desc.layerCount == kRemaining ? layers - desc.baseLayer : desc.layerCount;
    if (desc.kind == TextureKind::Tex2D) layers = 1;
    const NSRange mipRange = NSMakeRange(
        desc.baseMip, desc.mipCount == kRemaining ? mips - desc.baseMip : desc.mipCount);
    @autoreleasepool {
        MetalTextureView view;
        view.view = [texture->texture
            newTextureViewWithPixelFormat:toMetal(desc.format == Format::Unknown ? texture->format
                                                                                 : desc.format)
                              textureType:texture->texture.sampleCount > 1
                                              ? MTLTextureType2DMultisample
                                              : toMetal(desc.kind)
                                   levels:mipRange
                                   slices:NSMakeRange(desc.baseLayer, layers)];
        if (!view.view) {
            log(LogLevel::Error, "Metal can't make that view of \"%s\"",
                texture->texture.label.UTF8String);
            return Result::InvalidArgument;
        }
        view.width = std::max(1u, texture->size.width >> desc.baseMip);
        view.height = std::max(1u, texture->size.height >> desc.baseMip);
        *out = views.add(view);
    }
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result MetalDevice::createSampler(const SamplerDesc& desc, SamplerHandle* out) {
    *out = {};
    @autoreleasepool {
        MTLSamplerDescriptor* info = [MTLSamplerDescriptor new];
        info.minFilter = toMetal(desc.minFilter);
        info.magFilter = toMetal(desc.magFilter);
        info.mipFilter = desc.mipFilter == Filter::Linear ? MTLSamplerMipFilterLinear
                                                          : MTLSamplerMipFilterNearest;
        info.sAddressMode = toMetal(desc.addressU);
        info.tAddressMode = toMetal(desc.addressV);
        info.rAddressMode = toMetal(desc.addressW);
        info.maxAnisotropy = std::clamp(desc.maxAnisotropy, 1u, 16u);
        if (desc.comparison) info.compareFunction = sameframe::toMetal(desc.compare);
        info.supportArgumentBuffers = YES;
        MetalSampler sampler;
        sampler.sampler = [device newSamplerStateWithDescriptor:info];
        if (sampler.sampler) *out = samplers.add(sampler);
    }
    if (*out) return Result::Ok;
    log(LogLevel::Error, "too many samplers");
    return Result::OutOfMemory;
}

Result MetalDevice::createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                          BindGroupLayoutHandle* out) {
    *out = {};
    MetalBindGroupLayout layout;
    layout.bufferIndex = desc.nativeSpace;
    if (layout.bufferIndex >= kFirstVertexBuffer) {
        log(LogLevel::Error, "bind group layout \"%s\" has too high a buffer index", desc.name);
        return Result::InvalidArgument;
    }
    for (const BindGroupLayoutEntry& entry : desc.entries) {
        if (entry.type == BindingType::AccelStruct && !hasAny(caps_.features, Feature::RayQuery)) {
            log(LogLevel::Error, "bind group layout \"%s\" needs Feature::RayQuery", desc.name);
            return Result::Unsupported;
        }
        layout.entries.push_back(entry);
    }
    // dynamic offsets are given in slot order
    std::sort(layout.entries.begin(), layout.entries.end(),
              [](const auto& a, const auto& b) { return a.slot < b.slot; });
    *out = layouts.add(layout);
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result MetalDevice::createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) {
    *out = {};
    const MetalBindGroupLayout* layout = layouts.get(desc.layout);
    if (!layout || layout->entries.size() != desc.entries.count) {
        log(LogLevel::Error, "bind group \"%s\" doesn't match its layout", desc.name);
        return Result::InvalidArgument;
    }
    MetalBindGroup group;
    group.bufferIndex = layout->bufferIndex;
    for (const BindGroupLayoutEntry& item : layout->entries) {
        const auto* entry = std::find_if(desc.entries.begin(), desc.entries.end(),
                                         [&](const auto& e) { return e.slot == item.slot; });
        uint64_t word = 0;
        bool valid = entry != desc.entries.end();
        if (valid) {
            const MetalBuffer* buffer = buffers.get(entry->buffer);
            const MetalTextureView* view = views.get(entry->texture);
            const MetalSampler* sampler = samplers.get(entry->sampler);
            const MetalAccelStruct* accel = accelStructs.get(entry->accelStruct);
            switch (item.type) {
                case BindingType::UniformBufferDynamic:
                    group.dynamicWords.push_back(item.nativeSlot);
                    // the same rule as the other backends
                    valid = entry->size != kRemaining;
                    [[fallthrough]];
                case BindingType::UniformBuffer:
                case BindingType::StorageBufferRead:
                case BindingType::StorageBufferReadWrite:
                    valid = valid && buffer;
                    if (valid) word = buffer->buffer.gpuAddress + entry->offset;
                    break;
                case BindingType::SampledTexture:
                case BindingType::StorageTextureWrite:
                case BindingType::StorageTextureReadWrite:
                    valid = view != nullptr;
                    if (valid) word = resourceId(view->view);
                    break;
                case BindingType::Sampler:
                case BindingType::ComparisonSampler:
                    valid = sampler != nullptr;
                    if (valid) word = resourceId(sampler->sampler);
                    break;
                case BindingType::AccelStruct:
                    valid = accel && accel->maxInstances > 0;
                    if (valid) word = resourceId(accel->native);
                    break;
            }
        }
        if (!valid) {
            log(LogLevel::Error, "bind group \"%s\" has a bad entry for slot %u", desc.name,
                item.slot);
            return Result::InvalidArgument;
        }
        if (group.words.size() <= item.nativeSlot) group.words.resize(item.nativeSlot + 1);
        group.words[item.nativeSlot] = word;
    }
    *out = groups.add(group);
    return *out ? Result::Ok : Result::OutOfMemory;
}

bool MetalDevice::checkLayout(const PipelineLayout& desc) {
    if (desc.groups.count > kMaxBindGroups || desc.pushConstantBytes > kMaxPushConstantBytes ||
        desc.pushConstantBytes % 4 != 0 || desc.pushConstantNativeSlot >= kFirstVertexBuffer) {
        log(LogLevel::Error, "pipeline has too many bind groups or bad push constants");
        return false;
    }
    for (size_t i = 0; i < desc.groups.count; ++i) {
        if (layouts.get(desc.groups[i])) continue;
        log(LogLevel::Error, "pipeline bind group layout %zu doesn't exist", i);
        return false;
    }
    return true;
}

// nil after an error
MTL4FunctionDescriptor* MetalDevice::createFunction(const ShaderCode& shader) {
    NSString* source = [[NSString alloc] initWithBytes:shader.code.data
                                                length:shader.code.count
                                              encoding:NSUTF8StringEncoding];
    if (source.length == 0) {
        log(LogLevel::Error, "shader \"%s\" isn't Metal source", shader.entryPoint);
        return nil;
    }
    MTLCompileOptions* options = [MTLCompileOptions new];
    options.languageVersion = MTLLanguageVersion3_2;
    // the other APIs keep NaN and infinity
    options.mathMode = MTLMathModeRelaxed;
    options.preserveInvariance = YES;
    MTL4LibraryDescriptor* info = [MTL4LibraryDescriptor new];
    info.source = source;
    info.options = options;
    info.name = toString(shader.entryPoint);
    NSError* error = nil;
    MTL4LibraryFunctionDescriptor* function = [MTL4LibraryFunctionDescriptor new];
    function.name = info.name;
    function.library = [compiler_ newLibraryWithDescriptor:info error:&error];
    if (function.library) return function;
    log(LogLevel::Error, "shader \"%s\" doesn't compile: %s", shader.entryPoint, errorText(error));
    return nil;
}

Result MetalDevice::createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    if (!checkLayout(desc.layout)) return Result::InvalidArgument;
    @autoreleasepool {
        MTL4ComputePipelineDescriptor* info = [MTL4ComputePipelineDescriptor new];
        info.label = toString(desc.name);
        info.computeFunctionDescriptor = createFunction(desc.shader);
        if (!info.computeFunctionDescriptor) return Result::InvalidArgument;
        MetalPipeline pipeline;
        pipeline.workgroupSize = toSize(desc.workgroupSize);
        info.requiredThreadsPerThreadgroup = pipeline.workgroupSize;
        NSError* error = nil;
        pipeline.compute = [compiler_ newComputePipelineStateWithDescriptor:info
                                                        compilerTaskOptions:nil
                                                                      error:&error];
        if (!pipeline.compute) {
            log(LogLevel::Error, "pipeline \"%s\" failed: %s", desc.name, errorText(error));
            return Result::InvalidArgument;
        }
        pipeline.pushConstantIndex = desc.layout.pushConstantNativeSlot;
        *out = pipelines.add(pipeline);
    }
    return *out ? Result::Ok : Result::OutOfMemory;
}

// the fragment shader and targets, which both kinds of pipeline name the same way
template <typename Info>
bool MetalDevice::setFragment(Info* info, const RenderPipelineDesc& desc) {
    if (desc.fragment.code.count > 0) {
        info.fragmentFunctionDescriptor = createFunction(desc.fragment);
        if (!info.fragmentFunctionDescriptor) return false;
    }
    info.rasterSampleCount = desc.sampleCount;
    for (size_t i = 0; i < desc.colorTargets.count; ++i) {
        info.colorAttachments[i].pixelFormat = sameframe::toMetal(desc.colorTargets[i].format);
        setBlend(info.colorAttachments[i], desc.colorTargets[i].blend);
    }
    return true;
}

MTL4PipelineDescriptor* MetalDevice::describeVertices(const RenderPipelineDesc& desc) {
    MTL4RenderPipelineDescriptor* info = [MTL4RenderPipelineDescriptor new];
    info.vertexFunctionDescriptor = createFunction(desc.vertex);
    if (!info.vertexFunctionDescriptor || !setFragment(info, desc)) return nil;

    MTLVertexDescriptor* vertices = [MTLVertexDescriptor new];
    for (size_t i = 0; i < desc.vertexBuffers.count; ++i) {
        const VertexBufferLayout& item = desc.vertexBuffers[i];
        MTLVertexBufferLayoutDescriptor* layout = vertices.layouts[kFirstVertexBuffer + i];
        layout.stride = item.stride;
        layout.stepFunction =
            item.perInstance ? MTLVertexStepFunctionPerInstance : MTLVertexStepFunctionPerVertex;
    }
    for (const VertexAttribute& item : desc.vertexAttributes) {
        MTLVertexAttributeDescriptor* attribute = vertices.attributes[item.location];
        attribute.format = toMetalVertexFormat(item.format);
        attribute.offset = item.offset;
        attribute.bufferIndex = kFirstVertexBuffer + item.bufferSlot;
    }
    if (desc.vertexAttributes.count > 0) info.vertexDescriptor = vertices;
    return info;
}

MTL4PipelineDescriptor* MetalDevice::describeMeshes(const RenderPipelineDesc& desc) {
    MTL4MeshRenderPipelineDescriptor* info = [MTL4MeshRenderPipelineDescriptor new];
    if (desc.task.code.count > 0) {
        info.objectFunctionDescriptor = createFunction(desc.task);
        if (!info.objectFunctionDescriptor) return nil;
        info.requiredThreadsPerObjectThreadgroup = toSize(desc.taskWorkgroupSize);
    }
    info.meshFunctionDescriptor = createFunction(desc.mesh);
    if (!info.meshFunctionDescriptor) return nil;
    info.requiredThreadsPerMeshThreadgroup = toSize(desc.meshWorkgroupSize);
    return setFragment(info, desc) ? info : nil;
}

Result MetalDevice::createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    const bool isMesh = desc.mesh.code.count > 0;
    if (isMesh && !hasAny(caps_.features, Feature::MeshShader)) {
        log(LogLevel::Error, "pipeline \"%s\" needs Feature::MeshShader", desc.name);
        return Result::Unsupported;
    }
    if (desc.colorTargets.count > kMaxColorTargets ||
        desc.vertexBuffers.count > kMaxVertexBuffers) {
        log(LogLevel::Error, "pipeline \"%s\" has too many colour targets or vertex buffers",
            desc.name);
        return Result::InvalidArgument;
    }
    if (!checkLayout(desc.layout)) return Result::InvalidArgument;
    @autoreleasepool {
        MTL4PipelineDescriptor* info = isMesh ? describeMeshes(desc) : describeVertices(desc);
        if (!info) return Result::InvalidArgument;
        info.label = toString(desc.name);

        const bool hasDepth = desc.depthFormat != Format::Unknown;
        MTLDepthStencilDescriptor* depth = [MTLDepthStencilDescriptor new];
        depth.depthCompareFunction =
            hasDepth ? sameframe::toMetal(desc.depthCompare) : MTLCompareFunctionAlways;
        depth.depthWriteEnabled = hasDepth && desc.depthWrite;

        MetalPipeline pipeline;
        NSError* error = nil;
        pipeline.render = [compiler_ newRenderPipelineStateWithDescriptor:info
                                                      compilerTaskOptions:nil
                                                                    error:&error];
        pipeline.depth = [device newDepthStencilStateWithDescriptor:depth];
        if (!pipeline.render || !pipeline.depth) {
            log(LogLevel::Error, "pipeline \"%s\" failed: %s", desc.name, errorText(error));
            return Result::InvalidArgument;
        }
        pipeline.isMesh = isMesh;
        pipeline.taskWorkgroupSize = toSize(desc.taskWorkgroupSize);
        pipeline.meshWorkgroupSize = toSize(desc.meshWorkgroupSize);
        pipeline.topology = toMetal(desc.topology);
        pipeline.cull = toMetal(desc.cull);
        pipeline.frontFace =
            desc.frontCounterClockwise ? MTLWindingCounterClockwise : MTLWindingClockwise;
        pipeline.pushConstantIndex = desc.layout.pushConstantNativeSlot;
        *out = pipelines.add(pipeline);
    }
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result MetalDevice::createTimestampHeap(uint32_t count, TimestampHeapHandle* out) {
    *out = {};
    @autoreleasepool {
        MTL4CounterHeapDescriptor* info = [MTL4CounterHeapDescriptor new];
        info.type = MTL4CounterHeapTypeTimestamp;
        info.count = count;
        NSError* error = nil;
        MetalTimestampHeap heap;
        heap.heap = [device newCounterHeapWithDescriptor:info error:&error];
        heap.filler = [device newBufferWithLength:sizeof(uint32_t)
                                          options:MTLResourceStorageModePrivate];
        heap.count = count;
        if (!heap.heap || !heap.filler) {
            log(LogLevel::Error, "can't make a timestamp heap: %s", errorText(error));
            return Result::OutOfMemory;
        }
        makeResident(heap.filler);
        *out = timestampHeaps.add(heap);
    }
    return *out ? Result::Ok : Result::OutOfMemory;
}

// nil after an error
MTL4AccelerationStructureTriangleGeometryDescriptor* MetalDevice::createGeometry(
    const AccelGeometry& item) {
    const MetalBuffer* vertices = buffers.get(item.vertices);
    const MetalBuffer* indices = buffers.get(item.indices);
    if (!vertices || !indices || item.vertexCount == 0 || item.indexCount == 0) return nil;
    const uint64_t indexSize = item.indexType == IndexType::Uint16 ? 2 : 4;
    auto* out = [MTL4AccelerationStructureTriangleGeometryDescriptor new];
    out.vertexBuffer = MTL4BufferRangeMake(vertices->buffer.gpuAddress + item.vertexOffset,
                                           uint64_t{item.vertexCount} * item.vertexStride);
    out.vertexFormat = MTLAttributeFormatFloat3;
    out.vertexStride = item.vertexStride;
    out.indexBuffer = MTL4BufferRangeMake(indices->buffer.gpuAddress + item.indexOffset,
                                          item.indexCount * indexSize);
    out.indexType = item.indexType == IndexType::Uint16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
    out.triangleCount = item.indexCount / 3;
    out.opaque = item.opaque;
    return out;
}

Result MetalDevice::createAccelStruct(const AccelStructDesc& desc, AccelStructHandle* out) {
    *out = {};
    if (!hasAny(caps_.features, Feature::RayQuery)) {
        log(LogLevel::Error, "createAccelStruct() needs Feature::RayQuery");
        return Result::Unsupported;
    }
    @autoreleasepool {
        NSMutableArray* geometry = [NSMutableArray new];
        bool valid = (desc.geometry.count > 0) != (desc.maxInstances > 0);
        for (const AccelGeometry& item : desc.geometry) {
            auto* triangles = createGeometry(item);
            valid = valid && triangles;
            if (triangles) [geometry addObject:triangles];
        }
        if (!valid) {
            log(LogLevel::Error, "acceleration structure \"%s\" needs either geometry or instances",
                desc.name);
            return Result::InvalidArgument;
        }
        MetalAccelStruct accel;
        accel.maxInstances = desc.maxInstances;
        if (desc.maxInstances > 0) {
            auto* top = [MTL4InstanceAccelerationStructureDescriptor new];
            top.instanceCount = desc.maxInstances;
            top.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
            top.instanceDescriptorStride =
                sizeof(MTLIndirectAccelerationStructureInstanceDescriptor);
            accel.desc = top;
        } else {
            auto* bottom = [MTL4PrimitiveAccelerationStructureDescriptor new];
            bottom.geometryDescriptors = geometry;
            accel.desc = bottom;
        }
        const MTLAccelerationStructureSizes sizes =
            [device accelerationStructureSizesWithDescriptor:accel.desc];
        accel.scratchBytes = sizes.buildScratchBufferSize;
        accel.native = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
        if (!accel.native) {
            log(LogLevel::Error, "no memory for acceleration structure \"%s\"", desc.name);
            return Result::OutOfMemory;
        }
        accel.native.label = toString(desc.name);
        *out = accelStructs.add(accel);
        if (!*out) return Result::OutOfMemory;
        makeResident(accel.native);
    }
    return Result::Ok;
}

uint64_t MetalDevice::accelScratchBytes(AccelStructHandle handle) const {
    const MetalAccelStruct* accel = accelStructs.get(handle);
    return accel ? accel->scratchBytes : 0;
}

Result MetalDevice::pipelineStatus(PipelineHandle pipeline) {
    return pipelines.get(pipeline) ? Result::Ok : Result::InvalidArgument;
}

void MetalDevice::destroy(BufferHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalBuffer item;
    if (!buffers.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.allocations.push_back(item.buffer);
}

void MetalDevice::destroy(TextureHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalTexture item;
    if (!textures.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.allocations.push_back(item.texture);
}

void MetalDevice::destroy(TextureViewHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalTextureView item;
    if (views.remove(handle, &item)) frames_[frameSlot_].garbage.objects.push_back(item.view);
}

void MetalDevice::destroy(SamplerHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalSampler item;
    if (samplers.remove(handle, &item)) {
        frames_[frameSlot_].garbage.objects.push_back(item.sampler);
    }
}

void MetalDevice::destroy(BindGroupLayoutHandle handle) {
    MetalBindGroupLayout item;
    layouts.remove(handle, &item);
}

void MetalDevice::destroy(BindGroupHandle handle) {
    MetalBindGroup item;
    groups.remove(handle, &item);
}

void MetalDevice::destroy(PipelineHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalPipeline item;
    if (!pipelines.remove(handle, &item)) return;
    std::vector<id>& objects = frames_[frameSlot_].garbage.objects;
    if (item.compute) objects.push_back(item.compute);
    if (item.render) objects.push_back(item.render);
    if (item.depth) objects.push_back(item.depth);
}

void MetalDevice::destroy(TimestampHeapHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalTimestampHeap item;
    if (timestampHeaps.remove(handle, &item)) {
        frames_[frameSlot_].garbage.objects.push_back(item.heap);
        frames_[frameSlot_].garbage.allocations.push_back(item.filler);
    }
}

void MetalDevice::destroy(AccelStructHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    MetalAccelStruct item;
    if (accelStructs.remove(handle, &item)) {
        frames_[frameSlot_].garbage.allocations.push_back(item.native);
    }
}

BindlessIndex MetalDevice::bindlessIndex(TextureViewHandle handle, bool /*writable*/) {
    const MetalTextureView* view = views.get(handle);
    if (view) return {resourceId(view->view)};
    log(LogLevel::Error, "bindlessIndex() got a view that doesn't exist");
    return {};
}

BindlessIndex MetalDevice::bindlessIndex(SamplerHandle handle) {
    const MetalSampler* sampler = samplers.get(handle);
    if (sampler) return {resourceId(sampler->sampler)};
    log(LogLevel::Error, "bindlessIndex() got a sampler that doesn't exist");
    return {};
}

BindlessIndex MetalDevice::bindlessIndex(BufferHandle handle, uint32_t /*structStride*/,
                                         bool /*writable*/) {
    const MetalBuffer* buffer = buffers.get(handle);
    if (buffer) return {buffer->buffer.gpuAddress};
    log(LogLevel::Error, "bindlessIndex() got a buffer that doesn't exist");
    return {};
}

}
