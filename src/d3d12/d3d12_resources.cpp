#include <algorithm>
#include <cstring>
#include <iterator>

#include "d3d12/d3d12_internal.h"

namespace sameframe {

namespace {

D3D12_TEXTURE_ADDRESS_MODE toD3D12(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:
            return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        case AddressMode::MirrorRepeat:
            return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
        case AddressMode::ClampToEdge:
            return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    }
    return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
}

D3D12_FILTER_TYPE toD3D12(Filter filter) {
    return filter == Filter::Linear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
}

D3D12_CULL_MODE toD3D12(CullMode mode) {
    switch (mode) {
        case CullMode::None:
            return D3D12_CULL_MODE_NONE;
        case CullMode::Front:
            return D3D12_CULL_MODE_FRONT;
        case CullMode::Back:
            return D3D12_CULL_MODE_BACK;
    }
    return D3D12_CULL_MODE_NONE;
}

struct TopologyInfo {
    D3D12_PRIMITIVE_TOPOLOGY_TYPE type;
    D3D_PRIMITIVE_TOPOLOGY topology;
};

TopologyInfo toD3D12(Topology topology) {
    switch (topology) {
        case Topology::TriangleList:
            break;
        case Topology::TriangleStrip:
            return {D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP};
        case Topology::LineList:
            return {D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE, D3D_PRIMITIVE_TOPOLOGY_LINELIST};
        case Topology::PointList:
            return {D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT, D3D_PRIMITIVE_TOPOLOGY_POINTLIST};
    }
    return {D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST};
}

D3D12_RENDER_TARGET_BLEND_DESC blendState(BlendMode mode) {
    D3D12_RENDER_TARGET_BLEND_DESC state = {};
    state.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    if (mode == BlendMode::Opaque) return state;
    const bool additive = mode == BlendMode::Additive;
    state.BlendEnable = TRUE;
    state.BlendOp = D3D12_BLEND_OP_ADD;
    state.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    state.SrcBlend = mode == BlendMode::Alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_ONE;
    state.SrcBlendAlpha = D3D12_BLEND_ONE;
    state.DestBlend = additive ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
    state.DestBlendAlpha = additive ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
    return state;
}

D3D12_DESCRIPTOR_RANGE_TYPE rangeType(BindingType type) {
    switch (type) {
        case BindingType::UniformBuffer:
        case BindingType::UniformBufferDynamic:
            return D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        case BindingType::StorageBufferRead:
        case BindingType::SampledTexture:
        case BindingType::AccelStruct:
            return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        case BindingType::StorageBufferReadWrite:
        case BindingType::StorageTextureWrite:
        case BindingType::StorageTextureReadWrite:
            return D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        case BindingType::Sampler:
        case BindingType::ComparisonSampler:
            return D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    }
    return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
}

bool isDxil(const ShaderCode& shader) {
    return shader.code.count > 4 && std::memcmp(shader.code.data, "DXBC", 4) == 0;
}

D3D12_SHADER_BYTECODE bytecode(const ShaderCode& shader) {
    return {shader.code.data, shader.code.count};
}

// one entry of a pipeline state stream, which D3D12 wants padded
#pragma warning(push)
#pragma warning(disable : 4324)
template <D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type, typename T>
struct alignas(void*) Subobject {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type = Type;
    T value = {};
};

struct MeshPipelineStream {
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*> root;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS, D3D12_SHADER_BYTECODE> task;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS, D3D12_SHADER_BYTECODE> mesh;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE> fragment;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC> blend;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK, UINT> sampleMask;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC> raster;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC> depth;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY>
        colorFormats;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT> depthFormat;
    Subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC> samples;
};
#pragma warning(pop)

// everything but the task and mesh shaders is the same as for a vertex shader
HRESULT createMeshPipeline(ID3D12Device10* device, const RenderPipelineDesc& desc,
                           const D3D12_GRAPHICS_PIPELINE_STATE_DESC& info,
                           ID3D12PipelineState** out) {
    MeshPipelineStream stream;
    stream.root.value = info.pRootSignature;
    stream.task.value = bytecode(desc.task);
    stream.mesh.value = bytecode(desc.mesh);
    stream.fragment.value = info.PS;
    stream.blend.value = info.BlendState;
    stream.sampleMask.value = info.SampleMask;
    stream.raster.value = info.RasterizerState;
    stream.depth.value = info.DepthStencilState;
    stream.colorFormats.value.NumRenderTargets = info.NumRenderTargets;
    std::copy(std::begin(info.RTVFormats), std::end(info.RTVFormats),
              stream.colorFormats.value.RTFormats);
    stream.depthFormat.value = info.DSVFormat;
    stream.samples.value = info.SampleDesc;
    const D3D12_PIPELINE_STATE_STREAM_DESC streamDesc = {sizeof(stream), &stream};
    return device->CreatePipelineState(&streamDesc, IID_PPV_ARGS(out));
}

}

Result D3D12Device::createBuffer(const BufferDesc& desc, BufferHandle* out) {
    return allocateBuffer(desc, false, out);
}

Result D3D12Device::allocateBuffer(const BufferDesc& desc, bool cpuWrites, BufferHandle* out) {
    *out = {};
    if (desc.size == 0 || desc.usage == BufferUsage::None) {
        log(LogLevel::Error, "buffer \"%s\" needs a size and a usage", desc.name);
        return Result::InvalidArgument;
    }
    const bool readback = desc.memory == Memory::Readback;
    D3D12_RESOURCE_DESC1 info = {};
    info.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    // constant buffer views have to be a multiple of 256 bytes
    info.Width = (desc.size + kUniformAlignment - 1) / kUniformAlignment * kUniformAlignment;
    info.Height = 1;
    info.DepthOrArraySize = 1;
    info.MipLevels = 1;
    info.SampleDesc.Count = 1;
    info.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (hasAny(desc.usage, BufferUsage::Storage) && !cpuWrites && !readback) {
        info.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    D3D12MA::ALLOCATION_DESC memory = {};
    memory.HeapType = D3D12_HEAP_TYPE_DEFAULT;
    if (cpuWrites) memory.HeapType = D3D12_HEAP_TYPE_UPLOAD;
    if (readback) memory.HeapType = D3D12_HEAP_TYPE_READBACK;

    D3D12Buffer buffer;
    Result result = check(
        allocator_->CreateResource3(&memory, &info, D3D12_BARRIER_LAYOUT_UNDEFINED, nullptr, 0,
                                    nullptr, &buffer.allocation, IID_PPV_ARGS(&buffer.resource)),
        "buffer creation");
    if (result != Result::Ok) return result;
    if (cpuWrites || readback) {
        const D3D12_RANGE nothingRead = {0, 0};
        result = check(buffer.resource->Map(0, readback ? nullptr : &nothingRead, &buffer.mapped),
                       "Map");
    }
    if (result == Result::Ok) {
        buffer.address = buffer.resource->GetGPUVirtualAddress();
        buffer.size = desc.size;
        buffer.memory = desc.memory;
        setD3D12Name(buffer.resource, desc.name);
        *out = buffers.add(buffer);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    buffer.resource->Release();
    buffer.allocation->Release();
    return result;
}

Result D3D12Device::createTexture(const TextureDesc& desc, TextureHandle* out) {
    *out = {};
    const DXGI_FORMAT format = toDxgi(desc.format);
    const bool depth = isDepth(format);
    const bool badSamples = desc.sampleCount != 1 && desc.sampleCount != 4;
    if (format == DXGI_FORMAT_UNKNOWN || desc.usage == TextureUsage::None || badSamples) {
        log(LogLevel::Error, "texture \"%s\" needs a format, a usage and 1 or 4 samples",
            desc.name);
        return Result::InvalidArgument;
    }
    D3D12Texture texture;
    texture.format = desc.format;
    texture.size = desc.size;
    texture.is3D = desc.kind == TextureKind::Tex3D;
    texture.mipCount = desc.mipCount;
    texture.layerCount = texture.is3D ? 1 : desc.size.depthOrLayers;
    texture.sampleCount = desc.sampleCount;
    texture.usage = desc.usage;

    D3D12_RESOURCE_DESC1 info = {};
    info.Dimension =
        texture.is3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    info.Width = desc.size.width;
    info.Height = desc.size.height;
    info.DepthOrArraySize = static_cast<UINT16>(desc.size.depthOrLayers);
    info.MipLevels = static_cast<UINT16>(desc.mipCount);
    info.Format = format;
    info.SampleDesc.Count = desc.sampleCount;
    D3D12MA::ALLOCATION_DESC memory = {};
    memory.HeapType = D3D12_HEAP_TYPE_DEFAULT;
    if (hasAny(desc.usage, TextureUsage::Storage)) {
        info.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    D3D12_CLEAR_VALUE clear = {};
    clear.Format = format;
    const bool target = hasAny(desc.usage, TextureUsage::RenderTarget);
    if (target) {
        info.Flags |= depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
                            : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        memory.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;
    }
    // shaders can't read a depth format directly
    if (depth && hasAny(desc.usage, TextureUsage::Sampled)) info.Format = DXGI_FORMAT_R32_TYPELESS;

    const Result result =
        check(allocator_->CreateResource3(&memory, &info, D3D12_BARRIER_LAYOUT_UNDEFINED,
                                          target ? &clear : nullptr, 0, nullptr,
                                          &texture.allocation, IID_PPV_ARGS(&texture.resource)),
              "texture creation");
    if (result != Result::Ok) return result;
    setD3D12Name(texture.resource, desc.name);
    *out = textures.add(texture);
    if (*out) return Result::Ok;
    texture.resource->Release();
    texture.allocation->Release();
    return Result::OutOfMemory;
}

Result D3D12Device::createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) {
    *out = {};
    const D3D12Texture* texture = textures.get(desc.texture);
    if (!texture || desc.baseMip >= texture->mipCount) {
        log(LogLevel::Error, "createTextureView() needs a live texture and a mip inside it");
        return Result::InvalidArgument;
    }
    D3D12TextureView view;
    view.resource = texture->resource;
    view.kind = desc.kind;
    view.format = desc.format == Format::Unknown ? texture->format : desc.format;
    view.baseMip = desc.baseMip;
    view.mipCount = desc.mipCount == kRemaining ? texture->mipCount - desc.baseMip : desc.mipCount;
    view.baseLayer = desc.baseLayer;
    view.layerCount =
        desc.layerCount == kRemaining ? texture->layerCount - desc.baseLayer : desc.layerCount;
    if (desc.kind == TextureKind::Tex2D) view.layerCount = 1;
    view.sampleCount = texture->sampleCount;
    view.subresource = desc.baseMip + desc.baseLayer * texture->mipCount;
    view.width = std::max(1u, texture->size.width >> desc.baseMip);
    view.height = std::max(1u, texture->size.height >> desc.baseMip);

    const DXGI_FORMAT format = toDxgi(view.format);
    const bool target = hasAny(texture->usage, TextureUsage::RenderTarget);
    const bool msaa = view.sampleCount > 1;
    if (target && isDepth(format)) {
        D3D12_DEPTH_STENCIL_VIEW_DESC info = {};
        info.Format = format;
        info.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
        if (!msaa) {
            info.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
            info.Texture2DArray = {view.baseMip, view.baseLayer, view.layerCount};
        }
        view.dsv = dsvHeap.allocate(2);
        if (view.dsv == kNoIndex) return Result::OutOfMemory;
        device->CreateDepthStencilView(view.resource, &info, dsvHeap.cpu(view.dsv));
        info.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
        device->CreateDepthStencilView(view.resource, &info, dsvHeap.cpu(view.dsv + 1));
    } else if (target) {
        D3D12_RENDER_TARGET_VIEW_DESC info = {};
        info.Format = format;
        if (texture->is3D) {
            info.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
            info.Texture3D = {view.baseMip, view.baseLayer, 1};
        } else if (msaa) {
            info.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
        } else {
            info.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
            info.Texture2DArray = {view.baseMip, view.baseLayer, view.layerCount, 0};
        }
        view.rtv = rtvHeap.allocate(1);
        if (view.rtv == kNoIndex) return Result::OutOfMemory;
        device->CreateRenderTargetView(view.resource, &info, rtvHeap.cpu(view.rtv));
    }
    *out = views.add(view);
    if (*out) return Result::Ok;
    if (view.rtv != kNoIndex) rtvHeap.release(view.rtv, 1);
    if (view.dsv != kNoIndex) dsvHeap.release(view.dsv, 2);
    return Result::OutOfMemory;
}

Result D3D12Device::createSampler(const SamplerDesc& desc, SamplerHandle* out) {
    const D3D12_FILTER_REDUCTION_TYPE reduction = desc.comparison
                                                      ? D3D12_FILTER_REDUCTION_TYPE_COMPARISON
                                                      : D3D12_FILTER_REDUCTION_TYPE_STANDARD;
    D3D12Sampler sampler;
    D3D12_SAMPLER_DESC& info = sampler.desc;
    info.Filter = desc.maxAnisotropy > 1
                      ? D3D12_ENCODE_ANISOTROPIC_FILTER(reduction)
                      : D3D12_ENCODE_BASIC_FILTER(toD3D12(desc.minFilter), toD3D12(desc.magFilter),
                                                  toD3D12(desc.mipFilter), reduction);
    info.AddressU = toD3D12(desc.addressU);
    info.AddressV = toD3D12(desc.addressV);
    info.AddressW = toD3D12(desc.addressW);
    info.MaxAnisotropy = std::clamp(desc.maxAnisotropy, 1u, 16u);
    info.ComparisonFunc =
        desc.comparison ? sameframe::toD3D12(desc.compare) : D3D12_COMPARISON_FUNC_NONE;
    info.MaxLOD = D3D12_FLOAT32_MAX;
    *out = samplers.add(sampler);
    return *out ? Result::Ok : Result::OutOfMemory;
}

Result D3D12Device::createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                          BindGroupLayoutHandle* out) {
    *out = {};
    D3D12BindGroupLayout layout;
    layout.space = desc.nativeSpace;
    for (const BindGroupLayoutEntry& entry : desc.entries) {
        if (entry.type == BindingType::AccelStruct && !hasAny(caps_.features, Feature::RayQuery)) {
            log(LogLevel::Error, "bind group layout \"%s\" needs Feature::RayQuery", desc.name);
            return Result::Unsupported;
        }
        layout.entries.push_back(entry);
        if (entry.type == BindingType::UniformBufferDynamic) {
            ++layout.dynamicCount;
        } else if (isSampler(entry.type)) {
            ++layout.samplerCount;
        } else {
            ++layout.resourceCount;
        }
    }
    std::sort(layout.entries.begin(), layout.entries.end(),
              [](const auto& a, const auto& b) { return a.slot < b.slot; });
    *out = layouts.add(layout);
    return *out ? Result::Ok : Result::OutOfMemory;
}

bool D3D12Device::writeTexture(const D3D12TextureView& view, bool writable,
                               D3D12_CPU_DESCRIPTOR_HANDLE target) {
    // D3D12 has no 2D view of a later layer
    if (view.kind == TextureKind::Tex2D && view.baseLayer > 0) return false;
    DXGI_FORMAT format = toDxgi(view.format);
    if (isDepth(format)) format = DXGI_FORMAT_R32_FLOAT;
    if (writable) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC info = {};
        info.Format = format;
        if (view.kind == TextureKind::Tex2D) {
            info.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            info.Texture2D = {view.baseMip, 0};
        } else if (view.kind == TextureKind::Tex3D) {
            info.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            info.Texture3D = {view.baseMip, 0, UINT32_MAX};
        } else {
            info.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            info.Texture2DArray = {view.baseMip, view.baseLayer, view.layerCount, 0};
        }
        device->CreateUnorderedAccessView(view.resource, nullptr, &info, target);
        return true;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC info = {};
    info.Format = format;
    info.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    switch (view.kind) {
        case TextureKind::Tex2D:
            info.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
            if (view.sampleCount > 1) break;
            info.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            info.Texture2D = {view.baseMip, view.mipCount, 0, 0.0f};
            break;
        case TextureKind::Tex2DArray:
            info.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            info.Texture2DArray = {view.baseMip, view.mipCount, view.baseLayer, view.layerCount, 0,
                                   0.0f};
            break;
        case TextureKind::TexCube:
            info.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
            info.TextureCubeArray = {view.baseMip, view.mipCount, view.baseLayer, 1, 0.0f};
            if (view.baseLayer > 0) break;
            info.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            info.TextureCube = {view.baseMip, view.mipCount, 0.0f};
            break;
        case TextureKind::Tex3D:
            info.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            info.Texture3D = {view.baseMip, view.mipCount, 0.0f};
            break;
    }
    device->CreateShaderResourceView(view.resource, &info, target);
    return true;
}

bool D3D12Device::writeDescriptor(const BindGroupLayoutEntry& slot, const BindGroupEntry& entry,
                                  D3D12_CPU_DESCRIPTOR_HANDLE target) {
    if (isSampler(slot.type)) {
        const D3D12Sampler* sampler = samplers.get(entry.sampler);
        if (sampler) device->CreateSampler(&sampler->desc, target);
        return sampler != nullptr;
    }
    if (slot.type == BindingType::AccelStruct) {
        const D3D12AccelStruct* accel = accelStructs.get(entry.accelStruct);
        if (!accel || accel->maxInstances == 0) return false;
        D3D12_SHADER_RESOURCE_VIEW_DESC info = {};
        info.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
        info.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        info.RaytracingAccelerationStructure.Location = accel->address;
        device->CreateShaderResourceView(nullptr, &info, target);
        return true;
    }
    const bool writable = rangeType(slot.type) == D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    const bool isBuffer = slot.type == BindingType::UniformBuffer ||
                          slot.type == BindingType::StorageBufferRead ||
                          slot.type == BindingType::StorageBufferReadWrite;
    if (!isBuffer) {
        const D3D12TextureView* view = views.get(entry.texture);
        return view && writeTexture(*view, writable, target);
    }

    const D3D12Buffer* buffer = buffers.get(entry.buffer);
    if (!buffer || entry.offset >= buffer->size) return false;
    const uint64_t size = entry.size == kRemaining ? buffer->size - entry.offset : entry.size;
    if (slot.type == BindingType::UniformBuffer) {
        D3D12_CONSTANT_BUFFER_VIEW_DESC info = {};
        info.BufferLocation = buffer->address + entry.offset;
        info.SizeInBytes = static_cast<UINT>((size + kUniformAlignment - 1) / kUniformAlignment *
                                             kUniformAlignment);
        device->CreateConstantBufferView(&info, target);
        return entry.offset % kUniformAlignment == 0;
    }
    const uint32_t stride = slot.structStride;
    const uint32_t element = stride == 0 ? 4 : stride;
    if (entry.offset % (stride == 0 ? 16 : stride) != 0) return false;
    const DXGI_FORMAT format = stride == 0 ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
    if (writable) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC info = {};
        info.Format = format;
        info.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        info.Buffer.FirstElement = entry.offset / element;
        info.Buffer.NumElements = static_cast<UINT>(size / element);
        info.Buffer.StructureByteStride = stride;
        info.Buffer.Flags = stride == 0 ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE;
        device->CreateUnorderedAccessView(buffer->resource, nullptr, &info, target);
        return true;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC info = {};
    info.Format = format;
    info.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    info.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    info.Buffer.FirstElement = entry.offset / element;
    info.Buffer.NumElements = static_cast<UINT>(size / element);
    info.Buffer.StructureByteStride = stride;
    info.Buffer.Flags = stride == 0 ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE;
    device->CreateShaderResourceView(buffer->resource, &info, target);
    return true;
}

Result D3D12Device::createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) {
    *out = {};
    const D3D12BindGroupLayout* layout = layouts.get(desc.layout);
    if (!layout || layout->entries.size() != desc.entries.count) {
        log(LogLevel::Error, "bind group \"%s\" doesn't match its layout", desc.name);
        return Result::InvalidArgument;
    }
    D3D12BindGroup group;
    group.resourceCount = layout->resourceCount;
    group.samplerCount = layout->samplerCount;
    group.firstResource = resourceHeap.allocate(group.resourceCount);
    group.firstSampler = samplerHeap.allocate(group.samplerCount);
    Result result = Result::Ok;
    if (group.firstResource == kNoIndex || group.firstSampler == kNoIndex) {
        log(LogLevel::Error, "no descriptors left for bind group \"%s\"", desc.name);
        result = Result::OutOfMemory;
    }

    uint32_t nextResource = group.firstResource;
    uint32_t nextSampler = group.firstSampler;
    for (const BindGroupLayoutEntry& slot : layout->entries) {
        if (result != Result::Ok) break;
        const auto* entry = std::find_if(desc.entries.begin(), desc.entries.end(),
                                         [&](const auto& item) { return item.slot == slot.slot; });
        bool valid = entry != desc.entries.end();
        if (valid && slot.type == BindingType::UniformBufferDynamic) {
            const D3D12Buffer* buffer = buffers.get(entry->buffer);
            // the same rule as Vulkan, where a dynamic range needs a size
            valid = buffer && entry->size != kRemaining;
            if (valid) group.dynamicBuffers.push_back(buffer->address + entry->offset);
        } else if (valid) {
            const D3D12_CPU_DESCRIPTOR_HANDLE target = isSampler(slot.type)
                                                           ? samplerHeap.cpu(nextSampler++)
                                                           : resourceHeap.cpu(nextResource++);
            valid = writeDescriptor(slot, *entry, target);
        }
        if (!valid) {
            log(LogLevel::Error, "bind group \"%s\" has a bad entry for slot %u", desc.name,
                slot.slot);
            result = Result::InvalidArgument;
        }
    }
    if (result == Result::Ok) {
        *out = groups.add(group);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    resourceHeap.release(group.firstResource, group.resourceCount);
    samplerHeap.release(group.firstSampler, group.samplerCount);
    return result;
}

Result D3D12Device::createRootSignature(const PipelineLayout& desc, bool compute,
                                        D3D12Pipeline* pipeline) {
    if (desc.groups.count > kMaxBindGroups || desc.pushConstantBytes > kMaxPushConstantBytes ||
        desc.pushConstantBytes % 4 != 0) {
        log(LogLevel::Error, "pipeline has too many bind groups or a bad push constant size");
        return Result::InvalidArgument;
    }
    if (desc.bindless && !hasAny(caps_.features, Feature::Bindless)) {
        log(LogLevel::Error, "a bindless pipeline needs Feature::Bindless");
        return Result::Unsupported;
    }
    std::vector<D3D12_ROOT_PARAMETER1> parameters;
    std::vector<D3D12_DESCRIPTOR_RANGE1> ranges[kMaxBindGroups][2];
    for (size_t i = 0; i < desc.groups.count; ++i) {
        const D3D12BindGroupLayout* layout = layouts.get(desc.groups[i]);
        if (!layout) {
            log(LogLevel::Error, "pipeline bind group layout %zu doesn't exist", i);
            return Result::InvalidArgument;
        }
        RootGroup& root = pipeline->groups[i];
        root.dynamicCount = layout->dynamicCount;
        for (const BindGroupLayoutEntry& entry : layout->entries) {
            if (entry.type == BindingType::UniformBufferDynamic) {
                if (root.firstDynamic == kNoIndex) {
                    root.firstDynamic = static_cast<uint32_t>(parameters.size());
                }
                D3D12_ROOT_PARAMETER1 parameter = {};
                parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                parameter.Descriptor.ShaderRegister = entry.nativeSlot;
                parameter.Descriptor.RegisterSpace = layout->space;
                parameters.push_back(parameter);
                continue;
            }
            const bool sampler = isSampler(entry.type);
            D3D12_DESCRIPTOR_RANGE1 range = {};
            range.RangeType = rangeType(entry.type);
            range.NumDescriptors = 1;
            range.BaseShaderRegister = entry.nativeSlot;
            range.RegisterSpace = layout->space;
            // the bind group never changes, but what its buffers hold can
            range.Flags = sampler ? D3D12_DESCRIPTOR_RANGE_FLAG_NONE
                                  : D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
            range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            ranges[i][sampler ? 1 : 0].push_back(range);
        }
        for (int kind = 0; kind < 2; ++kind) {
            const std::vector<D3D12_DESCRIPTOR_RANGE1>& list = ranges[i][kind];
            if (list.empty()) continue;
            (kind == 1 ? root.samplers : root.resources) = static_cast<uint32_t>(parameters.size());
            D3D12_ROOT_PARAMETER1 parameter = {};
            parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameter.DescriptorTable = {static_cast<UINT>(list.size()), list.data()};
            parameters.push_back(parameter);
        }
    }
    pipeline->groupCount = static_cast<uint32_t>(desc.groups.count);
    pipeline->pushConstantBytes = desc.pushConstantBytes;
    if (desc.pushConstantBytes > 0) {
        pipeline->pushConstants = static_cast<uint32_t>(parameters.size());
        D3D12_ROOT_PARAMETER1 parameter = {};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameter.Constants.ShaderRegister = desc.pushConstantNativeSlot;
        parameter.Constants.Num32BitValues = desc.pushConstantBytes / 4;
        parameters.push_back(parameter);
    }

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC info = {};
    info.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    info.Desc_1_1.NumParameters = static_cast<UINT>(parameters.size());
    info.Desc_1_1.pParameters = parameters.data();
    info.Desc_1_1.Flags = compute ? D3D12_ROOT_SIGNATURE_FLAG_NONE
                                  : D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    if (desc.bindless) {
        info.Desc_1_1.Flags |= D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
                               D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;
    }
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> errors;
    const HRESULT serialised = D3D12SerializeVersionedRootSignature(&info, &blob, &errors);
    if (FAILED(serialised) && errors) {
        log(LogLevel::Error, "%s", static_cast<const char*>(errors->GetBufferPointer()));
    }
    const Result result = check(serialised, "D3D12SerializeVersionedRootSignature");
    if (result != Result::Ok) return result;
    return check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                             IID_PPV_ARGS(&pipeline->root)),
                 "CreateRootSignature");
}

Result D3D12Device::addPipeline(D3D12Pipeline& pipeline, HRESULT created, const char* name,
                                PipelineHandle* out) {
    Result result = check(created, "pipeline creation");
    if (result == Result::Ok) {
        setD3D12Name(pipeline.state, name);
        *out = pipelines.add(pipeline);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    if (pipeline.state) pipeline.state->Release();
    pipeline.root->Release();
    return result;
}

Result D3D12Device::createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    if (!isDxil(desc.shader)) {
        log(LogLevel::Error, "shader \"%s\" isn't DXIL", desc.shader.entryPoint);
        return Result::InvalidArgument;
    }
    D3D12Pipeline pipeline;
    pipeline.compute = true;
    const Result result = createRootSignature(desc.layout, true, &pipeline);
    if (result != Result::Ok) return result;
    D3D12_COMPUTE_PIPELINE_STATE_DESC info = {};
    info.pRootSignature = pipeline.root;
    info.CS = bytecode(desc.shader);
    const HRESULT created =
        device->CreateComputePipelineState(&info, IID_PPV_ARGS(&pipeline.state));
    return addPipeline(pipeline, created, desc.name, out);
}

Result D3D12Device::createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    if (desc.colorTargets.count > kMaxColorTargets ||
        desc.vertexBuffers.count > kMaxVertexBuffers) {
        log(LogLevel::Error, "pipeline \"%s\" has too many colour targets or vertex buffers",
            desc.name);
        return Result::InvalidArgument;
    }
    const bool hasMesh = desc.mesh.code.count > 0;
    if (hasMesh && !hasAny(caps_.features, Feature::MeshShader)) {
        log(LogLevel::Error, "pipeline \"%s\" needs Feature::MeshShader", desc.name);
        return Result::Unsupported;
    }
    const bool hasTask = desc.task.code.count > 0;
    const bool hasFragment = desc.fragment.code.count > 0;
    if (!isDxil(hasMesh ? desc.mesh : desc.vertex) || (hasTask && !isDxil(desc.task)) ||
        (hasFragment && !isDxil(desc.fragment))) {
        log(LogLevel::Error, "pipeline \"%s\" has a shader that isn't DXIL", desc.name);
        return Result::InvalidArgument;
    }
    std::vector<D3D12_INPUT_ELEMENT_DESC> elements;
    for (const VertexAttribute& item : desc.vertexAttributes) {
        if (item.bufferSlot >= desc.vertexBuffers.count) {
            log(LogLevel::Error, "pipeline \"%s\" reads a vertex buffer it doesn't have",
                desc.name);
            return Result::InvalidArgument;
        }
        const bool perInstance = desc.vertexBuffers[item.bufferSlot].perInstance;
        D3D12_INPUT_ELEMENT_DESC element = {};
        element.SemanticName = item.semantic;
        element.SemanticIndex = item.semanticIndex;
        element.Format = toDxgi(item.format);
        element.InputSlot = item.bufferSlot;
        element.AlignedByteOffset = item.offset;
        element.InputSlotClass = perInstance ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
                                             : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        element.InstanceDataStepRate = perInstance ? 1 : 0;
        elements.push_back(element);
    }

    D3D12Pipeline pipeline;
    const TopologyInfo topology = toD3D12(desc.topology);
    pipeline.topology = topology.topology;
    pipeline.mesh = hasMesh;
    pipeline.vertexBufferCount = static_cast<uint32_t>(desc.vertexBuffers.count);
    for (size_t i = 0; i < desc.vertexBuffers.count; ++i) {
        pipeline.strides[i] = desc.vertexBuffers[i].stride;
    }
    const Result result = createRootSignature(desc.layout, false, &pipeline);
    if (result != Result::Ok) return result;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC info = {};
    info.pRootSignature = pipeline.root;
    info.VS = bytecode(desc.vertex);
    if (hasFragment) info.PS = bytecode(desc.fragment);
    info.BlendState.IndependentBlendEnable = TRUE;
    for (size_t i = 0; i < desc.colorTargets.count; ++i) {
        info.BlendState.RenderTarget[i] = blendState(desc.colorTargets[i].blend);
        info.RTVFormats[i] = toDxgi(desc.colorTargets[i].format);
    }
    info.NumRenderTargets = static_cast<UINT>(desc.colorTargets.count);
    info.SampleMask = UINT_MAX;
    info.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    info.RasterizerState.CullMode = toD3D12(desc.cull);
    info.RasterizerState.FrontCounterClockwise = desc.frontCounterClockwise ? TRUE : FALSE;
    info.RasterizerState.DepthClipEnable = TRUE;
    info.RasterizerState.MultisampleEnable = desc.sampleCount > 1 ? TRUE : FALSE;
    const bool hasDepth = desc.depthFormat != Format::Unknown;
    info.DepthStencilState.DepthEnable = hasDepth ? TRUE : FALSE;
    info.DepthStencilState.DepthWriteMask =
        hasDepth && desc.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    info.DepthStencilState.DepthFunc = sameframe::toD3D12(desc.depthCompare);
    info.DSVFormat = toDxgi(desc.depthFormat);
    info.InputLayout = {elements.data(), static_cast<UINT>(elements.size())};
    info.PrimitiveTopologyType = topology.type;
    if (desc.topology == Topology::TriangleStrip) {
        info.IBStripCutValue = desc.stripIndexType == IndexType::Uint16
                                   ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF
                                   : D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
    }
    info.SampleDesc.Count = desc.sampleCount;
    const HRESULT created =
        hasMesh ? createMeshPipeline(device.Get(), desc, info, &pipeline.state)
                : device->CreateGraphicsPipelineState(&info, IID_PPV_ARGS(&pipeline.state));
    return addPipeline(pipeline, created, desc.name, out);
}

Result D3D12Device::createTimestampHeap(uint32_t count, TimestampHeapHandle* out) {
    *out = {};
    D3D12TimestampHeap heap;
    heap.count = count;
    D3D12_QUERY_HEAP_DESC info = {};
    info.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    info.Count = count;
    Result result =
        check(device->CreateQueryHeap(&info, IID_PPV_ARGS(&heap.queries)), "CreateQueryHeap");
    if (result != Result::Ok) return result;

    BufferDesc results;
    results.name = "timestamps";
    results.size = uint64_t{count} * sizeof(uint64_t);
    results.usage = BufferUsage::CopyDst;
    results.memory = Memory::Readback;
    BufferHandle handle;
    result = allocateBuffer(results, false, &handle);
    if (result == Result::Ok) {
        D3D12Buffer buffer;
        buffers.remove(handle, &buffer);
        heap.results = buffer.resource;
        heap.allocation = buffer.allocation;
        heap.mapped = static_cast<const uint64_t*>(buffer.mapped);
        *out = timestampHeaps.add(heap);
        if (*out) return Result::Ok;
        heap.results->Release();
        heap.allocation->Release();
        result = Result::OutOfMemory;
    }
    heap.queries->Release();
    return result;
}

bool D3D12Device::addGeometry(const AccelGeometry& item, D3D12AccelStruct* accel) const {
    const D3D12Buffer* vertices = buffers.get(item.vertices);
    const D3D12Buffer* indices = buffers.get(item.indices);
    if (!vertices || !indices || item.vertexCount == 0 || item.indexCount == 0) return false;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry = {};
    geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geometry.Flags =
        item.opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
    geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    geometry.Triangles.VertexCount = item.vertexCount;
    geometry.Triangles.VertexBuffer = {vertices->address + item.vertexOffset, item.vertexStride};
    geometry.Triangles.IndexFormat =
        item.indexType == IndexType::Uint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
    geometry.Triangles.IndexCount = item.indexCount / 3 * 3;
    geometry.Triangles.IndexBuffer = indices->address + item.indexOffset;
    accel->geometry.push_back(geometry);
    return true;
}

Result D3D12Device::createAccelStruct(const AccelStructDesc& desc, AccelStructHandle* out) {
    *out = {};
    if (!hasAny(caps_.features, Feature::RayQuery)) {
        log(LogLevel::Error, "createAccelStruct() needs Feature::RayQuery");
        return Result::Unsupported;
    }
    D3D12AccelStruct accel;
    accel.maxInstances = desc.maxInstances;
    bool valid = (desc.geometry.count > 0) != (desc.maxInstances > 0);
    for (const AccelGeometry& item : desc.geometry) valid = valid && addGeometry(item, &accel);
    if (!valid) {
        log(LogLevel::Error, "acceleration structure \"%s\" needs either geometry or instances",
            desc.name);
        return Result::InvalidArgument;
    }
    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = accelInputs(accel);
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
    device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
    accel.scratchBytes = sizes.ScratchDataSizeInBytes;

    D3D12_RESOURCE_DESC1 info = {};
    info.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    info.Width = sizes.ResultDataMaxSizeInBytes;
    info.Height = 1;
    info.DepthOrArraySize = 1;
    info.MipLevels = 1;
    info.SampleDesc.Count = 1;
    info.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    info.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS |
                 D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE;
    D3D12MA::ALLOCATION_DESC memory = {};
    memory.HeapType = D3D12_HEAP_TYPE_DEFAULT;
    const Result result = check(
        allocator_->CreateResource3(&memory, &info, D3D12_BARRIER_LAYOUT_UNDEFINED, nullptr, 0,
                                    nullptr, &accel.allocation, IID_PPV_ARGS(&accel.resource)),
        "acceleration structure creation");
    if (result != Result::Ok) return result;
    accel.address = accel.resource->GetGPUVirtualAddress();
    setD3D12Name(accel.resource, desc.name);
    *out = accelStructs.add(accel);
    if (*out) return Result::Ok;
    accel.resource->Release();
    accel.allocation->Release();
    return Result::OutOfMemory;
}

uint64_t D3D12Device::accelScratchBytes(AccelStructHandle handle) const {
    const D3D12AccelStruct* accel = accelStructs.get(handle);
    return accel ? accel->scratchBytes : 0;
}

Result D3D12Device::pipelineStatus(PipelineHandle pipeline) {
    return pipelines.get(pipeline) ? Result::Ok : Result::InvalidArgument;
}

void D3D12Device::destroy(BufferHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12Buffer item;
    if (!buffers.remove(handle, &item)) return;
    for (const D3D12BindlessBuffer& bindless : item.bindless) {
        frames_[frameSlot_].garbage.add(resourceHeap, bindless.index, 1);
    }
    frames_[frameSlot_].garbage.add(item.resource);
    frames_[frameSlot_].garbage.add(item.allocation);
}

void D3D12Device::destroy(TextureHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12Texture item;
    if (!textures.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(item.resource);
    frames_[frameSlot_].garbage.add(item.allocation);
}

void D3D12Device::destroy(TextureViewHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12TextureView item;
    if (!views.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(rtvHeap, item.rtv, 1);
    frames_[frameSlot_].garbage.add(dsvHeap, item.dsv, 2);
    frames_[frameSlot_].garbage.add(resourceHeap, item.bindlessRead, 1);
    frames_[frameSlot_].garbage.add(resourceHeap, item.bindlessWrite, 1);
}

void D3D12Device::destroy(SamplerHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12Sampler item;
    if (!samplers.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(samplerHeap, item.bindless, 1);
}

void D3D12Device::destroy(BindGroupLayoutHandle handle) {
    D3D12BindGroupLayout item;
    layouts.remove(handle, &item);
}

void D3D12Device::destroy(BindGroupHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12BindGroup item;
    if (!groups.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(resourceHeap, item.firstResource, item.resourceCount);
    frames_[frameSlot_].garbage.add(samplerHeap, item.firstSampler, item.samplerCount);
}

void D3D12Device::destroy(PipelineHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12Pipeline item;
    if (!pipelines.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(item.state);
    frames_[frameSlot_].garbage.add(item.root);
}

void D3D12Device::destroy(TimestampHeapHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12TimestampHeap item;
    if (!timestampHeaps.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(item.queries);
    frames_[frameSlot_].garbage.add(item.results);
    frames_[frameSlot_].garbage.add(item.allocation);
}

void D3D12Device::destroy(AccelStructHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    D3D12AccelStruct item;
    if (!accelStructs.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.add(item.resource);
    frames_[frameSlot_].garbage.add(item.allocation);
}

BindlessIndex D3D12Device::addBindless(const BindGroupLayoutEntry& slot,
                                       const BindGroupEntry& entry) {
    if (!hasAny(caps_.features, Feature::Bindless)) {
        log(LogLevel::Error, "bindlessIndex() needs Feature::Bindless");
        return {};
    }
    DescriptorHeap& heap = isSampler(slot.type) ? samplerHeap : resourceHeap;
    const uint32_t index = heap.allocateBindless();
    if (index == kNoIndex) {
        log(LogLevel::Error, "no descriptors left for bindlessIndex()");
        return {};
    }
    if (writeDescriptor(slot, entry, heap.cpu(index))) return {index};
    log(LogLevel::Error, "bindlessIndex() got a view that shaders can't use");
    heap.release(index, 1);
    return {};
}

BindlessIndex D3D12Device::bindlessIndex(TextureViewHandle handle, bool writable) {
    D3D12TextureView* view = views.get(handle);
    if (!view) {
        log(LogLevel::Error, "bindlessIndex() got a view that doesn't exist");
        return {};
    }
    uint32_t& known = writable ? view->bindlessWrite : view->bindlessRead;
    if (known != kNoIndex) return {known};
    BindGroupLayoutEntry slot;
    slot.type = writable ? BindingType::StorageTextureReadWrite : BindingType::SampledTexture;
    BindGroupEntry entry;
    entry.texture = handle;
    const BindlessIndex index = addBindless(slot, entry);
    if (index) known = static_cast<uint32_t>(index.value);
    return index;
}

BindlessIndex D3D12Device::bindlessIndex(SamplerHandle handle) {
    D3D12Sampler* sampler = samplers.get(handle);
    if (!sampler) {
        log(LogLevel::Error, "bindlessIndex() got a sampler that doesn't exist");
        return {};
    }
    if (sampler->bindless != kNoIndex) return {sampler->bindless};
    BindGroupLayoutEntry slot;
    slot.type = BindingType::Sampler;
    BindGroupEntry entry;
    entry.sampler = handle;
    const BindlessIndex index = addBindless(slot, entry);
    if (index) sampler->bindless = static_cast<uint32_t>(index.value);
    return index;
}

BindlessIndex D3D12Device::bindlessIndex(BufferHandle handle, uint32_t structStride,
                                         bool writable) {
    D3D12Buffer* buffer = buffers.get(handle);
    if (!buffer) {
        log(LogLevel::Error, "bindlessIndex() got a buffer that doesn't exist");
        return {};
    }
    for (const D3D12BindlessBuffer& known : buffer->bindless) {
        if (known.structStride == structStride && known.writable == writable) return {known.index};
    }
    BindGroupLayoutEntry slot;
    slot.type = writable ? BindingType::StorageBufferReadWrite : BindingType::StorageBufferRead;
    slot.structStride = structStride;
    BindGroupEntry entry;
    entry.buffer = handle;
    const BindlessIndex index = addBindless(slot, entry);
    if (index) {
        buffer->bindless.push_back({structStride, writable, static_cast<uint32_t>(index.value)});
    }
    return index;
}

}
