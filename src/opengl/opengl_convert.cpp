#include "opengl/opengl_internal.h"

namespace sameframe {

OpenglFormat toOpengl(Format format) {
    switch (format) {
        case Format::Unknown:
            return {};
        case Format::R8Unorm:
            return {GL_R8, GL_RED, GL_UNSIGNED_BYTE, 1};
        case Format::RG8Unorm:
            return {GL_RG8, GL_RG, GL_UNSIGNED_BYTE, 2};
        case Format::RGBA8Unorm:
            return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4};
        case Format::RGBA8UnormSrgb:
            return {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 4};
        // OpenGL only has BGRA outside textures, so copies swap it
        case Format::BGRA8Unorm:
            return {GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE, 4};
        case Format::BGRA8UnormSrgb:
            return {GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE, 4};
        case Format::RGB10A2Unorm:
            return {GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, 4};
        case Format::RG11B10Float:
            return {GL_R11F_G11F_B10F, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV, 4};
        case Format::R16Float:
            return {GL_R16F, GL_RED, GL_HALF_FLOAT, 2};
        case Format::RG16Float:
            return {GL_RG16F, GL_RG, GL_HALF_FLOAT, 4};
        case Format::RGBA16Float:
            return {GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 8};
        case Format::R32Uint:
            return {GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, 4};
        case Format::R32Float:
            return {GL_R32F, GL_RED, GL_FLOAT, 4};
        case Format::RG32Uint:
            return {GL_RG32UI, GL_RG_INTEGER, GL_UNSIGNED_INT, 8};
        case Format::RG32Float:
            return {GL_RG32F, GL_RG, GL_FLOAT, 8};
        case Format::RGB32Float:  // vertex data only
            return {0, GL_RGB, GL_FLOAT, 12};
        case Format::RGBA32Uint:
            return {GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT, 16};
        case Format::RGBA32Float:
            return {GL_RGBA32F, GL_RGBA, GL_FLOAT, 16};
        case Format::Depth32Float:
            return {GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, 4};
    }
    return {};
}

bool isInteger(Format format) {
    return format == Format::R32Uint || format == Format::RG32Uint || format == Format::RGBA32Uint;
}

GLenum toOpengl(CompareOp op) {
    switch (op) {
        case CompareOp::Never:
            return GL_NEVER;
        case CompareOp::Less:
            return GL_LESS;
        case CompareOp::Equal:
            return GL_EQUAL;
        case CompareOp::LessEqual:
            return GL_LEQUAL;
        case CompareOp::Greater:
            return GL_GREATER;
        case CompareOp::NotEqual:
            return GL_NOTEQUAL;
        case CompareOp::GreaterEqual:
            return GL_GEQUAL;
        case CompareOp::Always:
            return GL_ALWAYS;
    }
    return GL_ALWAYS;
}

GLenum toOpengl(TextureKind kind) {
    switch (kind) {
        case TextureKind::Tex2D:
            return GL_TEXTURE_2D;
        case TextureKind::Tex2DArray:
            return GL_TEXTURE_2D_ARRAY;
        case TextureKind::TexCube:
            return GL_TEXTURE_CUBE_MAP;
        case TextureKind::Tex3D:
            return GL_TEXTURE_3D;
    }
    return GL_TEXTURE_2D;
}

}
