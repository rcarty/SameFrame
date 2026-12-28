#include <algorithm>
#include <iterator>

#include "vulkan/vulkan_internal.h"

namespace sameframe {

namespace {

constexpr uint32_t kSetsPerPool = 1024;

struct BindlessBinding {
    uint32_t binding;
    VkDescriptorType type;
};

constexpr BindlessBinding kBindless[kBindlessKinds] = {
    {0, VK_DESCRIPTOR_TYPE_SAMPLER},
    {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
    {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},
    {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
};

VkBufferUsageFlags bufferUsage(BufferUsage usage) {
    VkBufferUsageFlags flags = 0;
    if (hasAny(usage, BufferUsage::CopySrc)) flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (hasAny(usage, BufferUsage::CopyDst)) flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (hasAny(usage, BufferUsage::Vertex)) flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (hasAny(usage, BufferUsage::Index)) flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (hasAny(usage, BufferUsage::Uniform)) flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (hasAny(usage, BufferUsage::Storage)) flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (hasAny(usage, BufferUsage::Indirect)) flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    return flags;
}

// what builds read, and the scratch memory they use
VkBufferUsageFlags accelUsage(BufferUsage usage) {
    VkBufferUsageFlags flags = 0;
    if (hasAny(usage, BufferUsage::AccelInput)) {
        flags |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    }
    if (hasAny(usage, BufferUsage::AccelInput | BufferUsage::Storage)) {
        flags |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    }
    return flags;
}

VkImageUsageFlags imageUsage(TextureUsage usage, Format format) {
    VkImageUsageFlags flags = 0;
    if (hasAny(usage, TextureUsage::CopySrc)) flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (hasAny(usage, TextureUsage::CopyDst)) flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (hasAny(usage, TextureUsage::Sampled)) flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (hasAny(usage, TextureUsage::Storage)) flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (hasAny(usage, TextureUsage::RenderTarget)) {
        flags |= isDepth(format) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    return flags;
}

VkSamplerAddressMode toVulkan(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:
            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case AddressMode::MirrorRepeat:
            return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case AddressMode::ClampToEdge:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

VkFilter toVulkan(Filter filter) {
    return filter == Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
}

VkPrimitiveTopology toVulkan(Topology topology) {
    switch (topology) {
        case Topology::TriangleList:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case Topology::TriangleStrip:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case Topology::LineList:
            return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case Topology::PointList:
            return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

VkCullModeFlags toVulkan(CullMode mode) {
    switch (mode) {
        case CullMode::None:
            return VK_CULL_MODE_NONE;
        case CullMode::Front:
            return VK_CULL_MODE_FRONT_BIT;
        case CullMode::Back:
            return VK_CULL_MODE_BACK_BIT;
    }
    return VK_CULL_MODE_NONE;
}

VkPipelineColorBlendAttachmentState blendState(BlendMode mode) {
    VkPipelineColorBlendAttachmentState state = {};
    state.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (mode == BlendMode::Opaque) return state;
    state.blendEnable = VK_TRUE;
    state.colorBlendOp = VK_BLEND_OP_ADD;
    state.alphaBlendOp = VK_BLEND_OP_ADD;
    state.srcColorBlendFactor =
        mode == BlendMode::Alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
    state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    const VkBlendFactor dst =
        mode == BlendMode::Additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    state.dstColorBlendFactor = dst;
    state.dstAlphaBlendFactor = dst;
    return state;
}

template <typename T>
uint32_t size32(const std::vector<T>& list) {
    return static_cast<uint32_t>(list.size());
}

}

Result VulkanDevice::createBuffer(const BufferDesc& desc, BufferHandle* out) {
    return allocateBuffer(desc, false, out);
}

Result VulkanDevice::allocateBuffer(const BufferDesc& desc, bool cpuWrites, BufferHandle* out) {
    *out = {};
    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = desc.size;
    info.usage = bufferUsage(desc.usage);
    if (hasAny(caps_.features, Feature::RayQuery)) info.usage |= accelUsage(desc.usage);
    if (info.size == 0 || info.usage == 0) {
        log(LogLevel::Error, "buffer \"%s\" needs a size and a usage", desc.name);
        return Result::InvalidArgument;
    }
    VmaAllocationCreateInfo memory = {};
    memory.usage = VMA_MEMORY_USAGE_AUTO;
    if (cpuWrites) {
        memory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                       VMA_ALLOCATION_CREATE_MAPPED_BIT;
        memory.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (desc.memory == Memory::Readback) {
        memory.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }

    VulkanBuffer buffer;
    VmaAllocationInfo allocated = {};
    const Result result =
        check(vmaCreateBufferWithAlignment(allocator_, &info, &memory, kAccelScratchAlignment,
                                           &buffer.buffer, &buffer.allocation, &allocated),
              "vmaCreateBufferWithAlignment");
    if (result != Result::Ok) return result;
    buffer.mapped = allocated.pMappedData;
    buffer.size = desc.size;
    buffer.memory = desc.memory;
    setName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(buffer.buffer), desc.name);
    *out = buffers.add(buffer);
    if (*out) return Result::Ok;
    vmaDestroyBuffer(allocator_, buffer.buffer, buffer.allocation);
    return Result::OutOfMemory;
}

Result VulkanDevice::createTexture(const TextureDesc& desc, TextureHandle* out) {
    *out = {};
    const bool is3D = desc.kind == TextureKind::Tex3D;
    VkImageCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.flags = desc.kind == TextureKind::TexCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    info.imageType = is3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = sameframe::toVulkan(desc.format);
    info.extent = {desc.size.width, desc.size.height, is3D ? desc.size.depthOrLayers : 1};
    info.mipLevels = desc.mipCount;
    info.arrayLayers = is3D ? 1 : desc.size.depthOrLayers;
    info.samples = desc.sampleCount == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = imageUsage(desc.usage, desc.format);
    const bool badSamples = desc.sampleCount != 1 && desc.sampleCount != 4;
    if (info.format == VK_FORMAT_UNDEFINED || info.usage == 0 || badSamples) {
        log(LogLevel::Error, "texture \"%s\" needs a format, a usage and 1 or 4 samples",
            desc.name);
        return Result::InvalidArgument;
    }
    VmaAllocationCreateInfo memory = {};
    memory.usage = VMA_MEMORY_USAGE_AUTO;
    if (hasAny(desc.usage, TextureUsage::RenderTarget)) {
        memory.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }

    VulkanTexture texture;
    const Result result = check(
        vmaCreateImage(allocator_, &info, &memory, &texture.image, &texture.allocation, nullptr),
        "vmaCreateImage");
    if (result != Result::Ok) return result;
    texture.format = desc.format;
    texture.size = desc.size;
    texture.is3D = is3D;
    setName(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(texture.image), desc.name);
    *out = textures.add(texture);
    if (*out) return Result::Ok;
    vmaDestroyImage(allocator_, texture.image, texture.allocation);
    return Result::OutOfMemory;
}

Result VulkanDevice::createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) {
    *out = {};
    const VulkanTexture* texture = textures.get(desc.texture);
    if (!texture) {
        log(LogLevel::Error, "createTextureView() got a texture that doesn't exist");
        return Result::InvalidArgument;
    }
    VulkanTextureView view;
    view.format = desc.format == Format::Unknown ? texture->format : desc.format;
    view.width = std::max(1u, texture->size.width >> desc.baseMip);
    view.height = std::max(1u, texture->size.height >> desc.baseMip);

    VkImageViewCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = texture->image;
    info.viewType = sameframe::toVulkan(desc.kind);
    info.format = sameframe::toVulkan(view.format);
    info.subresourceRange.aspectMask = aspectOf(view.format);
    info.subresourceRange.baseMipLevel = desc.baseMip;
    info.subresourceRange.levelCount =
        desc.mipCount == kRemaining ? VK_REMAINING_MIP_LEVELS : desc.mipCount;
    info.subresourceRange.baseArrayLayer = desc.baseLayer;
    info.subresourceRange.layerCount =
        desc.layerCount == kRemaining ? VK_REMAINING_ARRAY_LAYERS : desc.layerCount;
    if (desc.kind == TextureKind::Tex2D) info.subresourceRange.layerCount = 1;
    const Result result =
        check(vk.vkCreateImageView(device, &info, nullptr, &view.view), "vkCreateImageView");
    if (result != Result::Ok) return result;
    *out = views.add(view);
    if (*out) return Result::Ok;
    vk.vkDestroyImageView(device, view.view, nullptr);
    return Result::OutOfMemory;
}

Result VulkanDevice::createSampler(const SamplerDesc& desc, SamplerHandle* out) {
    *out = {};
    VkSamplerCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.minFilter = toVulkan(desc.minFilter);
    info.magFilter = toVulkan(desc.magFilter);
    info.mipmapMode = desc.mipFilter == Filter::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                       : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = toVulkan(desc.addressU);
    info.addressModeV = toVulkan(desc.addressV);
    info.addressModeW = toVulkan(desc.addressW);
    info.anisotropyEnable = desc.maxAnisotropy > 1 ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy = static_cast<float>(std::min(desc.maxAnisotropy, 16u));
    info.compareEnable = desc.comparison ? VK_TRUE : VK_FALSE;
    info.compareOp = sameframe::toVulkan(desc.compare);
    info.maxLod = VK_LOD_CLAMP_NONE;
    VulkanSampler sampler;
    const Result result =
        check(vk.vkCreateSampler(device, &info, nullptr, &sampler.sampler), "vkCreateSampler");
    if (result != Result::Ok) return result;
    *out = samplers.add(sampler);
    if (*out) return Result::Ok;
    vk.vkDestroySampler(device, sampler.sampler, nullptr);
    return Result::OutOfMemory;
}

Result VulkanDevice::createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                           BindGroupLayoutHandle* out) {
    *out = {};
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    VulkanBindGroupLayout layout;
    for (const BindGroupLayoutEntry& entry : desc.entries) {
        if (entry.type == BindingType::AccelStruct && !hasAny(caps_.features, Feature::RayQuery)) {
            log(LogLevel::Error, "bind group layout \"%s\" needs Feature::RayQuery", desc.name);
            return Result::Unsupported;
        }
        VkDescriptorSetLayoutBinding binding = {};
        binding.binding = entry.slot;
        binding.descriptorType = sameframe::toVulkan(entry.type);
        binding.descriptorCount = 1;
        binding.stageFlags = sameframe::toVulkan(entry.stages);
        bindings.push_back(binding);
        layout.entries.push_back(entry);
    }
    // dynamic offsets are given in slot order
    std::sort(layout.entries.begin(), layout.entries.end(),
              [](const auto& a, const auto& b) { return a.slot < b.slot; });

    VkDescriptorSetLayoutCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = size32(bindings);
    info.pBindings = bindings.data();
    const Result result =
        check(vk.vkCreateDescriptorSetLayout(device, &info, nullptr, &layout.layout),
              "vkCreateDescriptorSetLayout");
    if (result != Result::Ok) return result;
    setName(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, reinterpret_cast<uint64_t>(layout.layout),
            desc.name);
    *out = layouts.add(layout);
    if (*out) return Result::Ok;
    vk.vkDestroyDescriptorSetLayout(device, layout.layout, nullptr);
    return Result::OutOfMemory;
}

Result VulkanDevice::createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) {
    *out = {};
    const VulkanBindGroupLayout* layout = layouts.get(desc.layout);
    if (!layout || layout->entries.size() != desc.entries.count) {
        log(LogLevel::Error, "bind group \"%s\" doesn't match its layout", desc.name);
        return Result::InvalidArgument;
    }

    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorBufferInfo> bufferInfos(desc.entries.count);
    std::vector<VkDescriptorImageInfo> imageInfos(desc.entries.count);
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> accelInfos(desc.entries.count);
    VulkanBindGroup group;
    for (size_t i = 0; i < desc.entries.count; ++i) {
        const BindGroupEntry& entry = desc.entries[i];
        const auto found = std::find_if(layout->entries.begin(), layout->entries.end(),
                                        [&](const auto& item) { return item.slot == entry.slot; });
        const VulkanBuffer* buffer = buffers.get(entry.buffer);
        const VulkanTextureView* view = views.get(entry.texture);
        const VulkanSampler* sampler = samplers.get(entry.sampler);
        const VulkanAccelStruct* accel = accelStructs.get(entry.accelStruct);

        VkWriteDescriptorSet write = {};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstBinding = entry.slot;
        write.descriptorCount = 1;
        bool valid = found != layout->entries.end();
        if (valid) {
            write.descriptorType = sameframe::toVulkan(found->type);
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
                    bufferInfos[i].buffer = buffer->buffer;
                    bufferInfos[i].offset = entry.offset;
                    bufferInfos[i].range = entry.size == kRemaining ? VK_WHOLE_SIZE : entry.size;
                    write.pBufferInfo = &bufferInfos[i];
                    break;
                case BindingType::SampledTexture:
                case BindingType::StorageTextureWrite:
                case BindingType::StorageTextureReadWrite:
                    valid = view != nullptr;
                    if (!valid) break;
                    imageInfos[i].imageView = view->view;
                    imageInfos[i].imageLayout = found->type == BindingType::SampledTexture
                                                    ? VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL
                                                    : VK_IMAGE_LAYOUT_GENERAL;
                    write.pImageInfo = &imageInfos[i];
                    break;
                case BindingType::Sampler:
                case BindingType::ComparisonSampler:
                    valid = sampler != nullptr;
                    if (!valid) break;
                    imageInfos[i].sampler = sampler->sampler;
                    write.pImageInfo = &imageInfos[i];
                    break;
                case BindingType::AccelStruct:
                    valid = accel && accel->maxInstances > 0;
                    if (!valid) break;
                    accelInfos[i].sType =
                        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
                    accelInfos[i].accelerationStructureCount = 1;
                    accelInfos[i].pAccelerationStructures = &accel->native;
                    write.pNext = &accelInfos[i];
                    break;
            }
        }
        if (!valid) {
            log(LogLevel::Error, "bind group \"%s\" has a bad entry for slot %u", desc.name,
                entry.slot);
            return Result::InvalidArgument;
        }
        writes.push_back(write);
    }

    {
        const std::lock_guard<std::mutex> lock(descriptorMutex_);
        VkDescriptorSetAllocateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        info.descriptorSetCount = 1;
        info.pSetLayouts = &layout->layout;
        for (VkDescriptorPool pool : descriptorPools_) {
            info.descriptorPool = pool;
            if (vk.vkAllocateDescriptorSets(device, &info, &group.set) != VK_SUCCESS) continue;
            group.pool = pool;
            break;
        }
        if (!group.pool) {
            constexpr VkDescriptorPoolSize kSizes[] = {
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSetsPerPool},
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerPool},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSetsPerPool * 4},
                {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSetsPerPool * 4},
                {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSetsPerPool},
                {VK_DESCRIPTOR_TYPE_SAMPLER, kSetsPerPool},
                // last, so it can be left off
                {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kSetsPerPool},
            };
            const uint32_t unused = hasAny(caps_.features, Feature::RayQuery) ? 0 : 1;
            VkDescriptorPoolCreateInfo poolInfo = {};
            poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
            poolInfo.maxSets = kSetsPerPool;
            poolInfo.poolSizeCount = static_cast<uint32_t>(std::size(kSizes)) - unused;
            poolInfo.pPoolSizes = kSizes;
            VkDescriptorPool pool = VK_NULL_HANDLE;
            Result result = check(vk.vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool),
                                  "vkCreateDescriptorPool");
            if (result != Result::Ok) return result;
            descriptorPools_.push_back(pool);
            info.descriptorPool = pool;
            result = check(vk.vkAllocateDescriptorSets(device, &info, &group.set),
                           "vkAllocateDescriptorSets");
            if (result != Result::Ok) return result;
            group.pool = pool;
        }
    }

    for (VkWriteDescriptorSet& write : writes) write.dstSet = group.set;
    vk.vkUpdateDescriptorSets(device, size32(writes), writes.data(), 0, nullptr);
    setName(VK_OBJECT_TYPE_DESCRIPTOR_SET, reinterpret_cast<uint64_t>(group.set), desc.name);
    *out = groups.add(group);
    if (*out) return Result::Ok;
    const std::lock_guard<std::mutex> lock(descriptorMutex_);
    vk.vkFreeDescriptorSets(device, group.pool, 1, &group.set);
    return Result::OutOfMemory;
}

Result VulkanDevice::createPipelineLayout(const PipelineLayout& desc, VkShaderStageFlags stages,
                                          VkPipelineLayout* out) {
    if (desc.groups.count > kMaxBindGroups || desc.pushConstantBytes > kMaxPushConstantBytes ||
        desc.pushConstantBytes % 4 != 0) {
        log(LogLevel::Error, "pipeline has too many bind groups or a bad push constant size");
        return Result::InvalidArgument;
    }
    if (desc.bindless && !bindlessSet_) {
        log(LogLevel::Error, "a bindless pipeline needs Feature::Bindless");
        return Result::Unsupported;
    }
    VkDescriptorSetLayout sets[kMaxBindGroups + 1] = {};
    std::fill(std::begin(sets), std::end(sets), emptyLayout_);
    sets[kMaxBindGroups] = bindlessLayout_;
    for (size_t i = 0; i < desc.groups.count; ++i) {
        const VulkanBindGroupLayout* layout = layouts.get(desc.groups[i]);
        if (!layout) {
            log(LogLevel::Error, "pipeline bind group layout %zu doesn't exist", i);
            return Result::InvalidArgument;
        }
        sets[i] = layout->layout;
    }
    const VkPushConstantRange range = {stages, 0, desc.pushConstantBytes};
    VkPipelineLayoutCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount =
        desc.bindless ? kMaxBindGroups + 1 : static_cast<uint32_t>(desc.groups.count);
    info.pSetLayouts = sets;
    info.pushConstantRangeCount = desc.pushConstantBytes > 0 ? 1 : 0;
    info.pPushConstantRanges = &range;
    return check(vk.vkCreatePipelineLayout(device, &info, nullptr, out), "vkCreatePipelineLayout");
}

Result VulkanDevice::createShaderModule(const ShaderCode& shader, VkShaderModule* out) {
    if (shader.code.count == 0 || shader.code.count % 4 != 0) {
        log(LogLevel::Error, "shader \"%s\" isn't SPIR-V", shader.entryPoint);
        return Result::InvalidArgument;
    }
    VkShaderModuleCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = shader.code.count;
    info.pCode = reinterpret_cast<const uint32_t*>(shader.code.data);
    return check(vk.vkCreateShaderModule(device, &info, nullptr, out), "vkCreateShaderModule");
}

Result VulkanDevice::createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    VulkanPipeline pipeline;
    pipeline.bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    pipeline.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.bindless = desc.layout.bindless;
    VkShaderModule module = VK_NULL_HANDLE;
    Result result =
        createPipelineLayout(desc.layout, pipeline.pushConstantStages, &pipeline.layout);
    if (result == Result::Ok) result = createShaderModule(desc.shader, &module);
    if (result == Result::Ok) {
        VkComputePipelineCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = desc.shader.entryPoint;
        info.layout = pipeline.layout;
        result = check(vk.vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr,
                                                   &pipeline.pipeline),
                       "vkCreateComputePipelines");
    }
    vk.vkDestroyShaderModule(device, module, nullptr);
    if (result == Result::Ok) {
        setName(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(pipeline.pipeline), desc.name);
        *out = pipelines.add(pipeline);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    vk.vkDestroyPipeline(device, pipeline.pipeline, nullptr);
    vk.vkDestroyPipelineLayout(device, pipeline.layout, nullptr);
    return result;
}

Result VulkanDevice::createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) {
    *out = {};
    if (desc.colorTargets.count > kMaxColorTargets) {
        log(LogLevel::Error, "pipeline \"%s\" has too many colour targets", desc.name);
        return Result::InvalidArgument;
    }
    const bool hasMesh = desc.mesh.code.count > 0;
    if (hasMesh && !hasAny(caps_.features, Feature::MeshShader)) {
        log(LogLevel::Error, "pipeline \"%s\" needs Feature::MeshShader", desc.name);
        return Result::Unsupported;
    }
    VulkanPipeline pipeline;
    pipeline.bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    pipeline.bindless = desc.layout.bindless;

    struct Stage {
        const ShaderCode& shader;
        VkShaderStageFlagBits bit;
        bool used;
    };
    const Stage wanted[] = {
        {desc.vertex, VK_SHADER_STAGE_VERTEX_BIT, !hasMesh},
        {desc.task, VK_SHADER_STAGE_TASK_BIT_EXT, hasMesh && desc.task.code.count > 0},
        {desc.mesh, VK_SHADER_STAGE_MESH_BIT_EXT, hasMesh},
        {desc.fragment, VK_SHADER_STAGE_FRAGMENT_BIT, desc.fragment.code.count > 0}};
    for (const Stage& stage : wanted) {
        if (stage.used) pipeline.pushConstantStages |= stage.bit;
    }
    VkPipelineShaderStageCreateInfo stages[3] = {};
    uint32_t stageCount = 0;
    Result result =
        createPipelineLayout(desc.layout, pipeline.pushConstantStages, &pipeline.layout);
    for (const Stage& stage : wanted) {
        if (!stage.used || result != Result::Ok) continue;
        VkPipelineShaderStageCreateInfo& info = stages[stageCount++];
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage = stage.bit;
        info.pName = stage.shader.entryPoint;
        result = createShaderModule(stage.shader, &info.module);
    }

    std::vector<VkVertexInputBindingDescription> vertexBindings;
    for (const VertexBufferLayout& item : desc.vertexBuffers) {
        VkVertexInputBindingDescription binding = {};
        binding.binding = size32(vertexBindings);
        binding.stride = item.stride;
        binding.inputRate =
            item.perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
        vertexBindings.push_back(binding);
    }
    std::vector<VkVertexInputAttributeDescription> attributes;
    for (const VertexAttribute& item : desc.vertexAttributes) {
        attributes.push_back(
            {item.location, item.bufferSlot, sameframe::toVulkan(item.format), item.offset});
    }
    VkPipelineVertexInputStateCreateInfo vertexInput = {};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = size32(vertexBindings);
    vertexInput.pVertexBindingDescriptions = vertexBindings.data();
    vertexInput.vertexAttributeDescriptionCount = size32(attributes);
    vertexInput.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo assembly = {};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = toVulkan(desc.topology);
    assembly.primitiveRestartEnable = desc.topology == Topology::TriangleStrip ? VK_TRUE : VK_FALSE;

    VkPipelineViewportStateCreateInfo viewport = {};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster = {};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = toVulkan(desc.cull);
    raster.frontFace =
        desc.frontCounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample = {};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples =
        desc.sampleCount == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;

    const bool hasDepth = desc.depthFormat != Format::Unknown;
    VkPipelineDepthStencilStateCreateInfo depth = {};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = hasDepth ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = hasDepth && desc.depthWrite ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = sameframe::toVulkan(desc.depthCompare);

    std::vector<VkPipelineColorBlendAttachmentState> blends;
    std::vector<VkFormat> formats;
    for (const ColorTargetState& target : desc.colorTargets) {
        blends.push_back(blendState(target.blend));
        formats.push_back(sameframe::toVulkan(target.format));
    }
    VkPipelineColorBlendStateCreateInfo blend = {};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = size32(blends);
    blend.pAttachments = blends.data();

    constexpr VkDynamicState kDynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic = {};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<uint32_t>(std::size(kDynamic));
    dynamic.pDynamicStates = kDynamic;

    VkPipelineRenderingCreateInfo rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = size32(formats);
    rendering.pColorAttachmentFormats = formats.data();
    rendering.depthAttachmentFormat = sameframe::toVulkan(desc.depthFormat);

    if (result == Result::Ok) {
        VkGraphicsPipelineCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.pNext = &rendering;
        info.stageCount = stageCount;
        info.pStages = stages;
        info.pVertexInputState = hasMesh ? nullptr : &vertexInput;
        info.pInputAssemblyState = hasMesh ? nullptr : &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = pipeline.layout;
        result = check(vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr,
                                                    &pipeline.pipeline),
                       "vkCreateGraphicsPipelines");
    }
    for (const VkPipelineShaderStageCreateInfo& stage : stages) {
        vk.vkDestroyShaderModule(device, stage.module, nullptr);
    }
    if (result == Result::Ok) {
        setName(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(pipeline.pipeline), desc.name);
        *out = pipelines.add(pipeline);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    vk.vkDestroyPipeline(device, pipeline.pipeline, nullptr);
    vk.vkDestroyPipelineLayout(device, pipeline.layout, nullptr);
    return result;
}

Result VulkanDevice::createTimestampHeap(uint32_t count, TimestampHeapHandle* out) {
    *out = {};
    if (!hasAny(caps_.features, Feature::Timestamps)) return Result::Unsupported;
    VkQueryPoolCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = count;
    VulkanTimestampHeap heap;
    heap.count = count;
    const Result result =
        check(vk.vkCreateQueryPool(device, &info, nullptr, &heap.pool), "vkCreateQueryPool");
    if (result != Result::Ok) return result;
    vk.vkResetQueryPool(device, heap.pool, 0, count);
    *out = timestampHeaps.add(heap);
    if (*out) return Result::Ok;
    vk.vkDestroyQueryPool(device, heap.pool, nullptr);
    return Result::OutOfMemory;
}

VkDeviceAddress VulkanDevice::address(VkBuffer buffer) const {
    VkBufferDeviceAddressInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    info.buffer = buffer;
    return vk.vkGetBufferDeviceAddress(device, &info);
}

bool VulkanDevice::addGeometry(const AccelGeometry& item, VulkanAccelStruct* accel,
                               std::vector<uint32_t>* counts) const {
    const VulkanBuffer* vertices = buffers.get(item.vertices);
    const VulkanBuffer* indices = buffers.get(item.indices);
    if (!vertices || !indices || item.vertexCount == 0 || item.indexCount == 0) return false;
    VkAccelerationStructureGeometryKHR geometry = {};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometry.flags = item.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    VkAccelerationStructureGeometryTrianglesDataKHR& triangles = geometry.geometry.triangles;
    triangles = {};
    triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    triangles.vertexData.deviceAddress = address(vertices->buffer) + item.vertexOffset;
    triangles.vertexStride = item.vertexStride;
    triangles.maxVertex = item.vertexCount - 1;
    triangles.indexType =
        item.indexType == IndexType::Uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    triangles.indexData.deviceAddress = address(indices->buffer) + item.indexOffset;
    accel->geometry.push_back(geometry);
    VkAccelerationStructureBuildRangeInfoKHR range = {};
    range.primitiveCount = item.indexCount / 3;
    accel->ranges.push_back(range);
    counts->push_back(range.primitiveCount);
    return true;
}

Result VulkanDevice::createAccelStruct(const AccelStructDesc& desc, AccelStructHandle* out) {
    *out = {};
    if (!hasAny(caps_.features, Feature::RayQuery)) {
        log(LogLevel::Error, "createAccelStruct() needs Feature::RayQuery");
        return Result::Unsupported;
    }
    VulkanAccelStruct accel;
    accel.maxInstances = desc.maxInstances;
    std::vector<uint32_t> counts;
    bool valid = (desc.geometry.count > 0) != (desc.maxInstances > 0);
    for (const AccelGeometry& item : desc.geometry) {
        valid = valid && addGeometry(item, &accel, &counts);
    }
    if (!valid) {
        log(LogLevel::Error, "acceleration structure \"%s\" needs either geometry or instances",
            desc.name);
        return Result::InvalidArgument;
    }
    const bool top = desc.maxInstances > 0;
    if (top) {
        VkAccelerationStructureGeometryKHR geometry = {};
        geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometry.geometry.instances.sType =
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        accel.geometry.push_back(geometry);
        accel.ranges.emplace_back();
        counts.push_back(desc.maxInstances);
    }

    VkAccelerationStructureBuildGeometryInfoKHR build = {};
    build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                     : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build.geometryCount = size32(accel.geometry);
    build.pGeometries = accel.geometry.data();
    VkAccelerationStructureBuildSizesInfoKHR sizes = {};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vk.vkGetAccelerationStructureBuildSizesKHR(
        device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, counts.data(), &sizes);
    accel.scratchBytes = sizes.buildScratchSize;

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = sizes.accelerationStructureSize;
    bufferInfo.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VmaAllocationCreateInfo memory = {};
    memory.usage = VMA_MEMORY_USAGE_AUTO;
    Result result = check(vmaCreateBuffer(allocator_, &bufferInfo, &memory, &accel.buffer,
                                          &accel.allocation, nullptr),
                          "vmaCreateBuffer");
    if (result != Result::Ok) return result;
    VkAccelerationStructureCreateInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    info.buffer = accel.buffer;
    info.size = sizes.accelerationStructureSize;
    info.type = build.type;
    result = check(vk.vkCreateAccelerationStructureKHR(device, &info, nullptr, &accel.native),
                   "vkCreateAccelerationStructureKHR");
    if (result == Result::Ok) {
        VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
        addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
        addressInfo.accelerationStructure = accel.native;
        accel.address = vk.vkGetAccelerationStructureDeviceAddressKHR(device, &addressInfo);
        setName(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, reinterpret_cast<uint64_t>(accel.native),
                desc.name);
        *out = accelStructs.add(accel);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
        vk.vkDestroyAccelerationStructureKHR(device, accel.native, nullptr);
    }
    vmaDestroyBuffer(allocator_, accel.buffer, accel.allocation);
    return result;
}

uint64_t VulkanDevice::accelScratchBytes(AccelStructHandle handle) const {
    const VulkanAccelStruct* accel = accelStructs.get(handle);
    return accel ? accel->scratchBytes : 0;
}

Result VulkanDevice::pipelineStatus(PipelineHandle pipeline) {
    return pipelines.get(pipeline) ? Result::Ok : Result::InvalidArgument;
}

void VulkanDevice::destroy(BufferHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanBuffer item;
    if (!buffers.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.buffers.push_back(item);
    frames_[frameSlot_].garbage.add(BindlessKind::StorageBuffer, item.bindless);
}

void VulkanDevice::destroy(TextureHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanTexture item;
    if (!textures.remove(handle, &item)) return;
    if (item.allocation) frames_[frameSlot_].garbage.textures.push_back(item);
}

void VulkanDevice::destroy(TextureViewHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanTextureView item;
    if (!views.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.views.push_back(item.view);
    frames_[frameSlot_].garbage.add(BindlessKind::SampledTexture, item.bindlessRead);
    frames_[frameSlot_].garbage.add(BindlessKind::StorageTexture, item.bindlessWrite);
}

void VulkanDevice::destroy(SamplerHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanSampler item;
    if (!samplers.remove(handle, &item)) return;
    frames_[frameSlot_].garbage.samplers.push_back(item.sampler);
    frames_[frameSlot_].garbage.add(BindlessKind::Sampler, item.bindless);
}

void VulkanDevice::destroy(BindGroupLayoutHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanBindGroupLayout item;
    if (layouts.remove(handle, &item)) frames_[frameSlot_].garbage.layouts.push_back(item.layout);
}

void VulkanDevice::destroy(BindGroupHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanBindGroup item;
    if (groups.remove(handle, &item)) frames_[frameSlot_].garbage.groups.push_back(item);
}

void VulkanDevice::destroy(PipelineHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanPipeline item;
    if (pipelines.remove(handle, &item)) frames_[frameSlot_].garbage.pipelines.push_back(item);
}

void VulkanDevice::destroy(TimestampHeapHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanTimestampHeap item;
    if (timestampHeaps.remove(handle, &item)) {
        frames_[frameSlot_].garbage.queryPools.push_back(item.pool);
    }
}

void VulkanDevice::destroy(AccelStructHandle handle) {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    VulkanAccelStruct item;
    if (accelStructs.remove(handle, &item)) {
        frames_[frameSlot_].garbage.accelStructs.push_back(item);
    }
}

Result VulkanDevice::createBindlessSet() {
    if (!hasAny(caps_.features, Feature::Bindless)) return Result::Ok;
    VkDescriptorSetLayoutBinding bindings[kBindlessKinds] = {};
    VkDescriptorBindingFlags flags[kBindlessKinds] = {};
    VkDescriptorPoolSize sizes[kBindlessKinds] = {};
    for (size_t i = 0; i < kBindlessKinds; ++i) {
        bindings[i].binding = kBindless[i].binding;
        bindings[i].descriptorType = kBindless[i].type;
        bindings[i].descriptorCount = kBindlessCounts[i];
        bindings[i].stageFlags = VK_SHADER_STAGE_ALL;
        flags[i] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                   VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                   VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
        sizes[i] = {kBindless[i].type, kBindlessCounts[i]};
    }
    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {};
    flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flagsInfo.bindingCount = static_cast<uint32_t>(kBindlessKinds);
    flagsInfo.pBindingFlags = flags;
    VkDescriptorSetLayoutCreateInfo layoutInfo = {};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    Result result =
        check(vk.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &emptyLayout_),
              "vkCreateDescriptorSetLayout");
    if (result != Result::Ok) return result;
    layoutInfo.pNext = &flagsInfo;
    layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layoutInfo.bindingCount = static_cast<uint32_t>(kBindlessKinds);
    layoutInfo.pBindings = bindings;
    result = check(vk.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &bindlessLayout_),
                   "vkCreateDescriptorSetLayout");
    if (result != Result::Ok) return result;

    VkDescriptorPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = static_cast<uint32_t>(kBindlessKinds);
    poolInfo.pPoolSizes = sizes;
    result = check(vk.vkCreateDescriptorPool(device, &poolInfo, nullptr, &bindlessPool_),
                   "vkCreateDescriptorPool");
    if (result != Result::Ok) return result;
    VkDescriptorSetAllocateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool = bindlessPool_;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &bindlessLayout_;
    result = check(vk.vkAllocateDescriptorSets(device, &info, &bindlessSet_),
                   "vkAllocateDescriptorSets");
    if (result != Result::Ok) return result;
    setName(VK_OBJECT_TYPE_DESCRIPTOR_SET, reinterpret_cast<uint64_t>(bindlessSet_), "bindless");
    return Result::Ok;
}

BindlessIndex VulkanDevice::addBindless(BindlessKind kind, const VkDescriptorBufferInfo* buffer,
                                        const VkDescriptorImageInfo* image) {
    const auto which = static_cast<size_t>(kind);
    BindlessArray& array = bindlessArrays_[which];
    BindlessIndex result;
    if (!bindlessSet_ || (array.free.empty() && array.used == kBindlessCounts[which])) {
        log(LogLevel::Error, "bindlessIndex() needs Feature::Bindless and a free slot");
        return result;
    }
    if (array.free.empty()) {
        result.value = array.used++;
    } else {
        result.value = array.free.back();
        array.free.pop_back();
    }
    VkWriteDescriptorSet write = {};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = bindlessSet_;
    write.dstBinding = kBindless[which].binding;
    write.dstArrayElement = static_cast<uint32_t>(result.value);
    write.descriptorCount = 1;
    write.descriptorType = kBindless[which].type;
    write.pBufferInfo = buffer;
    write.pImageInfo = image;
    vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    return result;
}

BindlessIndex VulkanDevice::bindlessIndex(TextureViewHandle handle, bool writable) {
    VulkanTextureView* view = views.get(handle);
    if (!view) {
        log(LogLevel::Error, "bindlessIndex() got a view that doesn't exist");
        return {};
    }
    uint32_t& known = writable ? view->bindlessWrite : view->bindlessRead;
    if (known != kNoIndex) return {known};
    VkDescriptorImageInfo info = {};
    info.imageView = view->view;
    info.imageLayout = writable ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
    const BindlessIndex index = addBindless(
        writable ? BindlessKind::StorageTexture : BindlessKind::SampledTexture, nullptr, &info);
    if (index) known = static_cast<uint32_t>(index.value);
    return index;
}

BindlessIndex VulkanDevice::bindlessIndex(SamplerHandle handle) {
    VulkanSampler* sampler = samplers.get(handle);
    if (!sampler) {
        log(LogLevel::Error, "bindlessIndex() got a sampler that doesn't exist");
        return {};
    }
    if (sampler->bindless != kNoIndex) return {sampler->bindless};
    VkDescriptorImageInfo info = {};
    info.sampler = sampler->sampler;
    const BindlessIndex index = addBindless(BindlessKind::Sampler, nullptr, &info);
    if (index) sampler->bindless = static_cast<uint32_t>(index.value);
    return index;
}

// one descriptor does for every stride, and for reading and writing
BindlessIndex VulkanDevice::bindlessIndex(BufferHandle handle, uint32_t /*structStride*/,
                                          bool /*writable*/) {
    VulkanBuffer* buffer = buffers.get(handle);
    if (!buffer) {
        log(LogLevel::Error, "bindlessIndex() got a buffer that doesn't exist");
        return {};
    }
    if (buffer->bindless != kNoIndex) return {buffer->bindless};
    const VkDescriptorBufferInfo info = {buffer->buffer, 0, VK_WHOLE_SIZE};
    const BindlessIndex index = addBindless(BindlessKind::StorageBuffer, &info, nullptr);
    if (index) buffer->bindless = static_cast<uint32_t>(index.value);
    return index;
}

}
