#include "metal/metal_internal.h"

namespace sameframe {

NSString* toString(const char* text) { return @(text ? text : ""); }

const char* errorText(NSError* error) {
    return error ? error.localizedDescription.UTF8String : "no reason given";
}

MTLPixelFormat toMetal(Format format) {
    switch (format) {
        case Format::Unknown:
        case Format::RGB32Float:  // vertex data only
            return MTLPixelFormatInvalid;
        case Format::R8Unorm:
            return MTLPixelFormatR8Unorm;
        case Format::RG8Unorm:
            return MTLPixelFormatRG8Unorm;
        case Format::RGBA8Unorm:
            return MTLPixelFormatRGBA8Unorm;
        case Format::RGBA8UnormSrgb:
            return MTLPixelFormatRGBA8Unorm_sRGB;
        case Format::BGRA8Unorm:
            return MTLPixelFormatBGRA8Unorm;
        case Format::BGRA8UnormSrgb:
            return MTLPixelFormatBGRA8Unorm_sRGB;
        case Format::RGB10A2Unorm:
            return MTLPixelFormatRGB10A2Unorm;
        case Format::RG11B10Float:
            return MTLPixelFormatRG11B10Float;
        case Format::R16Float:
            return MTLPixelFormatR16Float;
        case Format::RG16Float:
            return MTLPixelFormatRG16Float;
        case Format::RGBA16Float:
            return MTLPixelFormatRGBA16Float;
        case Format::R32Uint:
            return MTLPixelFormatR32Uint;
        case Format::R32Float:
            return MTLPixelFormatR32Float;
        case Format::RG32Uint:
            return MTLPixelFormatRG32Uint;
        case Format::RG32Float:
            return MTLPixelFormatRG32Float;
        case Format::RGBA32Uint:
            return MTLPixelFormatRGBA32Uint;
        case Format::RGBA32Float:
            return MTLPixelFormatRGBA32Float;
        case Format::Depth32Float:
            return MTLPixelFormatDepth32Float;
    }
    return MTLPixelFormatInvalid;
}

MTLVertexFormat toMetalVertexFormat(Format format) {
    switch (format) {
        case Format::R8Unorm:
            return MTLVertexFormatUCharNormalized;
        case Format::RG8Unorm:
            return MTLVertexFormatUChar2Normalized;
        case Format::RGBA8Unorm:
            return MTLVertexFormatUChar4Normalized;
        case Format::BGRA8Unorm:
            return MTLVertexFormatUChar4Normalized_BGRA;
        case Format::RGB10A2Unorm:
            return MTLVertexFormatUInt1010102Normalized;
        case Format::RG11B10Float:
            return MTLVertexFormatFloatRG11B10;
        case Format::R16Float:
            return MTLVertexFormatHalf;
        case Format::RG16Float:
            return MTLVertexFormatHalf2;
        case Format::RGBA16Float:
            return MTLVertexFormatHalf4;
        case Format::R32Uint:
            return MTLVertexFormatUInt;
        case Format::R32Float:
            return MTLVertexFormatFloat;
        case Format::RG32Uint:
            return MTLVertexFormatUInt2;
        case Format::RG32Float:
            return MTLVertexFormatFloat2;
        case Format::RGB32Float:
            return MTLVertexFormatFloat3;
        case Format::RGBA32Uint:
            return MTLVertexFormatUInt4;
        case Format::RGBA32Float:
            return MTLVertexFormatFloat4;
        default:
            return MTLVertexFormatInvalid;
    }
}

MTLCompareFunction toMetal(CompareOp op) {
    switch (op) {
        case CompareOp::Never:
            return MTLCompareFunctionNever;
        case CompareOp::Less:
            return MTLCompareFunctionLess;
        case CompareOp::Equal:
            return MTLCompareFunctionEqual;
        case CompareOp::LessEqual:
            return MTLCompareFunctionLessEqual;
        case CompareOp::Greater:
            return MTLCompareFunctionGreater;
        case CompareOp::NotEqual:
            return MTLCompareFunctionNotEqual;
        case CompareOp::GreaterEqual:
            return MTLCompareFunctionGreaterEqual;
        case CompareOp::Always:
            return MTLCompareFunctionAlways;
    }
    return MTLCompareFunctionAlways;
}

MTLTextureType toMetal(TextureKind kind) {
    switch (kind) {
        case TextureKind::Tex2D:
            return MTLTextureType2D;
        case TextureKind::Tex2DArray:
            return MTLTextureType2DArray;
        case TextureKind::TexCube:
            return MTLTextureTypeCube;
        case TextureKind::Tex3D:
            return MTLTextureType3D;
    }
    return MTLTextureType2D;
}

MTLStages toStages(Access access, bool before) {
    // waits for earlier use of the same memory
    if (access == Access::None) return before ? MTLStageAll : 0;
    constexpr MTLStages kGraphics =
        MTLStageVertex | MTLStageObject | MTLStageMesh | MTLStageFragment;
    struct Row {
        Access bit;
        MTLStages stages;
    };
    static constexpr Row kRows[] = {
        {Access::CopyRead, MTLStageBlit},
        {Access::CopyWrite, MTLStageBlit},
        {Access::IndirectRead, MTLStageVertex | MTLStageObject | MTLStageMesh | MTLStageDispatch},
        {Access::VertexRead, MTLStageVertex},
        {Access::IndexRead, MTLStageVertex},
        {Access::ComputeRead, MTLStageDispatch},
        {Access::ComputeWrite, MTLStageDispatch},
        {Access::GraphicsRead, kGraphics},
        {Access::GraphicsWrite, kGraphics},
        {Access::ColorTarget, MTLStageFragment},
        {Access::DepthRead, MTLStageFragment},
        {Access::DepthWrite, MTLStageFragment},
        {Access::AccelInput, MTLStageAccelerationStructure},
    };
    MTLStages result = 0;
    for (const Row& row : kRows) {
        if (hasAny(access, row.bit)) result |= row.stages;
    }
    return result;
}

}
