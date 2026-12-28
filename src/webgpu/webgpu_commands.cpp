#include <algorithm>

#include "webgpu/webgpu_internal.h"

namespace sameframe {

namespace {

// WebGPU has no DontCare, and clearing is the cheaper of the two
WGPULoadOp toWebgpu(LoadOp op) { return op == LoadOp::Load ? WGPULoadOp_Load : WGPULoadOp_Clear; }

WGPUStoreOp toWebgpu(StoreOp op) {
    return op == StoreOp::Store ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
}

}

void WebgpuCommandList::reset() {
    if (compute_) wgpuComputePassEncoderRelease(compute_);
    if (render_) wgpuRenderPassEncoderRelease(render_);
    if (encoder_) wgpuCommandEncoderRelease(encoder_);
    compute_ = nullptr;
    render_ = nullptr;
    encoder_ = nullptr;
    state_ = State::Idle;
}

Result WebgpuCommandList::begin(const char* name) {
    reset();
    WGPUCommandEncoderDescriptor info = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
    info.label = sameframe::toWebgpu(name);
    encoder_ = wgpuDeviceCreateCommandEncoder(device_.device, &info);
    if (!encoder_) return Result::OutOfMemory;
    state_ = State::Recording;
    failed_ = false;
    hasPipeline_ = false;
    transientRanges_.clear();
    return Result::Ok;
}

Result WebgpuCommandList::finish(WGPUCommandBuffer* out) {
    if (state_ != State::Recording) {
        error("a list can only be submitted once, with every pass ended");
        return Result::InvalidArgument;
    }
    if (!failed_) *out = wgpuCommandEncoderFinish(encoder_, nullptr);
    reset();
    return *out ? Result::Ok : Result::InvalidArgument;
}

void WebgpuCommandList::error(const char* message) {
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s", message);
}

bool WebgpuCommandList::require(State state, const char* call) {
    if (state_ == state) return true;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s called in the wrong kind of pass", call);
    return false;
}

WGPUBuffer WebgpuCommandList::buffer(BufferHandle handle, const char* call) {
    const WebgpuBuffer* found = device_.buffers.get(handle);
    if (found) return found->buffer;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s got a buffer that doesn't exist", call);
    return nullptr;
}

void WebgpuCommandList::copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src,
                                   uint64_t srcOffset, uint64_t size) {
    if (!require(State::Recording, "copyBuffer()")) return;
    WGPUBuffer from = buffer(src, "copyBuffer()");
    WGPUBuffer to = buffer(dst, "copyBuffer()");
    if (!from || !to) return;
    wgpuCommandEncoderCopyBufferToBuffer(encoder_, from, srcOffset, to, dstOffset, size);
}

bool WebgpuCommandList::textureCopy(const BufferTextureCopy& copy, WGPUTexelCopyBufferInfo* data,
                                    WGPUTexelCopyTextureInfo* texture) {
    if (!require(State::Recording, "a texture copy")) return false;
    const WebgpuTexture* found = device_.textures.get(copy.texture);
    if (!found) error("a texture copy got a texture that doesn't exist");
    *data = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    data->buffer = buffer(copy.buffer, "a texture copy");
    if (!found || !data->buffer) return false;
    data->layout.offset = copy.bufferOffset;
    data->layout.bytesPerRow = copy.bytesPerRow;
    // 0 means tightly packed
    data->layout.rowsPerImage = copy.rowsPerImage == 0 ? copy.size.height : copy.rowsPerImage;
    *texture = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    texture->texture = found->texture;
    texture->mipLevel = copy.mip;
    texture->origin = {copy.origin.x, copy.origin.y, copy.origin.zOrLayer};
    return true;
}

void WebgpuCommandList::copyBufferToTexture(const BufferTextureCopy& copy) {
    WGPUTexelCopyBufferInfo data;
    WGPUTexelCopyTextureInfo texture;
    if (!textureCopy(copy, &data, &texture)) return;
    const WGPUExtent3D size = {copy.size.width, copy.size.height, copy.size.depthOrLayers};
    wgpuCommandEncoderCopyBufferToTexture(encoder_, &data, &texture, &size);
}

void WebgpuCommandList::copyTextureToBuffer(const BufferTextureCopy& copy) {
    WGPUTexelCopyBufferInfo data;
    WGPUTexelCopyTextureInfo texture;
    if (!textureCopy(copy, &data, &texture)) return;
    const WGPUExtent3D size = {copy.size.width, copy.size.height, copy.size.depthOrLayers};
    wgpuCommandEncoderCopyTextureToBuffer(encoder_, &texture, &data, &size);
}

void WebgpuCommandList::buildAccelStructs(Span<const AccelBuild> /*builds*/) {
    error("WebGPU has no ray tracing");
}

// WebGPU works out its own barriers, so this only checks them
void WebgpuCommandList::barrier(Span<const BufferBarrier> buffers,
                                Span<const TextureBarrier> textures) {
    if (state_ != State::Recording && state_ != State::ComputePass) {
        error("barrier() isn't allowed inside a render pass");
        return;
    }
    for (const BufferBarrier& item : buffers) buffer(item.buffer, "barrier()");
    for (const TextureBarrier& item : textures) {
        if (!device_.textures.get(item.texture)) {
            error("barrier() got a texture that doesn't exist");
        }
    }
}

WGPUPassTimestampWrites WebgpuCommandList::timestampWrites(const PassTimestamps& timestamps) {
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    if (!timestamps.heap) return writes;
    const WebgpuTimestampHeap* heap = device_.timestampHeaps.get(timestamps.heap);
    if (!heap || timestamps.beginIndex >= heap->count || timestamps.endIndex >= heap->count) {
        error("pass timestamps are outside their heap");
        return writes;
    }
    writes.querySet = heap->set;
    writes.beginningOfPassWriteIndex = timestamps.beginIndex;
    writes.endOfPassWriteIndex = timestamps.endIndex;
    return writes;
}

void WebgpuCommandList::beginComputePass(const ComputePassDesc& desc) {
    if (!require(State::Recording, "beginComputePass()")) return;
    const WGPUPassTimestampWrites writes = timestampWrites(desc.timestamps);
    WGPUComputePassDescriptor info = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    info.label = sameframe::toWebgpu(desc.name);
    if (writes.querySet) info.timestampWrites = &writes;
    compute_ = wgpuCommandEncoderBeginComputePass(encoder_, &info);
    hasPipeline_ = false;
    state_ = State::ComputePass;
}

void WebgpuCommandList::endComputePass() {
    if (!require(State::ComputePass, "endComputePass()")) return;
    wgpuComputePassEncoderEnd(compute_);
    wgpuComputePassEncoderRelease(compute_);
    compute_ = nullptr;
    state_ = State::Recording;
}

void WebgpuCommandList::beginRenderPass(const RenderPassDesc& desc) {
    if (!require(State::Recording, "beginRenderPass()")) return;
    if (desc.colors.count > kMaxColorTargets) {
        error("a render pass has too many colour targets");
        return;
    }
    WGPURenderPassColorAttachment colors[kMaxColorTargets];
    for (size_t i = 0; i < desc.colors.count; ++i) {
        const ColorAttachment& item = desc.colors[i];
        const WebgpuTextureView* view = device_.views.get(item.view);
        const WebgpuTextureView* resolve = device_.views.get(item.resolve);
        if (!view || (item.resolve && !resolve)) {
            error("a render pass got a view that doesn't exist");
            return;
        }
        colors[i] = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        colors[i].view = view->view;
        colors[i].resolveTarget = resolve ? resolve->view : nullptr;
        colors[i].loadOp = toWebgpu(item.load);
        colors[i].storeOp = toWebgpu(item.store);
        colors[i].clearValue = {item.clear[0], item.clear[1], item.clear[2], item.clear[3]};
    }
    const WebgpuTextureView* depthView = device_.views.get(desc.depth.view);
    if (desc.depth.view && !depthView) {
        error("a render pass got a depth view that doesn't exist");
        return;
    }
    if (desc.colors.count == 0 && !depthView) {
        error("a render pass needs at least one target");
        return;
    }
    WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    if (depthView) {
        depth.view = depthView->view;
        depth.depthReadOnly = desc.depth.readOnly ? WGPU_TRUE : WGPU_FALSE;
        if (!desc.depth.readOnly) {
            depth.depthLoadOp = toWebgpu(desc.depth.load);
            depth.depthStoreOp = toWebgpu(desc.depth.store);
            depth.depthClearValue = desc.depth.clear;
        }
    }

    const WGPUPassTimestampWrites writes = timestampWrites(desc.timestamps);
    WGPURenderPassDescriptor info = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    info.label = sameframe::toWebgpu(desc.name);
    info.colorAttachmentCount = desc.colors.count;
    info.colorAttachments = colors;
    info.depthStencilAttachment = depthView ? &depth : nullptr;
    if (writes.querySet) info.timestampWrites = &writes;
    render_ = wgpuCommandEncoderBeginRenderPass(encoder_, &info);
    hasPipeline_ = false;
    state_ = State::RenderPass;
}

void WebgpuCommandList::endRenderPass() {
    if (!require(State::RenderPass, "endRenderPass()")) return;
    wgpuRenderPassEncoderEnd(render_);
    wgpuRenderPassEncoderRelease(render_);
    render_ = nullptr;
    state_ = State::Recording;
}

void WebgpuCommandList::setPipeline(PipelineHandle pipeline) {
    const WebgpuPipeline* found = device_.pipelines.get(pipeline);
    if (!found || found->status != Result::Ok) {
        error("setPipeline() got a pipeline that doesn't exist or isn't ready");
        return;
    }
    if (!require(found->compute ? State::ComputePass : State::RenderPass, "setPipeline()")) return;
    hasPipeline_ = true;
    if (found->compute) {
        wgpuComputePassEncoderSetPipeline(compute_, found->compute);
    } else {
        wgpuRenderPassEncoderSetPipeline(render_, found->render);
    }
}

void WebgpuCommandList::setBindGroup(uint32_t index, BindGroupHandle group,
                                     Span<const uint32_t> dynamicOffsets) {
    const WebgpuBindGroup* found = device_.groups.get(group);
    if (!found || !hasPipeline_ || found->dynamicCount != dynamicOffsets.count) {
        error("setBindGroup() needs a pipeline, a live group and one offset per dynamic buffer");
        return;
    }
    if (compute_) {
        wgpuComputePassEncoderSetBindGroup(compute_, index, found->group, dynamicOffsets.count,
                                           dynamicOffsets.data);
    } else if (render_) {
        wgpuRenderPassEncoderSetBindGroup(render_, index, found->group, dynamicOffsets.count,
                                          dynamicOffsets.data);
    }
}

void WebgpuCommandList::setPushConstants(const void* data, uint32_t size) {
    if (!hasPipeline_) {
        error("setPushConstants() needs a pipeline first");
        return;
    }
    if (compute_) wgpuComputePassEncoderSetImmediates(compute_, 0, data, size);
    if (render_) wgpuRenderPassEncoderSetImmediates(render_, 0, data, size);
}

void WebgpuCommandList::dispatch(uint32_t x, uint32_t y, uint32_t z) {
    if (!require(State::ComputePass, "dispatch()")) return;
    wgpuComputePassEncoderDispatchWorkgroups(compute_, x, y, z);
}

void WebgpuCommandList::dispatchIndirect(BufferHandle args, uint64_t offset) {
    if (!require(State::ComputePass, "dispatchIndirect()")) return;
    WGPUBuffer source = buffer(args, "dispatchIndirect()");
    if (source) wgpuComputePassEncoderDispatchWorkgroupsIndirect(compute_, source, offset);
}

void WebgpuCommandList::setViewport(float x, float y, float width, float height) {
    if (!require(State::RenderPass, "setViewport()")) return;
    wgpuRenderPassEncoderSetViewport(render_, x, y, width, height, 0.0f, 1.0f);
}

void WebgpuCommandList::setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (!require(State::RenderPass, "setScissor()")) return;
    wgpuRenderPassEncoderSetScissorRect(render_, x, y, width, height);
}

void WebgpuCommandList::setVertexBuffer(uint32_t slot, BufferHandle handle, uint64_t offset) {
    if (!require(State::RenderPass, "setVertexBuffer()")) return;
    WGPUBuffer source = buffer(handle, "setVertexBuffer()");
    if (!source) return;
    wgpuRenderPassEncoderSetVertexBuffer(render_, slot, source, offset, WGPU_WHOLE_SIZE);
}

void WebgpuCommandList::setIndexBuffer(BufferHandle handle, uint64_t offset, IndexType type) {
    if (!require(State::RenderPass, "setIndexBuffer()")) return;
    WGPUBuffer source = buffer(handle, "setIndexBuffer()");
    const WGPUIndexFormat format =
        type == IndexType::Uint16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
    if (!source) return;
    wgpuRenderPassEncoderSetIndexBuffer(render_, source, format, offset, WGPU_WHOLE_SIZE);
}

void WebgpuCommandList::draw(const DrawArgs& args) {
    if (!require(State::RenderPass, "draw()")) return;
    wgpuRenderPassEncoderDraw(render_, args.vertexCount, args.instanceCount, args.firstVertex,
                              args.firstInstance);
}

void WebgpuCommandList::drawIndexed(const DrawIndexedArgs& args) {
    if (!require(State::RenderPass, "drawIndexed()")) return;
    wgpuRenderPassEncoderDrawIndexed(render_, args.indexCount, args.instanceCount, args.firstIndex,
                                     args.baseVertex, args.firstInstance);
}

void WebgpuCommandList::drawIndexedIndirect(BufferHandle args, uint64_t offset,
                                            uint32_t drawCount) {
    if (!require(State::RenderPass, "drawIndexedIndirect()")) return;
    WGPUBuffer source = buffer(args, "drawIndexedIndirect()");
    if (!source) return;
    for (uint32_t i = 0; i < drawCount; ++i) {
        wgpuRenderPassEncoderDrawIndexedIndirect(render_, source,
                                                 offset + i * sizeof(DrawIndexedArgs));
    }
}

void WebgpuCommandList::drawIndexedIndirectCount(BufferHandle args, uint64_t offset,
                                                 BufferHandle count, uint64_t countOffset,
                                                 uint32_t maxDraws) {
    if (!require(State::RenderPass, "drawIndexedIndirectCount()")) return;
    if (!hasAny(device_.caps().features, Feature::DrawIndirectCount)) {
        error("drawIndexedIndirectCount() needs Feature::DrawIndirectCount");
        return;
    }
    WGPUBuffer source = buffer(args, "drawIndexedIndirectCount()");
    WGPUBuffer counts = buffer(count, "drawIndexedIndirectCount()");
    if (!source || !counts) return;
    wgpuRenderPassEncoderMultiDrawIndexedIndirect(render_, source, offset, maxDraws, counts,
                                                  countOffset);
}

void WebgpuCommandList::drawMesh(const DispatchArgs& /*args*/) {
    error("WebGPU has no mesh shaders");
}

void WebgpuCommandList::drawMeshIndirect(BufferHandle /*args*/, uint64_t /*offset*/,
                                         uint32_t /*drawCount*/) {
    error("WebGPU has no mesh shaders");
}

void WebgpuCommandList::drawMeshIndirectCount(BufferHandle /*args*/, uint64_t /*offset*/,
                                              BufferHandle /*count*/, uint64_t /*countOffset*/,
                                              uint32_t /*maxDraws*/) {
    error("WebGPU has no mesh shaders");
}

TransientAlloc WebgpuCommandList::allocTransient(uint64_t size, uint32_t alignment) {
    // uploads work in whole words
    size = (size + 3) / 4 * 4;
    uint64_t previousEnd = 0;
    const TransientAlloc result =
        device_.allocTransient(size, std::max(alignment, 4u), &previousEnd);
    if (!result.cpu) return result;
    const uint64_t end = result.offset + size;
    // follows on from this list's last one, so one upload can cover both
    if (!transientRanges_.empty() && transientRanges_.back().end == previousEnd) {
        transientRanges_.back().end = end;
    } else {
        transientRanges_.push_back({result.offset, end});
    }
    return result;
}

void WebgpuCommandList::pushDebugGroup(const char* name) {
    const WGPUStringView label = sameframe::toWebgpu(name);
    if (compute_) {
        wgpuComputePassEncoderPushDebugGroup(compute_, label);
    } else if (render_) {
        wgpuRenderPassEncoderPushDebugGroup(render_, label);
    } else if (encoder_) {
        wgpuCommandEncoderPushDebugGroup(encoder_, label);
    }
}

void WebgpuCommandList::popDebugGroup() {
    if (compute_) {
        wgpuComputePassEncoderPopDebugGroup(compute_);
    } else if (render_) {
        wgpuRenderPassEncoderPopDebugGroup(render_);
    } else if (encoder_) {
        wgpuCommandEncoderPopDebugGroup(encoder_);
    }
}

}
