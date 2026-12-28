#include "vulkan/vulkan_internal.h"

namespace sameframe {

VkFormat toVulkan(Format format) {
    switch (format) {
        case Format::Unknown:
            return VK_FORMAT_UNDEFINED;
        case Format::R8Unorm:
            return VK_FORMAT_R8_UNORM;
        case Format::RG8Unorm:
            return VK_FORMAT_R8G8_UNORM;
        case Format::RGBA8Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::RGBA8UnormSrgb:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::BGRA8Unorm:
            return VK_FORMAT_B8G8R8A8_UNORM;
        case Format::BGRA8UnormSrgb:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::RGB10A2Unorm:
            return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case Format::RG11B10Float:
            return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        case Format::R16Float:
            return VK_FORMAT_R16_SFLOAT;
        case Format::RG16Float:
            return VK_FORMAT_R16G16_SFLOAT;
        case Format::RGBA16Float:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::R32Uint:
            return VK_FORMAT_R32_UINT;
        case Format::R32Float:
            return VK_FORMAT_R32_SFLOAT;
        case Format::RG32Uint:
            return VK_FORMAT_R32G32_UINT;
        case Format::RG32Float:
            return VK_FORMAT_R32G32_SFLOAT;
        case Format::RGB32Float:
            return VK_FORMAT_R32G32B32_SFLOAT;
        case Format::RGBA32Uint:
            return VK_FORMAT_R32G32B32A32_UINT;
        case Format::RGBA32Float:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
        case Format::Depth32Float:
            return VK_FORMAT_D32_SFLOAT;
    }
    return VK_FORMAT_UNDEFINED;
}

bool isDepth(Format format) { return format == Format::Depth32Float; }

uint32_t bytesPerTexel(Format format) {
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

VkImageAspectFlags aspectOf(Format format) {
    return isDepth(format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

AccessInfo accessInfo(Access access, bool before) {
    if (access == Access::None) {
        // waits for earlier use of the same memory, and for the surface image to be ready
        const VkPipelineStageFlags2 stages =
            before ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_2_NONE;
        return {stages, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED};
    }

    constexpr VkAccessFlags2 kShaderRead =
        VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT;
    constexpr VkAccessFlags2 kShaderWrite =
        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    constexpr VkPipelineStageFlags2 kGraphics =
        VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    constexpr VkPipelineStageFlags2 kDepth =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    struct Row {
        Access bit;
        AccessInfo info;
    };
    static constexpr Row kRows[] = {
        {Access::CopyRead,
         {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}},
        {Access::CopyWrite,
         {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL}},
        {Access::IndirectRead,
         {VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
          VK_IMAGE_LAYOUT_UNDEFINED}},
        {Access::VertexRead,
         {VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
          VK_IMAGE_LAYOUT_UNDEFINED}},
        {Access::IndexRead,
         {VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT,
          VK_IMAGE_LAYOUT_UNDEFINED}},
        {Access::ComputeRead,
         {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kShaderRead, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL}},
        {Access::ComputeWrite,
         {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kShaderWrite, VK_IMAGE_LAYOUT_GENERAL}},
        {Access::GraphicsRead, {kGraphics, kShaderRead, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL}},
        {Access::GraphicsWrite, {kGraphics, kShaderWrite, VK_IMAGE_LAYOUT_GENERAL}},
        {Access::ColorTarget,
         {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
          VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL}},
        {Access::DepthRead,
         {kDepth, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
          VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL}},
        {Access::DepthWrite,
         {kDepth,
          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
          VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL}},
        {Access::AccelInput,
         {VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT,
          VK_IMAGE_LAYOUT_UNDEFINED}},
        {Access::Present,
         {VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR}},
    };

    AccessInfo result;
    for (const Row& row : kRows) {
        if (!hasAny(access, row.bit)) continue;
        result.stages |= row.info.stages;
        result.access |= row.info.access;
        result.layout = row.info.layout;
    }
    return result;
}

VkDescriptorType toVulkan(BindingType type) {
    switch (type) {
        case BindingType::UniformBuffer:
            return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case BindingType::UniformBufferDynamic:
            return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        case BindingType::StorageBufferRead:
        case BindingType::StorageBufferReadWrite:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case BindingType::SampledTexture:
            return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        case BindingType::StorageTextureWrite:
        case BindingType::StorageTextureReadWrite:
            return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        case BindingType::Sampler:
        case BindingType::ComparisonSampler:
            return VK_DESCRIPTOR_TYPE_SAMPLER;
        case BindingType::AccelStruct:
            return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    }
    return VK_DESCRIPTOR_TYPE_MAX_ENUM;
}

VkShaderStageFlags toVulkan(ShaderStage stages) {
    VkShaderStageFlags flags = 0;
    if (hasAny(stages, ShaderStage::Vertex)) flags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (hasAny(stages, ShaderStage::Fragment)) flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (hasAny(stages, ShaderStage::Compute)) flags |= VK_SHADER_STAGE_COMPUTE_BIT;
    if (hasAny(stages, ShaderStage::Task)) flags |= VK_SHADER_STAGE_TASK_BIT_EXT;
    if (hasAny(stages, ShaderStage::Mesh)) flags |= VK_SHADER_STAGE_MESH_BIT_EXT;
    return flags;
}

VkCompareOp toVulkan(CompareOp op) {
    switch (op) {
        case CompareOp::Never:
            return VK_COMPARE_OP_NEVER;
        case CompareOp::Less:
            return VK_COMPARE_OP_LESS;
        case CompareOp::Equal:
            return VK_COMPARE_OP_EQUAL;
        case CompareOp::LessEqual:
            return VK_COMPARE_OP_LESS_OR_EQUAL;
        case CompareOp::Greater:
            return VK_COMPARE_OP_GREATER;
        case CompareOp::NotEqual:
            return VK_COMPARE_OP_NOT_EQUAL;
        case CompareOp::GreaterEqual:
            return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case CompareOp::Always:
            return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_ALWAYS;
}

VkImageViewType toVulkan(TextureKind kind) {
    switch (kind) {
        case TextureKind::Tex2D:
            return VK_IMAGE_VIEW_TYPE_2D;
        case TextureKind::Tex2DArray:
            return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        case TextureKind::TexCube:
            return VK_IMAGE_VIEW_TYPE_CUBE;
        case TextureKind::Tex3D:
            return VK_IMAGE_VIEW_TYPE_3D;
    }
    return VK_IMAGE_VIEW_TYPE_2D;
}

Result toResult(VkResult result) {
    switch (result) {
        case VK_SUCCESS:
            return Result::Ok;
        case VK_NOT_READY:
        case VK_TIMEOUT:
            return Result::NotReady;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        case VK_ERROR_OUT_OF_POOL_MEMORY:
            return Result::OutOfMemory;
        case VK_ERROR_OUT_OF_DATE_KHR:
            return Result::SurfaceOutdated;
        case VK_ERROR_DEVICE_LOST:
        case VK_ERROR_SURFACE_LOST_KHR:
            return Result::DeviceLost;
        case VK_ERROR_EXTENSION_NOT_PRESENT:
        case VK_ERROR_FEATURE_NOT_PRESENT:
        case VK_ERROR_FORMAT_NOT_SUPPORTED:
        case VK_ERROR_INCOMPATIBLE_DRIVER:
            return Result::Unsupported;
        default:
            return Result::InvalidArgument;
    }
}

}
