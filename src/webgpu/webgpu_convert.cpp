#include "webgpu/webgpu_internal.h"

namespace sameframe {

WGPUStringView toWebgpu(const char* text) { return {text ? text : "", WGPU_STRLEN}; }

std::string toString(WGPUStringView text) {
    if (!text.data) return {};
    return text.length == WGPU_STRLEN ? std::string(text.data)
                                      : std::string(text.data, text.length);
}

WGPUTextureFormat toWebgpu(Format format) {
    switch (format) {
        case Format::Unknown:
        case Format::RGB32Float:  // vertex data only
            return WGPUTextureFormat_Undefined;
        case Format::R8Unorm:
            return WGPUTextureFormat_R8Unorm;
        case Format::RG8Unorm:
            return WGPUTextureFormat_RG8Unorm;
        case Format::RGBA8Unorm:
            return WGPUTextureFormat_RGBA8Unorm;
        case Format::RGBA8UnormSrgb:
            return WGPUTextureFormat_RGBA8UnormSrgb;
        case Format::BGRA8Unorm:
            return WGPUTextureFormat_BGRA8Unorm;
        case Format::BGRA8UnormSrgb:
            return WGPUTextureFormat_BGRA8UnormSrgb;
        case Format::RGB10A2Unorm:
            return WGPUTextureFormat_RGB10A2Unorm;
        case Format::RG11B10Float:
            return WGPUTextureFormat_RG11B10Ufloat;
        case Format::R16Float:
            return WGPUTextureFormat_R16Float;
        case Format::RG16Float:
            return WGPUTextureFormat_RG16Float;
        case Format::RGBA16Float:
            return WGPUTextureFormat_RGBA16Float;
        case Format::R32Uint:
            return WGPUTextureFormat_R32Uint;
        case Format::R32Float:
            return WGPUTextureFormat_R32Float;
        case Format::RG32Uint:
            return WGPUTextureFormat_RG32Uint;
        case Format::RG32Float:
            return WGPUTextureFormat_RG32Float;
        case Format::RGBA32Uint:
            return WGPUTextureFormat_RGBA32Uint;
        case Format::RGBA32Float:
            return WGPUTextureFormat_RGBA32Float;
        case Format::Depth32Float:
            return WGPUTextureFormat_Depth32Float;
    }
    return WGPUTextureFormat_Undefined;
}

WGPUVertexFormat toVertexFormat(Format format) {
    switch (format) {
        case Format::R8Unorm:
            return WGPUVertexFormat_Unorm8;
        case Format::RG8Unorm:
            return WGPUVertexFormat_Unorm8x2;
        case Format::RGBA8Unorm:
            return WGPUVertexFormat_Unorm8x4;
        case Format::BGRA8Unorm:
            return WGPUVertexFormat_Unorm8x4BGRA;
        case Format::RGB10A2Unorm:
            return WGPUVertexFormat_Unorm10_10_10_2;
        case Format::R16Float:
            return WGPUVertexFormat_Float16;
        case Format::RG16Float:
            return WGPUVertexFormat_Float16x2;
        case Format::RGBA16Float:
            return WGPUVertexFormat_Float16x4;
        case Format::R32Uint:
            return WGPUVertexFormat_Uint32;
        case Format::R32Float:
            return WGPUVertexFormat_Float32;
        case Format::RG32Uint:
            return WGPUVertexFormat_Uint32x2;
        case Format::RG32Float:
            return WGPUVertexFormat_Float32x2;
        case Format::RGB32Float:
            return WGPUVertexFormat_Float32x3;
        case Format::RGBA32Uint:
            return WGPUVertexFormat_Uint32x4;
        case Format::RGBA32Float:
            return WGPUVertexFormat_Float32x4;
        default:
            return WGPUVertexFormat{};
    }
}

WGPUCompareFunction toWebgpu(CompareOp op) {
    switch (op) {
        case CompareOp::Never:
            return WGPUCompareFunction_Never;
        case CompareOp::Less:
            return WGPUCompareFunction_Less;
        case CompareOp::Equal:
            return WGPUCompareFunction_Equal;
        case CompareOp::LessEqual:
            return WGPUCompareFunction_LessEqual;
        case CompareOp::Greater:
            return WGPUCompareFunction_Greater;
        case CompareOp::NotEqual:
            return WGPUCompareFunction_NotEqual;
        case CompareOp::GreaterEqual:
            return WGPUCompareFunction_GreaterEqual;
        case CompareOp::Always:
            return WGPUCompareFunction_Always;
    }
    return WGPUCompareFunction_Always;
}

WGPUTextureViewDimension toWebgpu(TextureKind kind) {
    switch (kind) {
        case TextureKind::Tex2D:
            return WGPUTextureViewDimension_2D;
        case TextureKind::Tex2DArray:
            return WGPUTextureViewDimension_2DArray;
        case TextureKind::TexCube:
            return WGPUTextureViewDimension_Cube;
        case TextureKind::Tex3D:
            return WGPUTextureViewDimension_3D;
    }
    return WGPUTextureViewDimension_2D;
}

WGPUShaderStage toWebgpu(ShaderStage stages) {
    WGPUShaderStage flags = WGPUShaderStage_None;
    if (hasAny(stages, ShaderStage::Vertex)) flags |= WGPUShaderStage_Vertex;
    if (hasAny(stages, ShaderStage::Fragment)) flags |= WGPUShaderStage_Fragment;
    if (hasAny(stages, ShaderStage::Compute)) flags |= WGPUShaderStage_Compute;
    return flags;
}

}
