#include <algorithm>
#include <cstring>

#include "d3d12/d3d12_internal.h"

namespace sameframe {

namespace {

D3D12_TEXTURE_BARRIER subresourceBarrier(const D3D12TextureView& view,
                                         const D3D12AccessInfo& before,
                                         const D3D12AccessInfo& after) {
    D3D12_TEXTURE_BARRIER barrier = {};
    barrier.SyncBefore = before.sync;
    barrier.SyncAfter = after.sync;
    barrier.AccessBefore = before.access;
    barrier.AccessAfter = after.access;
    barrier.LayoutBefore = before.layout;
    barrier.LayoutAfter = after.layout;
    barrier.pResource = view.resource;
    barrier.Subresources.IndexOrFirstMipLevel = view.subresource;
    return barrier;
}

}

Result D3D12CommandList::init() {
    Result result = device_.check(device_.device->CreateCommandAllocator(
                                      D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator_)),
                                  "CreateCommandAllocator");
    if (result != Result::Ok) return result;
    return device_.check(
        device_.device->CreateCommandList1(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                           D3D12_COMMAND_LIST_FLAG_NONE, IID_PPV_ARGS(&cmd_)),
        "CreateCommandList1");
}

Result D3D12CommandList::begin(const char* name) {
    Result result = device_.check(allocator_->Reset(), "command allocator Reset");
    if (result == Result::Ok) {
        result = device_.check(cmd_->Reset(allocator_.Get(), nullptr), "command list Reset");
    }
    if (result != Result::Ok) return result;
    setD3D12Name(cmd_.Get(), name);
    ID3D12DescriptorHeap* const heaps[] = {device_.resourceHeap.heap(), device_.samplerHeap.heap()};
    cmd_->SetDescriptorHeaps(ARRAYSIZE(heaps), heaps);
    state_ = State::Recording;
    failed_ = false;
    pipeline_ = {};
    resolveCount_ = 0;
    std::fill(std::begin(vertexBuffers_), std::end(vertexBuffers_), D3D12_VERTEX_BUFFER_VIEW{});
    return Result::Ok;
}

Result D3D12CommandList::finish() {
    if (state_ != State::Recording) {
        error("a list can only be submitted once, with every pass ended");
        return Result::InvalidArgument;
    }
    state_ = State::Idle;
    const Result result = device_.check(cmd_->Close(), "command list Close");
    return failed_ ? Result::InvalidArgument : result;
}

void D3D12CommandList::error(const char* message) {
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s", message);
}

bool D3D12CommandList::require(State state, const char* call) {
    if (state_ == state) return true;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s called in the wrong kind of pass", call);
    return false;
}

const D3D12Buffer* D3D12CommandList::buffer(BufferHandle handle, const char* call) {
    const D3D12Buffer* found = device_.buffers.get(handle);
    if (found) return found;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s got a buffer that doesn't exist", call);
    return nullptr;
}

void D3D12CommandList::copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src,
                                  uint64_t srcOffset, uint64_t size) {
    if (!require(State::Recording, "copyBuffer()")) return;
    const D3D12Buffer* from = buffer(src, "copyBuffer()");
    const D3D12Buffer* to = buffer(dst, "copyBuffer()");
    if (!from || !to) return;
    cmd_->CopyBufferRegion(to->resource, dstOffset, from->resource, srcOffset, size);
}

void D3D12CommandList::recordCopy(const BufferTextureCopy& copy, bool toTexture) {
    if (!require(State::Recording, "a texture copy")) return;
    const D3D12Buffer* data = buffer(copy.buffer, "a texture copy");
    const D3D12Texture* texture = device_.textures.get(copy.texture);
    if (!texture) error("a texture copy got a texture that doesn't exist");
    if (!data || !texture) return;
    if (dxgiTexelBytes(texture->format) == 0 || copy.bytesPerRow % kTextureRowAlignment != 0) {
        error("bytesPerRow must be a multiple of kTextureRowAlignment");
        return;
    }

    const DXGI_FORMAT format = toDxgi(texture->format);
    const uint32_t layers = texture->is3D ? 1 : copy.size.depthOrLayers;
    const uint32_t rows = copy.rowsPerImage == 0 ? copy.size.height : copy.rowsPerImage;
    for (uint32_t layer = 0; layer < layers; ++layer) {
        D3D12_TEXTURE_COPY_LOCATION memory = {};
        memory.pResource = data->resource;
        memory.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        memory.PlacedFootprint.Offset =
            copy.bufferOffset + uint64_t{copy.bytesPerRow} * rows * layer;
        memory.PlacedFootprint.Footprint.Format = isDepth(format) ? DXGI_FORMAT_R32_FLOAT : format;
        memory.PlacedFootprint.Footprint.Width = copy.size.width;
        memory.PlacedFootprint.Footprint.Height = rows;
        memory.PlacedFootprint.Footprint.Depth = texture->is3D ? copy.size.depthOrLayers : 1;
        memory.PlacedFootprint.Footprint.RowPitch = copy.bytesPerRow;
        D3D12_TEXTURE_COPY_LOCATION image = {};
        image.pResource = texture->resource;
        image.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const uint32_t slice = texture->is3D ? 0 : copy.origin.zOrLayer + layer;
        image.SubresourceIndex = copy.mip + slice * texture->mipCount;

        const uint32_t z = texture->is3D ? copy.origin.zOrLayer : 0;
        const uint32_t depth = texture->is3D ? copy.size.depthOrLayers : 1;
        if (toTexture) {
            const D3D12_BOX box = {0, 0, 0, copy.size.width, copy.size.height, depth};
            cmd_->CopyTextureRegion(&image, copy.origin.x, copy.origin.y, z, &memory, &box);
        } else {
            const D3D12_BOX box = {copy.origin.x,
                                   copy.origin.y,
                                   z,
                                   copy.origin.x + copy.size.width,
                                   copy.origin.y + copy.size.height,
                                   z + depth};
            cmd_->CopyTextureRegion(&memory, 0, 0, 0, &image, &box);
        }
    }
}

void D3D12CommandList::copyBufferToTexture(const BufferTextureCopy& copy) {
    recordCopy(copy, true);
}

void D3D12CommandList::copyTextureToBuffer(const BufferTextureCopy& copy) {
    recordCopy(copy, false);
}

// 0 after an error
D3D12_GPU_VIRTUAL_ADDRESS D3D12CommandList::writeInstances(Span<const AccelInstance> instances) {
    // an empty scene still needs a real address
    const TransientAlloc memory = allocTransient(
        std::max<uint64_t>(instances.count, 1) * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
        kUniformAlignment);
    if (!memory.cpu) {
        error("buildAccelStructs() ran out of transient memory");
        return 0;
    }
    auto* out = static_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(memory.cpu);
    for (const AccelInstance& item : instances) {
        const D3D12AccelStruct* bottom = device_.accelStructs.get(item.bottomLevel);
        if (!bottom || bottom->maxInstances > 0) {
            error("buildAccelStructs() got an instance without a live bottom level");
            return 0;
        }
        D3D12_RAYTRACING_INSTANCE_DESC native = {};
        std::memcpy(native.Transform, item.worldFromLocal, sizeof(native.Transform));
        native.InstanceID = item.id & 0xffffff;
        native.InstanceMask = item.mask;
        // the default is clockwise, but as seen in left-handed space, so it's what we want
        native.Flags = item.doubleSided ? D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE
                                        : D3D12_RAYTRACING_INSTANCE_FLAG_NONE;
        native.AccelerationStructure = bottom->address;
        std::memcpy(out++, &native, sizeof(native));
    }
    return device_.buffers.get(memory.buffer)->address + memory.offset;
}

// builds wait for earlier builds and rays, and everything later waits for the builds
void D3D12CommandList::waitForAccelStructs(bool built) {
    constexpr D3D12_BARRIER_SYNC kBuild =
        D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE;
    constexpr D3D12_BARRIER_ACCESS kRead =
        D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_READ;
    constexpr D3D12_BARRIER_ACCESS kWrite =
        D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_WRITE;
    // scratch memory is written as unordered access
    constexpr D3D12_BARRIER_ACCESS kScratch = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
    D3D12_GLOBAL_BARRIER barrier = {};
    barrier.SyncBefore = kBuild | D3D12_BARRIER_SYNC_ALL_SHADING;
    barrier.SyncAfter = kBuild | D3D12_BARRIER_SYNC_ALL_SHADING;
    barrier.AccessBefore = built ? kWrite | kScratch : kRead | kWrite | kScratch;
    barrier.AccessAfter = built ? kRead : kRead | kWrite | kScratch;
    D3D12_BARRIER_GROUP group = {};
    group.Type = D3D12_BARRIER_TYPE_GLOBAL;
    group.NumBarriers = 1;
    group.pGlobalBarriers = &barrier;
    cmd_->Barrier(1, &group);
}

void D3D12CommandList::buildAccelStructs(Span<const AccelBuild> builds) {
    if (!require(State::Recording, "buildAccelStructs()") || builds.count == 0) return;
    waitForAccelStructs(false);
    for (const AccelBuild& build : builds) {
        const D3D12AccelStruct* target = device_.accelStructs.get(build.target);
        const D3D12Buffer* scratch = device_.buffers.get(build.scratch);
        if (!target || !scratch || build.scratchOffset % kAccelScratchAlignment != 0 ||
            build.scratchOffset + target->scratchBytes > scratch->size ||
            build.instances.count > target->maxInstances) {
            error("buildAccelStructs() needs a live target, enough scratch and room for instances");
            return;
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc = {};
        desc.DestAccelerationStructureData = target->address;
        desc.Inputs = accelInputs(*target);
        desc.ScratchAccelerationStructureData = scratch->address + build.scratchOffset;
        if (target->maxInstances > 0) {
            desc.Inputs.NumDescs = static_cast<UINT>(build.instances.count);
            desc.Inputs.InstanceDescs = writeInstances(build.instances);
            if (desc.Inputs.InstanceDescs == 0) return;
        }
        cmd_->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    }
    waitForAccelStructs(true);
}

void D3D12CommandList::barrier(Span<const BufferBarrier> buffers,
                               Span<const TextureBarrier> textures) {
    if (state_ != State::Recording && state_ != State::ComputePass) {
        error("barrier() isn't allowed inside a render pass");
        return;
    }
    constexpr uint32_t kBatch = 16;
    D3D12_BUFFER_BARRIER bufferList[kBatch];
    D3D12_TEXTURE_BARRIER textureList[kBatch];
    size_t nextBuffer = 0;
    size_t nextTexture = 0;
    while (nextBuffer < buffers.count || nextTexture < textures.count) {
        uint32_t bufferCount = 0;
        for (; nextBuffer < buffers.count && bufferCount < kBatch; ++nextBuffer) {
            const BufferBarrier& item = buffers[nextBuffer];
            const D3D12Buffer* found = buffer(item.buffer, "barrier()");
            if (!found) continue;
            const D3D12AccessInfo before = bufferAccess(item.before);
            const D3D12AccessInfo after = bufferAccess(item.after);
            bufferList[bufferCount++] = {before.sync,     after.sync, before.access, after.access,
                                         found->resource, 0,          UINT64_MAX};
        }
        uint32_t textureCount = 0;
        for (; nextTexture < textures.count && textureCount < kBatch; ++nextTexture) {
            const TextureBarrier& item = textures[nextTexture];
            const D3D12Texture* texture = device_.textures.get(item.texture);
            if (!texture) {
                error("barrier() got a texture that doesn't exist");
                continue;
            }
            const D3D12AccessInfo before = textureAccess(item.before, true);
            const D3D12AccessInfo after = textureAccess(item.after, false);
            D3D12_TEXTURE_BARRIER& target = textureList[textureCount++];
            target = {};
            target.SyncBefore = before.sync;
            target.SyncAfter = after.sync;
            target.AccessBefore = before.access;
            target.AccessAfter = after.access;
            target.LayoutBefore = before.layout;
            target.LayoutAfter = after.layout;
            target.pResource = texture->resource;
            target.Subresources.IndexOrFirstMipLevel = item.baseMip;
            target.Subresources.NumMipLevels =
                item.mipCount == kRemaining ? texture->mipCount - item.baseMip : item.mipCount;
            target.Subresources.FirstArraySlice = item.baseLayer;
            target.Subresources.NumArraySlices = item.layerCount == kRemaining
                                                     ? texture->layerCount - item.baseLayer
                                                     : item.layerCount;
            target.Subresources.NumPlanes = 1;
            // sets up compression data, which the old contents may have left in any state
            const bool compressed =
                hasAny(texture->usage, TextureUsage::RenderTarget | TextureUsage::Storage);
            if (item.before == Access::None && compressed) {
                target.Flags = D3D12_TEXTURE_BARRIER_FLAG_DISCARD;
            }
        }
        D3D12_BARRIER_GROUP groups[2] = {};
        uint32_t groupCount = 0;
        if (bufferCount > 0) {
            groups[groupCount].Type = D3D12_BARRIER_TYPE_BUFFER;
            groups[groupCount].NumBarriers = bufferCount;
            groups[groupCount++].pBufferBarriers = bufferList;
        }
        if (textureCount > 0) {
            groups[groupCount].Type = D3D12_BARRIER_TYPE_TEXTURE;
            groups[groupCount].NumBarriers = textureCount;
            groups[groupCount++].pTextureBarriers = textureList;
        }
        if (groupCount > 0) cmd_->Barrier(groupCount, groups);
    }
}

void D3D12CommandList::beginTimestamps(const PassTimestamps& timestamps) {
    timestamps_ = timestamps;
    if (!timestamps.heap) return;
    const D3D12TimestampHeap* heap = device_.timestampHeaps.get(timestamps.heap);
    if (!heap || timestamps.beginIndex >= heap->count || timestamps.endIndex >= heap->count) {
        error("pass timestamps are outside their heap");
        timestamps_.heap = {};
        return;
    }
    cmd_->EndQuery(heap->queries, D3D12_QUERY_TYPE_TIMESTAMP, timestamps.beginIndex);
}

void D3D12CommandList::endTimestamps() {
    const D3D12TimestampHeap* heap = device_.timestampHeaps.get(timestamps_.heap);
    if (!heap) return;
    cmd_->EndQuery(heap->queries, D3D12_QUERY_TYPE_TIMESTAMP, timestamps_.endIndex);
    for (const uint32_t index : {timestamps_.beginIndex, timestamps_.endIndex}) {
        cmd_->ResolveQueryData(heap->queries, D3D12_QUERY_TYPE_TIMESTAMP, index, 1, heap->results,
                               uint64_t{index} * sizeof(uint64_t));
    }
}

void D3D12CommandList::beginComputePass(const ComputePassDesc& desc) {
    if (!require(State::Recording, "beginComputePass()")) return;
    pushDebugGroup(desc.name);
    beginTimestamps(desc.timestamps);
    pipeline_ = {};
    state_ = State::ComputePass;
}

void D3D12CommandList::endComputePass() {
    if (!require(State::ComputePass, "endComputePass()")) return;
    endTimestamps();
    popDebugGroup();
    state_ = State::Recording;
}

void D3D12CommandList::beginRenderPass(const RenderPassDesc& desc) {
    if (!require(State::Recording, "beginRenderPass()")) return;
    if (desc.colors.count > kMaxColorTargets) {
        error("a render pass has too many colour targets");
        return;
    }
    uint32_t width = UINT32_MAX;
    uint32_t height = UINT32_MAX;
    D3D12_CPU_DESCRIPTOR_HANDLE colors[kMaxColorTargets];
    resolveCount_ = 0;
    for (size_t i = 0; i < desc.colors.count; ++i) {
        const ColorAttachment& item = desc.colors[i];
        const D3D12TextureView* view = device_.views.get(item.view);
        const D3D12TextureView* resolve = device_.views.get(item.resolve);
        if (!view || view->rtv == kNoIndex || (item.resolve && !resolve)) {
            error("a render pass got a view that isn't a live colour target");
            return;
        }
        colors[i] = device_.rtvHeap.cpu(view->rtv);
        if (resolve) resolves_[resolveCount_++] = {*view, *resolve};
        width = std::min(width, view->width);
        height = std::min(height, view->height);
    }
    const D3D12TextureView* depthView = device_.views.get(desc.depth.view);
    if (desc.depth.view && (!depthView || depthView->dsv == kNoIndex)) {
        error("a render pass got a view that isn't a live depth target");
        return;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE depth = {};
    if (depthView) {
        depth = device_.dsvHeap.cpu(depthView->dsv + (desc.depth.readOnly ? 1 : 0));
        width = std::min(width, depthView->width);
        height = std::min(height, depthView->height);
    }
    if (width == UINT32_MAX) {
        error("a render pass needs at least one target");
        return;
    }

    pushDebugGroup(desc.name);
    beginTimestamps(desc.timestamps);
    cmd_->OMSetRenderTargets(static_cast<UINT>(desc.colors.count), colors, FALSE,
                             depthView ? &depth : nullptr);
    for (size_t i = 0; i < desc.colors.count; ++i) {
        const ColorAttachment& item = desc.colors[i];
        if (item.load == LoadOp::Clear) {
            cmd_->ClearRenderTargetView(colors[i], item.clear, 0, nullptr);
        }
    }
    if (depthView && desc.depth.load == LoadOp::Clear && !desc.depth.readOnly) {
        cmd_->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, desc.depth.clear, 0, 0, nullptr);
    }
    pipeline_ = {};
    state_ = State::RenderPass;
    setViewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
    setScissor(0, 0, width, height);
}

void D3D12CommandList::resolveTargets() {
    if (resolveCount_ == 0) return;
    const D3D12AccessInfo target = textureAccess(Access::ColorTarget, true);
    const D3D12AccessInfo source = {D3D12_BARRIER_SYNC_RESOLVE, D3D12_BARRIER_ACCESS_RESOLVE_SOURCE,
                                    D3D12_BARRIER_LAYOUT_RESOLVE_SOURCE};
    const D3D12AccessInfo dest = {D3D12_BARRIER_SYNC_RESOLVE, D3D12_BARRIER_ACCESS_RESOLVE_DEST,
                                  D3D12_BARRIER_LAYOUT_RESOLVE_DEST};
    D3D12_TEXTURE_BARRIER before[kMaxColorTargets * 2];
    D3D12_TEXTURE_BARRIER after[kMaxColorTargets * 2];
    uint32_t count = 0;
    for (uint32_t i = 0; i < resolveCount_; ++i) {
        const Resolve& item = resolves_[i];
        before[count] = subresourceBarrier(item.from, target, source);
        after[count++] = subresourceBarrier(item.from, source, target);
        before[count] = subresourceBarrier(item.to, target, dest);
        after[count++] = subresourceBarrier(item.to, dest, target);
    }
    D3D12_BARRIER_GROUP group = {};
    group.Type = D3D12_BARRIER_TYPE_TEXTURE;
    group.NumBarriers = count;
    group.pTextureBarriers = before;
    cmd_->Barrier(1, &group);
    for (uint32_t i = 0; i < resolveCount_; ++i) {
        const Resolve& item = resolves_[i];
        cmd_->ResolveSubresource(item.to.resource, item.to.subresource, item.from.resource,
                                 item.from.subresource, toDxgi(item.to.format));
    }
    group.pTextureBarriers = after;
    cmd_->Barrier(1, &group);
    resolveCount_ = 0;
}

void D3D12CommandList::endRenderPass() {
    if (!require(State::RenderPass, "endRenderPass()")) return;
    resolveTargets();
    endTimestamps();
    popDebugGroup();
    state_ = State::Recording;
}

void D3D12CommandList::setPipeline(PipelineHandle pipeline) {
    const D3D12Pipeline* found = device_.pipelines.get(pipeline);
    if (!found) {
        error("setPipeline() got a pipeline that doesn't exist");
        return;
    }
    if (!require(found->compute ? State::ComputePass : State::RenderPass, "setPipeline()")) return;
    pipeline_ = *found;
    cmd_->SetPipelineState(found->state);
    if (found->compute) {
        cmd_->SetComputeRootSignature(found->root);
        return;
    }
    cmd_->SetGraphicsRootSignature(found->root);
    if (found->mesh) return;
    cmd_->IASetPrimitiveTopology(found->topology);
    vertexBuffersChanged_ = true;
}

void D3D12CommandList::setBindGroup(uint32_t index, BindGroupHandle group,
                                    Span<const uint32_t> dynamicOffsets) {
    const D3D12BindGroup* found = device_.groups.get(group);
    if (!found || index >= pipeline_.groupCount ||
        found->dynamicBuffers.size() != dynamicOffsets.count ||
        pipeline_.groups[index].dynamicCount != dynamicOffsets.count) {
        error("setBindGroup() needs a pipeline, a live group and one offset per dynamic buffer");
        return;
    }
    const RootGroup& root = pipeline_.groups[index];
    const auto setTable = [&](uint32_t parameter, D3D12_GPU_DESCRIPTOR_HANDLE table) {
        if (pipeline_.compute) {
            cmd_->SetComputeRootDescriptorTable(parameter, table);
        } else {
            cmd_->SetGraphicsRootDescriptorTable(parameter, table);
        }
    };
    if (root.resources != kNoIndex) {
        setTable(root.resources, device_.resourceHeap.gpu(found->firstResource));
    }
    if (root.samplers != kNoIndex) {
        setTable(root.samplers, device_.samplerHeap.gpu(found->firstSampler));
    }
    for (size_t i = 0; i < dynamicOffsets.count; ++i) {
        const auto parameter = static_cast<UINT>(root.firstDynamic + i);
        const D3D12_GPU_VIRTUAL_ADDRESS address = found->dynamicBuffers[i] + dynamicOffsets[i];
        if (pipeline_.compute) {
            cmd_->SetComputeRootConstantBufferView(parameter, address);
        } else {
            cmd_->SetGraphicsRootConstantBufferView(parameter, address);
        }
    }
}

void D3D12CommandList::setPushConstants(const void* data, uint32_t size) {
    if (pipeline_.pushConstants == kNoIndex || size > pipeline_.pushConstantBytes ||
        size % 4 != 0) {
        error("setPushConstants() needs a pipeline with room for them");
        return;
    }
    if (pipeline_.compute) {
        cmd_->SetComputeRoot32BitConstants(pipeline_.pushConstants, size / 4, data, 0);
    } else {
        cmd_->SetGraphicsRoot32BitConstants(pipeline_.pushConstants, size / 4, data, 0);
    }
}

void D3D12CommandList::dispatch(uint32_t x, uint32_t y, uint32_t z) {
    if (!require(State::ComputePass, "dispatch()")) return;
    cmd_->Dispatch(x, y, z);
}

void D3D12CommandList::dispatchIndirect(BufferHandle args, uint64_t offset) {
    if (!require(State::ComputePass, "dispatchIndirect()")) return;
    const D3D12Buffer* source = buffer(args, "dispatchIndirect()");
    if (!source) return;
    cmd_->ExecuteIndirect(device_.dispatchSignature.Get(), 1, source->resource, offset, nullptr, 0);
}

void D3D12CommandList::setViewport(float x, float y, float width, float height) {
    const D3D12_VIEWPORT viewport = {x, y, width, height, 0.0f, 1.0f};
    cmd_->RSSetViewports(1, &viewport);
}

void D3D12CommandList::setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    const D3D12_RECT scissor = {static_cast<LONG>(x), static_cast<LONG>(y),
                                static_cast<LONG>(x + width), static_cast<LONG>(y + height)};
    cmd_->RSSetScissorRects(1, &scissor);
}

void D3D12CommandList::setVertexBuffer(uint32_t slot, BufferHandle handle, uint64_t offset) {
    const D3D12Buffer* source = buffer(handle, "setVertexBuffer()");
    if (!source) return;
    if (slot >= kMaxVertexBuffers || offset > source->size) {
        error("setVertexBuffer() got a bad slot or offset");
        return;
    }
    // the stride comes from the pipeline, so this is bound at the next draw
    vertexBuffers_[slot].BufferLocation = source->address + offset;
    vertexBuffers_[slot].SizeInBytes =
        static_cast<UINT>(std::min<uint64_t>(source->size - offset, UINT32_MAX));
    vertexBuffersChanged_ = true;
}

void D3D12CommandList::setIndexBuffer(BufferHandle handle, uint64_t offset, IndexType type) {
    const D3D12Buffer* source = buffer(handle, "setIndexBuffer()");
    if (!source) return;
    if (offset > source->size) {
        error("setIndexBuffer() got a bad offset");
        return;
    }
    D3D12_INDEX_BUFFER_VIEW view = {};
    view.BufferLocation = source->address + offset;
    view.SizeInBytes = static_cast<UINT>(std::min<uint64_t>(source->size - offset, UINT32_MAX));
    view.Format = type == IndexType::Uint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
    cmd_->IASetIndexBuffer(&view);
}

bool D3D12CommandList::prepareDraw(const char* call) {
    if (!require(State::RenderPass, call)) return false;
    if (!vertexBuffersChanged_) return true;
    vertexBuffersChanged_ = false;
    for (uint32_t i = 0; i < pipeline_.vertexBufferCount; ++i) {
        vertexBuffers_[i].StrideInBytes = pipeline_.strides[i];
    }
    if (pipeline_.vertexBufferCount > 0) {
        cmd_->IASetVertexBuffers(0, pipeline_.vertexBufferCount, vertexBuffers_);
    }
    return true;
}

void D3D12CommandList::draw(const DrawArgs& args) {
    if (!prepareDraw("draw()")) return;
    cmd_->DrawInstanced(args.vertexCount, args.instanceCount, args.firstVertex, args.firstInstance);
}

void D3D12CommandList::drawIndexed(const DrawIndexedArgs& args) {
    if (!prepareDraw("drawIndexed()")) return;
    cmd_->DrawIndexedInstanced(args.indexCount, args.instanceCount, args.firstIndex,
                               args.baseVertex, args.firstInstance);
}

void D3D12CommandList::drawIndexedIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) {
    if (!prepareDraw("drawIndexedIndirect()")) return;
    const D3D12Buffer* source = buffer(args, "drawIndexedIndirect()");
    if (!source) return;
    cmd_->ExecuteIndirect(device_.drawIndexedSignature.Get(), drawCount, source->resource, offset,
                          nullptr, 0);
}

void D3D12CommandList::drawIndexedIndirectCount(BufferHandle args, uint64_t offset,
                                                BufferHandle count, uint64_t countOffset,
                                                uint32_t maxDraws) {
    if (!prepareDraw("drawIndexedIndirectCount()")) return;
    const D3D12Buffer* source = buffer(args, "drawIndexedIndirectCount()");
    const D3D12Buffer* counts = buffer(count, "drawIndexedIndirectCount()");
    if (!source || !counts) return;
    cmd_->ExecuteIndirect(device_.drawIndexedSignature.Get(), maxDraws, source->resource, offset,
                          counts->resource, countOffset);
}

bool D3D12CommandList::requireMesh(const char* call) {
    if (!require(State::RenderPass, call)) return false;
    if (device_.drawMeshSignature) return true;
    error("drawing meshlets needs Feature::MeshShader");
    return false;
}

void D3D12CommandList::drawMesh(const DispatchArgs& args) {
    if (requireMesh("drawMesh()")) cmd_->DispatchMesh(args.x, args.y, args.z);
}

void D3D12CommandList::drawMeshIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) {
    if (!requireMesh("drawMeshIndirect()")) return;
    const D3D12Buffer* source = buffer(args, "drawMeshIndirect()");
    if (!source) return;
    cmd_->ExecuteIndirect(device_.drawMeshSignature.Get(), drawCount, source->resource, offset,
                          nullptr, 0);
}

void D3D12CommandList::drawMeshIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                                             uint64_t countOffset, uint32_t maxDraws) {
    if (!requireMesh("drawMeshIndirectCount()")) return;
    const D3D12Buffer* source = buffer(args, "drawMeshIndirectCount()");
    const D3D12Buffer* counts = buffer(count, "drawMeshIndirectCount()");
    if (!source || !counts) return;
    cmd_->ExecuteIndirect(device_.drawMeshSignature.Get(), maxDraws, source->resource, offset,
                          counts->resource, countOffset);
}

TransientAlloc D3D12CommandList::allocTransient(uint64_t size, uint32_t alignment) {
    return device_.allocTransient(size, alignment);
}

void D3D12CommandList::pushDebugGroup(const char* name) {
    // RenderDoc and PIX read 1 as plain text
    constexpr UINT kPlainText = 1;
    cmd_->BeginEvent(kPlainText, name, static_cast<UINT>(std::strlen(name) + 1));
}

void D3D12CommandList::popDebugGroup() { cmd_->EndEvent(); }

}
