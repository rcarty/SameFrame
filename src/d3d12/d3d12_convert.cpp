#include "d3d12/d3d12_internal.h"

namespace sameframe {

DXGI_FORMAT toDxgi(Format format) {
    switch (format) {
        case Format::Unknown:
            return DXGI_FORMAT_UNKNOWN;
        case Format::R8Unorm:
            return DXGI_FORMAT_R8_UNORM;
        case Format::RG8Unorm:
            return DXGI_FORMAT_R8G8_UNORM;
        case Format::RGBA8Unorm:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case Format::RGBA8UnormSrgb:
            return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case Format::BGRA8Unorm:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case Format::BGRA8UnormSrgb:
            return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case Format::RGB10A2Unorm:
            return DXGI_FORMAT_R10G10B10A2_UNORM;
        case Format::RG11B10Float:
            return DXGI_FORMAT_R11G11B10_FLOAT;
        case Format::R16Float:
            return DXGI_FORMAT_R16_FLOAT;
        case Format::RG16Float:
            return DXGI_FORMAT_R16G16_FLOAT;
        case Format::RGBA16Float:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case Format::R32Uint:
            return DXGI_FORMAT_R32_UINT;
        case Format::R32Float:
            return DXGI_FORMAT_R32_FLOAT;
        case Format::RG32Uint:
            return DXGI_FORMAT_R32G32_UINT;
        case Format::RG32Float:
            return DXGI_FORMAT_R32G32_FLOAT;
        case Format::RGB32Float:
            return DXGI_FORMAT_R32G32B32_FLOAT;
        case Format::RGBA32Uint:
            return DXGI_FORMAT_R32G32B32A32_UINT;
        case Format::RGBA32Float:
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case Format::Depth32Float:
            return DXGI_FORMAT_D32_FLOAT;
    }
    return DXGI_FORMAT_UNKNOWN;
}

bool isDepth(DXGI_FORMAT format) { return format == DXGI_FORMAT_D32_FLOAT; }

uint32_t dxgiTexelBytes(Format format) {
    switch (format) {
        case Format::Unknown:
            return 0;
        case Format::R8Unorm:
            return 1;
        case Format::RG8Unorm:
        case Format::R16Float:
            return 2;
        case Format::RGBA16Float:
        case Format::RG32Uint:
        case Format::RG32Float:
            return 8;
        case Format::RGB32Float:
            return 12;
        case Format::RGBA32Uint:
        case Format::RGBA32Float:
            return 16;
        default:
            return 4;
    }
}

namespace {

constexpr D3D12_BARRIER_SYNC kGraphicsSync =
    D3D12_BARRIER_SYNC_VERTEX_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING;

struct Row {
    Access bit;
    D3D12AccessInfo info;
};

constexpr Row kRows[] = {
    {Access::CopyRead,
     {D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COPY_SOURCE}},
    {Access::CopyWrite,
     {D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_COPY_DEST}},
    {Access::IndirectRead,
     {D3D12_BARRIER_SYNC_EXECUTE_INDIRECT, D3D12_BARRIER_ACCESS_INDIRECT_ARGUMENT,
      D3D12_BARRIER_LAYOUT_UNDEFINED}},
    {Access::VertexRead,
     {D3D12_BARRIER_SYNC_VERTEX_SHADING, D3D12_BARRIER_ACCESS_VERTEX_BUFFER,
      D3D12_BARRIER_LAYOUT_UNDEFINED}},
    {Access::IndexRead,
     {D3D12_BARRIER_SYNC_INDEX_INPUT, D3D12_BARRIER_ACCESS_INDEX_BUFFER,
      D3D12_BARRIER_LAYOUT_UNDEFINED}},
    {Access::ComputeRead,
     {D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
      D3D12_BARRIER_LAYOUT_SHADER_RESOURCE}},
    {Access::ComputeWrite,
     {D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
      D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS}},
    {Access::GraphicsRead,
     {kGraphicsSync, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE}},
    {Access::GraphicsWrite,
     {kGraphicsSync, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS}},
    {Access::ColorTarget,
     {D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_RENDER_TARGET,
      D3D12_BARRIER_LAYOUT_RENDER_TARGET}},
    {Access::DepthRead,
     {D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ,
      D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ}},
    {Access::DepthWrite,
     {D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
      D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE}},
    {Access::AccelInput,
     {D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
      D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNDEFINED}},
};

D3D12AccessInfo combine(Access access) {
    D3D12AccessInfo result;
    for (const Row& row : kRows) {
        if (!hasAny(access, row.bit)) continue;
        // this layout covers every mix of reads
        const bool mixed =
            result.sync != D3D12_BARRIER_SYNC_NONE && result.layout != row.info.layout;
        result.layout = mixed ? D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_GENERIC_READ : row.info.layout;
        result.sync |= row.info.sync;
        result.access |= row.info.access;
    }
    return result;
}

}

D3D12AccessInfo bufferAccess(Access access) {
    D3D12AccessInfo result = combine(access);
    if (result.sync == D3D12_BARRIER_SYNC_NONE) result.sync = D3D12_BARRIER_SYNC_ALL;
    if (hasAny(access, Access::ComputeRead | Access::GraphicsRead)) {
        result.access |= D3D12_BARRIER_ACCESS_CONSTANT_BUFFER;
    }
    return result;
}

D3D12AccessInfo textureAccess(Access access, bool before) {
    if (access == Access::Present) {
        // waits for the swapchain on the way in, and has nothing to wait for on the way out
        const D3D12_BARRIER_SYNC sync = before ? D3D12_BARRIER_SYNC_ALL : D3D12_BARRIER_SYNC_NONE;
        return {sync, D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_LAYOUT_PRESENT};
    }
    const D3D12AccessInfo result = combine(access);
    if (result.sync != D3D12_BARRIER_SYNC_NONE) return result;
    const D3D12_BARRIER_SYNC sync = before ? D3D12_BARRIER_SYNC_ALL : D3D12_BARRIER_SYNC_NONE;
    return {sync, D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_LAYOUT_UNDEFINED};
}

D3D12_COMPARISON_FUNC toD3D12(CompareOp op) {
    switch (op) {
        case CompareOp::Never:
            return D3D12_COMPARISON_FUNC_NEVER;
        case CompareOp::Less:
            return D3D12_COMPARISON_FUNC_LESS;
        case CompareOp::Equal:
            return D3D12_COMPARISON_FUNC_EQUAL;
        case CompareOp::LessEqual:
            return D3D12_COMPARISON_FUNC_LESS_EQUAL;
        case CompareOp::Greater:
            return D3D12_COMPARISON_FUNC_GREATER;
        case CompareOp::NotEqual:
            return D3D12_COMPARISON_FUNC_NOT_EQUAL;
        case CompareOp::GreaterEqual:
            return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        case CompareOp::Always:
            return D3D12_COMPARISON_FUNC_ALWAYS;
    }
    return D3D12_COMPARISON_FUNC_ALWAYS;
}

bool isSampler(BindingType type) {
    return type == BindingType::Sampler || type == BindingType::ComparisonSampler;
}

// without the instances, which are only known when it's built
D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS accelInputs(const D3D12AccelStruct& accel) {
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = {};
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    if (accel.maxInstances > 0) {
        inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        inputs.NumDescs = accel.maxInstances;
    } else {
        inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        inputs.NumDescs = static_cast<UINT>(accel.geometry.size());
        inputs.pGeometryDescs = accel.geometry.data();
    }
    return inputs;
}

Result hresultToResult(HRESULT result) {
    if (SUCCEEDED(result)) return Result::Ok;
    switch (result) {
        case E_OUTOFMEMORY:
            return Result::OutOfMemory;
        case DXGI_ERROR_DEVICE_REMOVED:
        case DXGI_ERROR_DEVICE_RESET:
        case DXGI_ERROR_DEVICE_HUNG:
        case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
            return Result::DeviceLost;
        case DXGI_ERROR_UNSUPPORTED:
        case E_NOINTERFACE:
        case E_NOTIMPL:
            return Result::Unsupported;
        default:
            return Result::InvalidArgument;
    }
}

}
