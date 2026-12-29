#include <algorithm>
#include <cstring>
#include <vector>

#include "metal/metal_internal.h"

namespace sameframe {

namespace {

constexpr MTLStages kComputeStages =
    MTLStageDispatch | MTLStageBlit | MTLStageAccelerationStructure;
constexpr uint64_t kArenaBlock = 65536;

}

void MetalArena::reset() {
    block_ = 0;
    used_ = 0;
}

// null when there's no memory left
void* MetalArena::alloc(MetalDevice& device, uint64_t size, MTLGPUAddress* address) {
    constexpr uint64_t kAlignment = 256;
    size = (size + kAlignment - 1) / kAlignment * kAlignment;
    while (block_ < blocks_.size() && used_ + size > blocks_[block_].length) {
        ++block_;
        used_ = 0;
    }
    if (block_ == blocks_.size()) {
        id<MTLBuffer> block =
            [device.device newBufferWithLength:std::max(size, kArenaBlock)
                                       options:MTLResourceStorageModeShared |
                                               MTLResourceCPUCacheModeWriteCombined];
        if (!block) return nullptr;
        device.makeResident(block);
        blocks_.push_back(block);
        used_ = 0;
    }
    id<MTLBuffer> block = blocks_[block_];
    *address = block.gpuAddress + used_;
    void* cpu = static_cast<char*>(block.contents) + used_;
    used_ += size;
    return cpu;
}

Result MetalCommandList::init() {
    @autoreleasepool {
        MTL4ArgumentTableDescriptor* info = [MTL4ArgumentTableDescriptor new];
        info.maxBufferBindCount = kMaxBufferBindings;
        info.initializeBindings = YES;
        NSError* error = nil;
        table_ = [device_.device newArgumentTableWithDescriptor:info error:&error];
        allocator_ = [device_.device newCommandAllocator];
        cmd_ = [device_.device newCommandBuffer];
        if (table_ && allocator_ && cmd_) return Result::Ok;
        device_.log(LogLevel::Error, "can't make a command list: %s", errorText(error));
    }
    return Result::OutOfMemory;
}

Result MetalCommandList::begin(const char* name) {
    @autoreleasepool {
        // a list that was never submitted is still open
        if (state_ != State::Idle) {
            closeCompute();
            [render_ endEncoding];
            render_ = nil;
            [cmd_ endCommandBuffer];
        }
        [allocator_ reset];
        [cmd_ beginCommandBufferWithAllocator:allocator_];
        cmd_.label = toString(name);
    }
    arena_.reset();
    state_ = State::Recording;
    failed_ = false;
    pending_ = {};
    hasPipeline_ = false;
    pipeline_ = {};
    return Result::Ok;
}

Result MetalCommandList::finish() {
    if (state_ != State::Recording) {
        error("a list can only be submitted once, with every pass ended");
        return Result::InvalidArgument;
    }
    @autoreleasepool {
        // these still have to hold back the next list
        if (pending_) copies();
        closeCompute();
        [cmd_ endCommandBuffer];
    }
    state_ = State::Idle;
    return failed_ ? Result::InvalidArgument : Result::Ok;
}

void MetalCommandList::error(const char* message) {
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s", message);
}

bool MetalCommandList::require(State state, const char* call) {
    if (state_ == state) return true;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s called in the wrong kind of pass", call);
    return false;
}

const MetalBuffer* MetalCommandList::buffer(BufferHandle handle, const char* call) {
    const MetalBuffer* found = device_.buffers.get(handle);
    if (found) return found;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s got a buffer that doesn't exist", call);
    return nullptr;
}

void MetalCommandList::waitForEarlier(id<MTL4CommandEncoder> encoder) {
    queueWaits_ = pending_;
    pending_ = {};
    if (!queueWaits_) return;
    [encoder barrierAfterQueueStages:queueWaits_.before
                        beforeStages:queueWaits_.after
                   visibilityOptions:MTL4VisibilityOptionDevice];
}

id<MTL4ComputeCommandEncoder> MetalCommandList::openCompute(const char* name) {
    compute_ = [cmd_ computeCommandEncoder];
    compute_.label = toString(name);
    [compute_ setArgumentTable:table_];
    passWaits_ = {};
    waitForEarlier(compute_);
    return compute_;
}

// copies and builds outside a pass share an encoder
id<MTL4ComputeCommandEncoder> MetalCommandList::copies() {
    return compute_ ? compute_ : openCompute("copies");
}

void MetalCommandList::closeCompute() {
    if (!compute_) return;
    passWaits_.before &= kComputeStages;
    if (passWaits_) {
        [compute_ barrierAfterStages:passWaits_.before
                   beforeQueueStages:passWaits_.after
                   visibilityOptions:MTL4VisibilityOptionDevice];
    }
    [compute_ endEncoding];
    compute_ = nil;
}

// Metal has separate barriers for work inside, before and after an encoder
void MetalCommandList::wait(Stages stages) {
    if (!stages) return;
    if (!compute_) {
        pending_.add(stages);
        return;
    }
    if (!queueWaits_.covers(stages)) {
        queueWaits_.add(stages);
        [compute_ barrierAfterQueueStages:queueWaits_.before
                             beforeStages:queueWaits_.after
                        visibilityOptions:MTL4VisibilityOptionDevice];
    }
    const Stages inside = {stages.before & kComputeStages, stages.after & kComputeStages};
    if (inside) {
        [compute_ barrierAfterEncoderStages:inside.before
                        beforeEncoderStages:inside.after
                          visibilityOptions:MTL4VisibilityOptionDevice];
    }
    passWaits_.add(stages);
}

void MetalCommandList::barrier(Span<const BufferBarrier> buffers,
                               Span<const TextureBarrier> textures) {
    if (state_ != State::Recording && state_ != State::ComputePass) {
        error("barrier() isn't allowed inside a render pass");
        return;
    }
    Stages stages;
    for (const BufferBarrier& item : buffers) {
        stages.add({toStages(item.before, true), toStages(item.after, false)});
    }
    for (const TextureBarrier& item : textures) {
        if (!device_.textures.get(item.texture)) {
            error("barrier() got a texture that doesn't exist");
            continue;
        }
        stages.add({toStages(item.before, true), toStages(item.after, false)});
    }
    wait(stages);
}

void MetalCommandList::copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src,
                                  uint64_t srcOffset, uint64_t size) {
    if (!require(State::Recording, "copyBuffer()")) return;
    const MetalBuffer* from = buffer(src, "copyBuffer()");
    const MetalBuffer* to = buffer(dst, "copyBuffer()");
    if (!from || !to || size == 0) return;
    @autoreleasepool {
        [copies() copyFromBuffer:from->buffer
                    sourceOffset:srcOffset
                        toBuffer:to->buffer
               destinationOffset:dstOffset
                            size:size];
    }
}

void MetalCommandList::recordCopy(const BufferTextureCopy& copy, bool toTexture) {
    if (!require(State::Recording, "a texture copy")) return;
    const MetalBuffer* data = buffer(copy.buffer, "a texture copy");
    const MetalTexture* texture = device_.textures.get(copy.texture);
    if (!texture) error("a texture copy got a texture that doesn't exist");
    if (!data || !texture) return;
    if (copy.bytesPerRow % kTextureRowAlignment != 0) {
        error("bytesPerRow must be a multiple of kTextureRowAlignment");
        return;
    }
    const uint64_t rows = copy.rowsPerImage > 0 ? copy.rowsPerImage : copy.size.height;
    const uint64_t imageBytes = rows * copy.bytesPerRow;
    const uint32_t slices = texture->is3D ? 1 : copy.size.depthOrLayers;
    const MTLSize size =
        MTLSizeMake(copy.size.width, copy.size.height, texture->is3D ? copy.size.depthOrLayers : 1);
    const MTLOrigin origin =
        MTLOriginMake(copy.origin.x, copy.origin.y, texture->is3D ? copy.origin.zOrLayer : 0);
    @autoreleasepool {
        id<MTL4ComputeCommandEncoder> encoder = copies();
        for (uint32_t i = 0; i < slices; ++i) {
            const uint32_t slice = texture->is3D ? 0 : copy.origin.zOrLayer + i;
            const uint64_t offset = copy.bufferOffset + i * imageBytes;
            if (toTexture) {
                [encoder copyFromBuffer:data->buffer
                           sourceOffset:offset
                      sourceBytesPerRow:copy.bytesPerRow
                    sourceBytesPerImage:imageBytes
                             sourceSize:size
                              toTexture:texture->texture
                       destinationSlice:slice
                       destinationLevel:copy.mip
                      destinationOrigin:origin];
            } else {
                [encoder copyFromTexture:texture->texture
                                 sourceSlice:slice
                                 sourceLevel:copy.mip
                                sourceOrigin:origin
                                  sourceSize:size
                                    toBuffer:data->buffer
                           destinationOffset:offset
                      destinationBytesPerRow:copy.bytesPerRow
                    destinationBytesPerImage:imageBytes];
            }
        }
    }
}

void MetalCommandList::copyBufferToTexture(const BufferTextureCopy& copy) {
    recordCopy(copy, true);
}

void MetalCommandList::copyTextureToBuffer(const BufferTextureCopy& copy) {
    recordCopy(copy, false);
}

bool MetalCommandList::writeInstances(Span<const AccelInstance> instances, MTL4BufferRange* out) {
    using Instance = MTLIndirectAccelerationStructureInstanceDescriptor;
    // an empty scene still needs a real address
    const uint64_t bytes = std::max<uint64_t>(instances.count, 1) * sizeof(Instance);
    MTLGPUAddress address = 0;
    auto* memory = static_cast<char*>(arena_.alloc(device_, bytes, &address));
    if (!memory) {
        error("buildAccelStructs() ran out of memory");
        return false;
    }
    for (const AccelInstance& item : instances) {
        const MetalAccelStruct* bottom = device_.accelStructs.get(item.bottomLevel);
        if (!bottom || bottom->maxInstances > 0) {
            error("buildAccelStructs() got an instance without a live bottom level");
            return false;
        }
        Instance native = {};
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 4; ++column) {
                native.transformationMatrix.columns[column].elements[row] =
                    item.worldFromLocal[row * 4 + column];
            }
        }
        // the default is clockwise, but as seen in left-handed space, so it's what we want
        native.options = item.doubleSided
                             ? MTLAccelerationStructureInstanceOptionDisableTriangleCulling
                             : MTLAccelerationStructureInstanceOptionNone;
        native.mask = item.mask;
        native.userID = item.id & 0xffffff;
        native.accelerationStructureID = bottom->native.gpuResourceID;
        std::memcpy(memory, &native, sizeof(native));
        memory += sizeof(native);
    }
    *out = MTL4BufferRangeMake(address, bytes);
    return true;
}

void MetalCommandList::buildAccelStructs(Span<const AccelBuild> builds) {
    if (!require(State::Recording, "buildAccelStructs()") || builds.count == 0) return;
    constexpr MTLStages kBuild = MTLStageAccelerationStructure;
    constexpr MTLStages kShaders =
        MTLStageDispatch | MTLStageVertex | MTLStageObject | MTLStageMesh | MTLStageFragment;
    @autoreleasepool {
        // builds wait for earlier builds and rays, and everything later waits for the builds
        wait({kBuild | kShaders, kBuild});
        id<MTL4ComputeCommandEncoder> encoder = copies();
        for (const AccelBuild& build : builds) {
            const MetalAccelStruct* target = device_.accelStructs.get(build.target);
            const MetalBuffer* scratch = device_.buffers.get(build.scratch);
            if (!target || !scratch || build.scratchOffset % kAccelScratchAlignment != 0 ||
                build.scratchOffset + target->scratchBytes > scratch->size ||
                build.instances.count > target->maxInstances) {
                error("buildAccelStructs() needs a live target, enough scratch and room for "
                      "instances");
                return;
            }
            MTL4AccelerationStructureDescriptor* desc = target->desc;
            if (target->maxInstances > 0) {
                // a copy, as the instances are only known now
                MTL4InstanceAccelerationStructureDescriptor* top = [target->desc copy];
                MTL4BufferRange instances;
                if (!writeInstances(build.instances, &instances)) return;
                top.instanceDescriptorBuffer = instances;
                top.instanceCount = build.instances.count;
                desc = top;
            }
            [encoder buildAccelerationStructure:target->native
                                     descriptor:desc
                                  scratchBuffer:MTL4BufferRangeMake(scratch->buffer.gpuAddress +
                                                                        build.scratchOffset,
                                                                    target->scratchBytes)];
        }
        wait({kBuild, kBuild | kShaders});
    }
}

// nil when this pass isn't timed
id<MTL4CounterHeap> MetalCommandList::checkTimestamps(const PassTimestamps& timestamps) {
    timestamps_ = {};
    if (!timestamps.heap) return nil;
    const MetalTimestampHeap* heap = device_.timestampHeaps.get(timestamps.heap);
    if (!heap || timestamps.beginIndex >= heap->count || timestamps.endIndex >= heap->count) {
        error("pass timestamps are outside their heap");
        return nil;
    }
    timestamps_ = timestamps;
    return heap->heap;
}

void MetalCommandList::beginComputePass(const ComputePassDesc& desc) {
    if (!require(State::Recording, "beginComputePass()")) return;
    @autoreleasepool {
        closeCompute();
        openCompute(desc.name);
        id<MTL4CounterHeap> timer = checkTimestamps(desc.timestamps);
        if (timer) {
            [compute_ writeTimestampWithGranularity:MTL4TimestampGranularityPrecise
                                           intoHeap:timer
                                            atIndex:timestamps_.beginIndex];
            // the timestamp can be stale if the pass turns out to have no work
            [compute_ fillBuffer:device_.timestampHeaps.get(timestamps_.heap)->filler
                           range:NSMakeRange(0, sizeof(uint32_t))
                           value:0];
        }
    }
    hasPipeline_ = false;
    state_ = State::ComputePass;
}

void MetalCommandList::endComputePass() {
    if (!require(State::ComputePass, "endComputePass()")) return;
    const MetalTimestampHeap* timer = device_.timestampHeaps.get(timestamps_.heap);
    if (timer) {
        [compute_ writeTimestampWithGranularity:MTL4TimestampGranularityPrecise
                                       intoHeap:timer->heap
                                        atIndex:timestamps_.endIndex];
    }
    closeCompute();
    state_ = State::Recording;
}

void MetalCommandList::beginRenderPass(const RenderPassDesc& desc) {
    if (!require(State::Recording, "beginRenderPass()")) return;
    if (desc.colors.count > kMaxColorTargets) {
        error("a render pass has too many colour targets");
        return;
    }
    constexpr MTLLoadAction kLoad[] = {MTLLoadActionLoad, MTLLoadActionClear,
                                       MTLLoadActionDontCare};
    @autoreleasepool {
        uint32_t width = UINT32_MAX;
        uint32_t height = UINT32_MAX;
        MTL4RenderPassDescriptor* info = [MTL4RenderPassDescriptor new];
        for (size_t i = 0; i < desc.colors.count; ++i) {
            const ColorAttachment& item = desc.colors[i];
            const MetalTextureView* view = device_.views.get(item.view);
            const MetalTextureView* resolve = device_.views.get(item.resolve);
            if (!view || (item.resolve && !resolve)) {
                error("a render pass got a view that doesn't exist");
                return;
            }
            MTLRenderPassColorAttachmentDescriptor* color = info.colorAttachments[i];
            color.texture = view->view;
            color.loadAction = kLoad[static_cast<size_t>(item.load)];
            color.clearColor =
                MTLClearColorMake(item.clear[0], item.clear[1], item.clear[2], item.clear[3]);
            const bool store = item.store == StoreOp::Store;
            color.storeAction = store ? MTLStoreActionStore : MTLStoreActionDontCare;
            if (resolve) {
                color.resolveTexture = resolve->view;
                color.storeAction = store ? MTLStoreActionStoreAndMultisampleResolve
                                          : MTLStoreActionMultisampleResolve;
            }
            width = std::min(width, view->width);
            height = std::min(height, view->height);
        }
        const MetalTextureView* depthView = device_.views.get(desc.depth.view);
        if (desc.depth.view && !depthView) {
            error("a render pass got a depth view that doesn't exist");
            return;
        }
        if (depthView) {
            MTLRenderPassDepthAttachmentDescriptor* depth = info.depthAttachment;
            depth.texture = depthView->view;
            depth.loadAction = kLoad[static_cast<size_t>(desc.depth.load)];
            depth.clearDepth = desc.depth.clear;
            const bool store = desc.depth.readOnly || desc.depth.store == StoreOp::Store;
            depth.storeAction = store ? MTLStoreActionStore : MTLStoreActionDontCare;
            width = std::min(width, depthView->width);
            height = std::min(height, depthView->height);
        }
        if (width == UINT32_MAX) {
            error("a render pass needs at least one target");
            return;
        }
        closeCompute();
        render_ = [cmd_ renderCommandEncoderWithDescriptor:info];
        render_.label = toString(desc.name);
        waitForEarlier(render_);
        // the start of the first stage to the end of the last, as passes can overlap
        id<MTL4CounterHeap> timer = checkTimestamps(desc.timestamps);
        if (timer) {
            [render_ writeTimestampWithGranularity:MTL4TimestampGranularityPrecise
                                        afterStage:MTLRenderStageVertex
                                          intoHeap:timer
                                           atIndex:timestamps_.beginIndex];
        }
        [render_ setArgumentTable:table_
                         atStages:MTLRenderStageVertex | MTLRenderStageObject | MTLRenderStageMesh |
                                  MTLRenderStageFragment];
        passWidth_ = width;
        passHeight_ = height;
    }
    hasPipeline_ = false;
    indices_ = 0;
    state_ = State::RenderPass;
    setViewport(0.0f, 0.0f, static_cast<float>(passWidth_), static_cast<float>(passHeight_));
    setScissor(0, 0, passWidth_, passHeight_);
}

void MetalCommandList::endRenderPass() {
    if (!require(State::RenderPass, "endRenderPass()")) return;
    const MetalTimestampHeap* timer = device_.timestampHeaps.get(timestamps_.heap);
    if (timer) {
        [render_ writeTimestampWithGranularity:MTL4TimestampGranularityPrecise
                                    afterStage:MTLRenderStageFragment
                                      intoHeap:timer->heap
                                       atIndex:timestamps_.endIndex];
    }
    [render_ endEncoding];
    render_ = nil;
    state_ = State::Recording;
}

void MetalCommandList::setPipeline(PipelineHandle pipeline) {
    const MetalPipeline* found = device_.pipelines.get(pipeline);
    if (!found) {
        error("setPipeline() got a pipeline that doesn't exist");
        return;
    }
    if (!require(found->compute ? State::ComputePass : State::RenderPass, "setPipeline()")) return;
    pipeline_ = *found;
    hasPipeline_ = true;
    if (found->compute) {
        [compute_ setComputePipelineState:found->compute];
        return;
    }
    [render_ setRenderPipelineState:found->render];
    [render_ setDepthStencilState:found->depth];
    [render_ setCullMode:found->cull];
    [render_ setFrontFacingWinding:found->frontFace];
}

void MetalCommandList::setBindGroup(uint32_t /*index*/, BindGroupHandle group,
                                    Span<const uint32_t> dynamicOffsets) {
    const MetalBindGroup* found = device_.groups.get(group);
    if (!found || !hasPipeline_ || found->dynamicWords.size() != dynamicOffsets.count) {
        error("setBindGroup() needs a pipeline, a live group and one offset per dynamic buffer");
        return;
    }
    if (found->words.empty()) return;
    const size_t bytes = found->words.size() * sizeof(uint64_t);
    MTLGPUAddress address = 0;
    void* memory = arena_.alloc(device_, bytes, &address);
    if (!memory) {
        error("setBindGroup() ran out of memory");
        return;
    }
    std::memcpy(memory, found->words.data(), bytes);
    for (size_t i = 0; i < dynamicOffsets.count; ++i) {
        const uint32_t word = found->dynamicWords[i];
        static_cast<uint64_t*>(memory)[word] = found->words[word] + dynamicOffsets[i];
    }
    [table_ setAddress:address atIndex:found->bufferIndex];
}

void MetalCommandList::setPushConstants(const void* data, uint32_t size) {
    if (!hasPipeline_) {
        error("setPushConstants() needs a pipeline first");
        return;
    }
    MTLGPUAddress address = 0;
    // shaders can read the whole struct, even if this only sets the start
    void* memory = arena_.alloc(device_, kMaxPushConstantBytes, &address);
    if (!memory || size > kMaxPushConstantBytes) {
        error("setPushConstants() has too much data or ran out of memory");
        return;
    }
    std::memcpy(memory, data, size);
    [table_ setAddress:address atIndex:pipeline_.pushConstantIndex];
}

void MetalCommandList::dispatch(uint32_t x, uint32_t y, uint32_t z) {
    if (!require(State::ComputePass, "dispatch()")) return;
    if (x == 0 || y == 0 || z == 0) return;
    [compute_ dispatchThreadgroups:MTLSizeMake(x, y, z)
             threadsPerThreadgroup:pipeline_.workgroupSize];
}

void MetalCommandList::dispatchIndirect(BufferHandle args, uint64_t offset) {
    if (!require(State::ComputePass, "dispatchIndirect()")) return;
    const MetalBuffer* source = buffer(args, "dispatchIndirect()");
    if (!source) return;
    [compute_ dispatchThreadgroupsWithIndirectBuffer:source->buffer.gpuAddress + offset
                               threadsPerThreadgroup:pipeline_.workgroupSize];
}

void MetalCommandList::setViewport(float x, float y, float width, float height) {
    if (!require(State::RenderPass, "setViewport()")) return;
    [render_ setViewport:{x, y, width, height, 0.0, 1.0}];
}

void MetalCommandList::setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (!require(State::RenderPass, "setScissor()")) return;
    // Metal doesn't allow one that's empty or reaches outside the target
    x = std::min(x, passWidth_);
    y = std::min(y, passHeight_);
    width = std::min(width, passWidth_ - x);
    height = std::min(height, passHeight_ - y);
    emptyScissor_ = width == 0 || height == 0;
    if (!emptyScissor_) [render_ setScissorRect:{x, y, width, height}];
}

void MetalCommandList::setVertexBuffer(uint32_t slot, BufferHandle handle, uint64_t offset) {
    const MetalBuffer* source = buffer(handle, "setVertexBuffer()");
    if (!source) return;
    if (slot >= kMaxVertexBuffers) {
        error("setVertexBuffer() has too high a slot");
        return;
    }
    [table_ setAddress:source->buffer.gpuAddress + offset atIndex:kFirstVertexBuffer + slot];
}

void MetalCommandList::setIndexBuffer(BufferHandle handle, uint64_t offset, IndexType type) {
    const MetalBuffer* source = buffer(handle, "setIndexBuffer()");
    if (!source || offset > source->size) return;
    indices_ = source->buffer.gpuAddress + offset;
    indexBytes_ = source->size - offset;
    indexType_ = type;
}

void MetalCommandList::draw(const DrawArgs& args) {
    if (!require(State::RenderPass, "draw()")) return;
    if (emptyScissor_ || args.vertexCount == 0 || args.instanceCount == 0) return;
    [render_ drawPrimitives:pipeline_.topology
                vertexStart:args.firstVertex
                vertexCount:args.vertexCount
              instanceCount:args.instanceCount
               baseInstance:args.firstInstance];
}

void MetalCommandList::drawIndexed(const DrawIndexedArgs& args) {
    if (!require(State::RenderPass, "drawIndexed()")) return;
    if (emptyScissor_ || args.indexCount == 0 || args.instanceCount == 0) return;
    const bool small = indexType_ == IndexType::Uint16;
    const uint64_t start = uint64_t{args.firstIndex} * (small ? 2 : 4);
    if (indices_ == 0 || start >= indexBytes_) {
        error("drawIndexed() needs an index buffer that holds its indices");
        return;
    }
    [render_ drawIndexedPrimitives:pipeline_.topology
                        indexCount:args.indexCount
                         indexType:small ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32
                       indexBuffer:indices_ + start
                 indexBufferLength:indexBytes_ - start
                     instanceCount:args.instanceCount
                        baseVertex:args.baseVertex
                      baseInstance:args.firstInstance];
}

void MetalCommandList::drawIndexedIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) {
    if (!require(State::RenderPass, "drawIndexedIndirect()")) return;
    const MetalBuffer* source = buffer(args, "drawIndexedIndirect()");
    if (!source || emptyScissor_) return;
    if (indices_ == 0) {
        error("drawIndexedIndirect() needs an index buffer");
        return;
    }
    static_assert(sizeof(DrawIndexedArgs) == sizeof(MTLDrawIndexedPrimitivesIndirectArguments));
    for (uint32_t i = 0; i < drawCount; ++i) {
        [render_
            drawIndexedPrimitives:pipeline_.topology
                        indexType:indexType_ == IndexType::Uint16 ? MTLIndexTypeUInt16
                                                                  : MTLIndexTypeUInt32
                      indexBuffer:indices_
                indexBufferLength:indexBytes_
                   indirectBuffer:source->buffer.gpuAddress + offset + i * sizeof(DrawIndexedArgs)];
    }
}

void MetalCommandList::drawIndexedIndirectCount(BufferHandle /*args*/, uint64_t /*offset*/,
                                                BufferHandle /*count*/, uint64_t /*countOffset*/,
                                                uint32_t /*maxDraws*/) {
    error("drawIndexedIndirectCount() needs Feature::DrawIndirectCount");
}

bool MetalCommandList::requireMesh(const char* call) {
    if (!require(State::RenderPass, call)) return false;
    if (hasPipeline_ && pipeline_.isMesh) return true;
    error("mesh draws need a pipeline with a mesh shader");
    return false;
}

void MetalCommandList::drawMesh(const DispatchArgs& args) {
    if (!requireMesh("drawMesh()")) return;
    if (emptyScissor_ || args.x == 0 || args.y == 0 || args.z == 0) return;
    [render_ drawMeshThreadgroups:MTLSizeMake(args.x, args.y, args.z)
        threadsPerObjectThreadgroup:pipeline_.taskWorkgroupSize
          threadsPerMeshThreadgroup:pipeline_.meshWorkgroupSize];
}

void MetalCommandList::drawMeshIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) {
    if (!requireMesh("drawMeshIndirect()")) return;
    const MetalBuffer* source = buffer(args, "drawMeshIndirect()");
    if (!source || emptyScissor_) return;
    static_assert(sizeof(DispatchArgs) == sizeof(MTLDispatchThreadgroupsIndirectArguments));
    for (uint32_t i = 0; i < drawCount; ++i) {
        [render_ drawMeshThreadgroupsWithIndirectBuffer:source->buffer.gpuAddress + offset +
                                                        i * sizeof(DispatchArgs)
                            threadsPerObjectThreadgroup:pipeline_.taskWorkgroupSize
                              threadsPerMeshThreadgroup:pipeline_.meshWorkgroupSize];
    }
}

void MetalCommandList::drawMeshIndirectCount(BufferHandle /*args*/, uint64_t /*offset*/,
                                             BufferHandle /*count*/, uint64_t /*countOffset*/,
                                             uint32_t /*maxDraws*/) {
    error("drawMeshIndirectCount() needs Feature::DrawIndirectCount");
}

TransientAlloc MetalCommandList::allocTransient(uint64_t size, uint32_t alignment) {
    return device_.allocTransient(size, alignment);
}

void MetalCommandList::pushDebugGroup(const char* name) {
    @autoreleasepool {
        if (state_ == State::RenderPass) {
            [render_ pushDebugGroup:toString(name)];
        } else if (state_ == State::ComputePass) {
            [compute_ pushDebugGroup:toString(name)];
        } else {
            closeCompute();
            [cmd_ pushDebugGroup:toString(name)];
        }
    }
}

void MetalCommandList::popDebugGroup() {
    if (state_ == State::RenderPass) {
        [render_ popDebugGroup];
    } else if (state_ == State::ComputePass) {
        [compute_ popDebugGroup];
    } else {
        closeCompute();
        [cmd_ popDebugGroup];
    }
}

}
