#include <algorithm>
#include <cstring>
#include <vector>

#include "vulkan/vulkan_internal.h"

namespace sameframe {

Result VulkanCommandList::init() {
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = device_.queueFamily;
    const Result result =
        device_.check(device_.vk.vkCreateCommandPool(device_.device, &poolInfo, nullptr, &pool_),
                      "vkCreateCommandPool");
    if (result != Result::Ok) return result;
    VkCommandBufferAllocateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    info.commandPool = pool_;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    return device_.check(device_.vk.vkAllocateCommandBuffers(device_.device, &info, &cmd_),
                         "vkAllocateCommandBuffers");
}

void VulkanCommandList::shutdown() {
    device_.vk.vkDestroyCommandPool(device_.device, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
}

Result VulkanCommandList::begin(const char* name) {
    device_.vk.vkResetCommandPool(device_.device, pool_, 0);
    VkCommandBufferBeginInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    const Result result =
        device_.check(device_.vk.vkBeginCommandBuffer(cmd_, &info), "vkBeginCommandBuffer");
    if (result != Result::Ok) return result;
    device_.setName(VK_OBJECT_TYPE_COMMAND_BUFFER, reinterpret_cast<uint64_t>(cmd_), name);
    state_ = State::Recording;
    failed_ = false;
    wroteReadback_ = false;
    pipeline_ = {};
    return Result::Ok;
}

Result VulkanCommandList::finish() {
    if (state_ != State::Recording) {
        error("a list can only be submitted once, with every pass ended");
        return Result::InvalidArgument;
    }
    if (wroteReadback_) {
        VkMemoryBarrier2 toHost = {};
        toHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        toHost.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        toHost.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        toHost.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        toHost.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        info.memoryBarrierCount = 1;
        info.pMemoryBarriers = &toHost;
        device_.vk.vkCmdPipelineBarrier2(cmd_, &info);
    }
    state_ = State::Idle;
    const Result result = device_.check(device_.vk.vkEndCommandBuffer(cmd_), "vkEndCommandBuffer");
    return failed_ ? Result::InvalidArgument : result;
}

void VulkanCommandList::error(const char* message) {
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s", message);
}

bool VulkanCommandList::require(State state, const char* call) {
    if (state_ == state) return true;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s called in the wrong kind of pass", call);
    return false;
}

VkBuffer VulkanCommandList::buffer(BufferHandle handle, const char* call) {
    const VulkanBuffer* found = device_.buffers.get(handle);
    if (found) return found->buffer;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s got a buffer that doesn't exist", call);
    return VK_NULL_HANDLE;
}

void VulkanCommandList::copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src,
                                   uint64_t srcOffset, uint64_t size) {
    if (!require(State::Recording, "copyBuffer()")) return;
    VkBuffer from = buffer(src, "copyBuffer()");
    VkBuffer to = buffer(dst, "copyBuffer()");
    if (!from || !to) return;
    const VkBufferCopy region = {srcOffset, dstOffset, size};
    device_.vk.vkCmdCopyBuffer(cmd_, from, to, 1, &region);
    if (device_.buffers.get(dst)->memory == Memory::Readback) wroteReadback_ = true;
}

void VulkanCommandList::recordCopy(const BufferTextureCopy& copy, bool toTexture) {
    if (!require(State::Recording, "a texture copy")) return;
    VkBuffer data = buffer(copy.buffer, "a texture copy");
    const VulkanTexture* texture = device_.textures.get(copy.texture);
    if (!texture) error("a texture copy got a texture that doesn't exist");
    if (!data || !texture) return;

    const uint32_t texelBytes = bytesPerTexel(texture->format);
    if (texelBytes == 0 || copy.bytesPerRow % kTextureRowAlignment != 0) {
        error("bytesPerRow must be a multiple of kTextureRowAlignment");
        return;
    }
    VkBufferImageCopy region = {};
    region.bufferOffset = copy.bufferOffset;
    region.bufferRowLength = copy.bytesPerRow / texelBytes;
    region.bufferImageHeight = copy.rowsPerImage;
    region.imageSubresource.aspectMask = aspectOf(texture->format);
    region.imageSubresource.mipLevel = copy.mip;
    region.imageSubresource.baseArrayLayer = texture->is3D ? 0 : copy.origin.zOrLayer;
    region.imageSubresource.layerCount = texture->is3D ? 1 : copy.size.depthOrLayers;
    region.imageOffset = {static_cast<int32_t>(copy.origin.x), static_cast<int32_t>(copy.origin.y),
                          texture->is3D ? static_cast<int32_t>(copy.origin.zOrLayer) : 0};
    region.imageExtent = {copy.size.width, copy.size.height,
                          texture->is3D ? copy.size.depthOrLayers : 1};
    if (toTexture) {
        device_.vk.vkCmdCopyBufferToImage(cmd_, data, texture->image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        return;
    }
    device_.vk.vkCmdCopyImageToBuffer(cmd_, texture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      data, 1, &region);
    if (device_.buffers.get(copy.buffer)->memory == Memory::Readback) wroteReadback_ = true;
}

void VulkanCommandList::copyBufferToTexture(const BufferTextureCopy& copy) {
    recordCopy(copy, true);
}

void VulkanCommandList::copyTextureToBuffer(const BufferTextureCopy& copy) {
    recordCopy(copy, false);
}

// 0 after an error
VkDeviceAddress VulkanCommandList::writeInstances(Span<const AccelInstance> instances) {
    // an empty scene still needs a real address
    const TransientAlloc memory = allocTransient(
        std::max<uint64_t>(instances.count, 1) * sizeof(VkAccelerationStructureInstanceKHR),
        kUniformAlignment);
    if (!memory.cpu) {
        error("buildAccelStructs() ran out of transient memory");
        return 0;
    }
    auto* out = static_cast<VkAccelerationStructureInstanceKHR*>(memory.cpu);
    for (const AccelInstance& item : instances) {
        const VulkanAccelStruct* bottom = device_.accelStructs.get(item.bottomLevel);
        if (!bottom || bottom->maxInstances > 0) {
            error("buildAccelStructs() got an instance without a live bottom level");
            return 0;
        }
        VkAccelerationStructureInstanceKHR native = {};
        std::memcpy(&native.transform, item.worldFromLocal, sizeof(native.transform));
        native.instanceCustomIndex = item.id & 0xffffff;
        native.mask = item.mask;
        // the default is clockwise, but as seen in left-handed space, so it's what we want
        native.flags =
            item.doubleSided ? VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR : 0;
        native.accelerationStructureReference = bottom->address;
        std::memcpy(out++, &native, sizeof(native));
    }
    return device_.address(device_.buffers.get(memory.buffer)->buffer) + memory.offset;
}

// builds wait for earlier builds and rays, and everything later waits for the builds
void VulkanCommandList::waitForAccelStructs(bool built) {
    constexpr VkPipelineStageFlags2 kBuild =
        VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    constexpr VkPipelineStageFlags2 kShaders = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT |
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    constexpr VkAccessFlags2 kRead = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    constexpr VkAccessFlags2 kWrite = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    VkMemoryBarrier2 memory = {};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    memory.srcStageMask = built ? kBuild : kBuild | kShaders;
    memory.srcAccessMask = kWrite;
    memory.dstStageMask = built ? kBuild | kShaders : kBuild;
    memory.dstAccessMask = built ? kRead : kRead | kWrite;
    VkDependencyInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &memory;
    device_.vk.vkCmdPipelineBarrier2(cmd_, &info);
}

void VulkanCommandList::buildAccelStructs(Span<const AccelBuild> builds) {
    if (!require(State::Recording, "buildAccelStructs()") || builds.count == 0) return;
    // copies, as the instances are only known now
    std::vector<VulkanAccelStruct> targets;
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> ranges;
    targets.reserve(builds.count);
    for (const AccelBuild& build : builds) {
        const VulkanAccelStruct* found = device_.accelStructs.get(build.target);
        const VulkanBuffer* scratch = device_.buffers.get(build.scratch);
        if (!found || !scratch || build.scratchOffset % kAccelScratchAlignment != 0 ||
            build.scratchOffset + found->scratchBytes > scratch->size ||
            build.instances.count > found->maxInstances) {
            error("buildAccelStructs() needs a live target, enough scratch and room for instances");
            return;
        }
        VulkanAccelStruct& target = targets.emplace_back(*found);
        const bool top = target.maxInstances > 0;
        if (top) {
            target.ranges[0].primitiveCount = static_cast<uint32_t>(build.instances.count);
            const VkDeviceAddress instances = writeInstances(build.instances);
            if (instances == 0) return;
            target.geometry[0].geometry.instances.data.deviceAddress = instances;
        }
        VkAccelerationStructureBuildGeometryInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        info.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                        : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.dstAccelerationStructure = target.native;
        info.geometryCount = static_cast<uint32_t>(target.geometry.size());
        info.pGeometries = target.geometry.data();
        info.scratchData.deviceAddress = device_.address(scratch->buffer) + build.scratchOffset;
        infos.push_back(info);
        ranges.push_back(target.ranges.data());
    }
    waitForAccelStructs(false);
    device_.vk.vkCmdBuildAccelerationStructuresKHR(cmd_, static_cast<uint32_t>(infos.size()),
                                                   infos.data(), ranges.data());
    waitForAccelStructs(true);
}

void VulkanCommandList::barrier(Span<const BufferBarrier> buffers,
                                Span<const TextureBarrier> textures) {
    if (state_ != State::Recording && state_ != State::ComputePass) {
        error("barrier() isn't allowed inside a render pass");
        return;
    }
    // a memory barrier costs the same as a buffer barrier when there's one queue
    VkMemoryBarrier2 memory = {};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    for (const BufferBarrier& item : buffers) {
        const AccessInfo before = accessInfo(item.before, true);
        const AccessInfo after = accessInfo(item.after, false);
        memory.srcStageMask |= before.stages;
        memory.srcAccessMask |= before.access;
        memory.dstStageMask |= after.stages;
        memory.dstAccessMask |= after.access;
    }

    constexpr size_t kBatch = 16;
    VkImageMemoryBarrier2 images[kBatch];
    size_t done = 0;
    do {
        uint32_t count = 0;
        for (; done < textures.count && count < kBatch; ++done) {
            const TextureBarrier& item = textures[done];
            const VulkanTexture* texture = device_.textures.get(item.texture);
            if (!texture) {
                error("barrier() got a texture that doesn't exist");
                continue;
            }
            const AccessInfo before = accessInfo(item.before, true);
            const AccessInfo after = accessInfo(item.after, false);
            VkImageMemoryBarrier2& image = images[count++];
            image = {};
            image.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            image.srcStageMask = before.stages;
            image.srcAccessMask = before.access;
            image.dstStageMask = after.stages;
            image.dstAccessMask = after.access;
            image.oldLayout = before.layout;
            image.newLayout = after.layout;
            image.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            image.image = texture->image;
            image.subresourceRange.aspectMask = aspectOf(texture->format);
            image.subresourceRange.baseMipLevel = item.baseMip;
            image.subresourceRange.levelCount =
                item.mipCount == kRemaining ? VK_REMAINING_MIP_LEVELS : item.mipCount;
            image.subresourceRange.baseArrayLayer = item.baseLayer;
            image.subresourceRange.layerCount =
                item.layerCount == kRemaining ? VK_REMAINING_ARRAY_LAYERS : item.layerCount;
        }
        VkDependencyInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        info.memoryBarrierCount = buffers.count > 0 ? 1 : 0;
        info.pMemoryBarriers = &memory;
        info.imageMemoryBarrierCount = count;
        info.pImageMemoryBarriers = images;
        device_.vk.vkCmdPipelineBarrier2(cmd_, &info);
    } while (done < textures.count);
}

void VulkanCommandList::beginTimestamps(const PassTimestamps& timestamps) {
    timestamps_ = timestamps;
    if (!timestamps.heap) return;
    const VulkanTimestampHeap* heap = device_.timestampHeaps.get(timestamps.heap);
    if (!heap || timestamps.beginIndex >= heap->count || timestamps.endIndex >= heap->count) {
        error("pass timestamps are outside their heap");
        timestamps_.heap = {};
        return;
    }
    device_.vk.vkCmdResetQueryPool(cmd_, heap->pool, timestamps.beginIndex, 1);
    device_.vk.vkCmdResetQueryPool(cmd_, heap->pool, timestamps.endIndex, 1);
    writeTimestamp(heap->pool, timestamps.beginIndex);
}

void VulkanCommandList::endTimestamps() {
    const VulkanTimestampHeap* heap = device_.timestampHeaps.get(timestamps_.heap);
    if (!heap) return;
    writeTimestamp(heap->pool, timestamps_.endIndex);
}

void VulkanCommandList::writeTimestamp(VkQueryPool pool, uint32_t index) {
    // KosmicKrisp gives every timestamp in a Metal pass the same time, so each needs its own pass
    if (device_.splitsTimestamps) {
        VkMemoryBarrier2 all = {};
        all.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        all.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        all.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        all.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        all.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        barrier.memoryBarrierCount = 1;
        barrier.pMemoryBarriers = &all;
        device_.vk.vkCmdPipelineBarrier2(cmd_, &barrier);
        VkRenderingInfo empty = {};
        empty.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        empty.renderArea.extent = {1, 1};
        empty.layerCount = 1;
        device_.vk.vkCmdBeginRendering(cmd_, &empty);
    }
    device_.vk.vkCmdWriteTimestamp2(cmd_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, index);
    if (device_.splitsTimestamps) device_.vk.vkCmdEndRendering(cmd_);
}

void VulkanCommandList::beginComputePass(const ComputePassDesc& desc) {
    if (!require(State::Recording, "beginComputePass()")) return;
    pushDebugGroup(desc.name);
    beginTimestamps(desc.timestamps);
    pipeline_ = {};
    state_ = State::ComputePass;
}

void VulkanCommandList::endComputePass() {
    if (!require(State::ComputePass, "endComputePass()")) return;
    endTimestamps();
    popDebugGroup();
    state_ = State::Recording;
}

void VulkanCommandList::beginRenderPass(const RenderPassDesc& desc) {
    if (!require(State::Recording, "beginRenderPass()")) return;
    if (desc.colors.count > kMaxColorTargets) {
        error("a render pass has too many colour targets");
        return;
    }
    constexpr VkAttachmentLoadOp kLoad[] = {VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                            VK_ATTACHMENT_LOAD_OP_DONT_CARE};
    constexpr VkAttachmentStoreOp kStore[] = {VK_ATTACHMENT_STORE_OP_STORE,
                                              VK_ATTACHMENT_STORE_OP_DONT_CARE};
    uint32_t width = UINT32_MAX;
    uint32_t height = UINT32_MAX;
    VkRenderingAttachmentInfo colors[kMaxColorTargets];
    for (size_t i = 0; i < desc.colors.count; ++i) {
        const ColorAttachment& item = desc.colors[i];
        const VulkanTextureView* view = device_.views.get(item.view);
        const VulkanTextureView* resolve = device_.views.get(item.resolve);
        if (!view || (item.resolve && !resolve)) {
            error("a render pass got a view that doesn't exist");
            return;
        }
        VkRenderingAttachmentInfo& color = colors[i];
        color = {};
        color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color.imageView = view->view;
        color.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        color.loadOp = kLoad[static_cast<size_t>(item.load)];
        color.storeOp = kStore[static_cast<size_t>(item.store)];
        std::copy(std::begin(item.clear), std::end(item.clear), color.clearValue.color.float32);
        if (resolve) {
            color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            color.resolveImageView = resolve->view;
            color.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        }
        width = std::min(width, view->width);
        height = std::min(height, view->height);
    }

    VkRenderingAttachmentInfo depth = {};
    depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    const VulkanTextureView* depthView = device_.views.get(desc.depth.view);
    if (desc.depth.view && !depthView) {
        error("a render pass got a depth view that doesn't exist");
        return;
    }
    if (depthView) {
        depth.imageView = depthView->view;
        depth.imageLayout = desc.depth.readOnly ? VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL
                                                : VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        depth.loadOp = kLoad[static_cast<size_t>(desc.depth.load)];
        depth.storeOp = desc.depth.readOnly ? VK_ATTACHMENT_STORE_OP_NONE
                                            : kStore[static_cast<size_t>(desc.depth.store)];
        depth.clearValue.depthStencil.depth = desc.depth.clear;
        width = std::min(width, depthView->width);
        height = std::min(height, depthView->height);
    }
    if (width == UINT32_MAX) {
        error("a render pass needs at least one target");
        return;
    }

    pushDebugGroup(desc.name);
    beginTimestamps(desc.timestamps);
    VkRenderingInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea.extent = {width, height};
    info.layerCount = 1;
    info.colorAttachmentCount = static_cast<uint32_t>(desc.colors.count);
    info.pColorAttachments = colors;
    info.pDepthAttachment = depthView ? &depth : nullptr;
    device_.vk.vkCmdBeginRendering(cmd_, &info);
    pipeline_ = {};
    state_ = State::RenderPass;
    setViewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
    setScissor(0, 0, width, height);
}

void VulkanCommandList::endRenderPass() {
    if (!require(State::RenderPass, "endRenderPass()")) return;
    device_.vk.vkCmdEndRendering(cmd_);
    endTimestamps();
    popDebugGroup();
    state_ = State::Recording;
}

void VulkanCommandList::setPipeline(PipelineHandle pipeline) {
    const VulkanPipeline* found = device_.pipelines.get(pipeline);
    if (!found) {
        error("setPipeline() got a pipeline that doesn't exist");
        return;
    }
    const bool compute = found->bindPoint == VK_PIPELINE_BIND_POINT_COMPUTE;
    if (!require(compute ? State::ComputePass : State::RenderPass, "setPipeline()")) return;
    pipeline_ = *found;
    device_.vk.vkCmdBindPipeline(cmd_, found->bindPoint, found->pipeline);
    if (!found->bindless) return;
    VkDescriptorSet set = device_.bindlessSet();
    device_.vk.vkCmdBindDescriptorSets(cmd_, found->bindPoint, found->layout, kMaxBindGroups, 1,
                                       &set, 0, nullptr);
}

void VulkanCommandList::setBindGroup(uint32_t index, BindGroupHandle group,
                                     Span<const uint32_t> dynamicOffsets) {
    const VulkanBindGroup* found = device_.groups.get(group);
    if (!found || !pipeline_.layout || found->dynamicCount != dynamicOffsets.count) {
        error("setBindGroup() needs a pipeline, a live group and one offset per dynamic buffer");
        return;
    }
    device_.vk.vkCmdBindDescriptorSets(cmd_, pipeline_.bindPoint, pipeline_.layout, index, 1,
                                       &found->set, static_cast<uint32_t>(dynamicOffsets.count),
                                       dynamicOffsets.data);
}

void VulkanCommandList::setPushConstants(const void* data, uint32_t size) {
    if (!pipeline_.layout) {
        error("setPushConstants() needs a pipeline first");
        return;
    }
    device_.vk.vkCmdPushConstants(cmd_, pipeline_.layout, pipeline_.pushConstantStages, 0, size,
                                  data);
}

void VulkanCommandList::dispatch(uint32_t x, uint32_t y, uint32_t z) {
    if (!require(State::ComputePass, "dispatch()")) return;
    device_.vk.vkCmdDispatch(cmd_, x, y, z);
}

void VulkanCommandList::dispatchIndirect(BufferHandle args, uint64_t offset) {
    if (!require(State::ComputePass, "dispatchIndirect()")) return;
    VkBuffer source = buffer(args, "dispatchIndirect()");
    if (source) device_.vk.vkCmdDispatchIndirect(cmd_, source, offset);
}

void VulkanCommandList::setViewport(float x, float y, float width, float height) {
    // a negative height puts Y up, as on the other APIs
    const VkViewport viewport = {x, y + height, width, -height, 0.0f, 1.0f};
    device_.vk.vkCmdSetViewport(cmd_, 0, 1, &viewport);
}

void VulkanCommandList::setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    const VkRect2D scissor = {{static_cast<int32_t>(x), static_cast<int32_t>(y)}, {width, height}};
    device_.vk.vkCmdSetScissor(cmd_, 0, 1, &scissor);
}

void VulkanCommandList::setVertexBuffer(uint32_t slot, BufferHandle handle, uint64_t offset) {
    VkBuffer source = buffer(handle, "setVertexBuffer()");
    if (source) device_.vk.vkCmdBindVertexBuffers(cmd_, slot, 1, &source, &offset);
}

void VulkanCommandList::setIndexBuffer(BufferHandle handle, uint64_t offset, IndexType type) {
    VkBuffer source = buffer(handle, "setIndexBuffer()");
    const VkIndexType native =
        type == IndexType::Uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    if (source) device_.vk.vkCmdBindIndexBuffer(cmd_, source, offset, native);
}

void VulkanCommandList::draw(const DrawArgs& args) {
    if (!require(State::RenderPass, "draw()")) return;
    device_.vk.vkCmdDraw(cmd_, args.vertexCount, args.instanceCount, args.firstVertex,
                         args.firstInstance);
}

void VulkanCommandList::drawIndexed(const DrawIndexedArgs& args) {
    if (!require(State::RenderPass, "drawIndexed()")) return;
    device_.vk.vkCmdDrawIndexed(cmd_, args.indexCount, args.instanceCount, args.firstIndex,
                                args.baseVertex, args.firstInstance);
}

void VulkanCommandList::drawIndexedIndirect(BufferHandle args, uint64_t offset,
                                            uint32_t drawCount) {
    if (!require(State::RenderPass, "drawIndexedIndirect()")) return;
    VkBuffer source = buffer(args, "drawIndexedIndirect()");
    if (!source) return;
    device_.vk.vkCmdDrawIndexedIndirect(cmd_, source, offset, drawCount, sizeof(DrawIndexedArgs));
}

void VulkanCommandList::drawIndexedIndirectCount(BufferHandle args, uint64_t offset,
                                                 BufferHandle count, uint64_t countOffset,
                                                 uint32_t maxDraws) {
    if (!require(State::RenderPass, "drawIndexedIndirectCount()")) return;
    if (!hasAny(device_.caps().features, Feature::DrawIndirectCount)) {
        error("drawIndexedIndirectCount() needs Feature::DrawIndirectCount");
        return;
    }
    VkBuffer source = buffer(args, "drawIndexedIndirectCount()");
    VkBuffer counts = buffer(count, "drawIndexedIndirectCount()");
    if (!source || !counts) return;
    device_.vk.vkCmdDrawIndexedIndirectCount(cmd_, source, offset, counts, countOffset, maxDraws,
                                             sizeof(DrawIndexedArgs));
}

bool VulkanCommandList::requireMesh(const char* call) {
    if (!require(State::RenderPass, call)) return false;
    if (hasAny(device_.caps().features, Feature::MeshShader)) return true;
    error("drawing meshlets needs Feature::MeshShader");
    return false;
}

void VulkanCommandList::drawMesh(const DispatchArgs& args) {
    if (requireMesh("drawMesh()")) device_.vk.vkCmdDrawMeshTasksEXT(cmd_, args.x, args.y, args.z);
}

void VulkanCommandList::drawMeshIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) {
    if (!requireMesh("drawMeshIndirect()")) return;
    VkBuffer source = buffer(args, "drawMeshIndirect()");
    if (!source) return;
    device_.vk.vkCmdDrawMeshTasksIndirectEXT(cmd_, source, offset, drawCount, sizeof(DispatchArgs));
}

void VulkanCommandList::drawMeshIndirectCount(BufferHandle args, uint64_t offset,
                                              BufferHandle count, uint64_t countOffset,
                                              uint32_t maxDraws) {
    if (!requireMesh("drawMeshIndirectCount()")) return;
    if (!hasAny(device_.caps().features, Feature::DrawIndirectCount)) {
        error("drawMeshIndirectCount() needs Feature::DrawIndirectCount");
        return;
    }
    VkBuffer source = buffer(args, "drawMeshIndirectCount()");
    VkBuffer counts = buffer(count, "drawMeshIndirectCount()");
    if (!source || !counts) return;
    device_.vk.vkCmdDrawMeshTasksIndirectCountEXT(cmd_, source, offset, counts, countOffset,
                                                  maxDraws, sizeof(DispatchArgs));
}

TransientAlloc VulkanCommandList::allocTransient(uint64_t size, uint32_t alignment) {
    return device_.allocTransient(size, alignment);
}

void VulkanCommandList::pushDebugGroup(const char* name) {
    if (!device_.hasDebugUtils) return;
    VkDebugUtilsLabelEXT label = {};
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = name;
    vkCmdBeginDebugUtilsLabelEXT(cmd_, &label);
}

void VulkanCommandList::popDebugGroup() {
    if (device_.hasDebugUtils) vkCmdEndDebugUtilsLabelEXT(cmd_);
}

}
