#include "validation/validation_device.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "validation/access_tracker.h"

namespace sameframe {

namespace {

struct GroupBuffer {
    BufferHandle buffer;
    uint64_t offset = 0;
    uint64_t size = kRemaining;
    bool writes = false;
    bool dynamic = false;
};

struct PipelineInfo {
    std::string name;
    size_t groupCount = 0;
};

using LayoutInfo = std::vector<BindGroupLayoutEntry>;
using GroupInfo = std::vector<GroupBuffer>;
using GeometryInfo = std::vector<AccelGeometry>;

// shared, because a list can outlive what it uses
template <typename HandleType, typename T>
class Registry {
public:
    void add(HandleType handle, T value) {
        const std::unique_lock<std::shared_mutex> lock(mutex_);
        items_[key(handle)] = std::make_shared<const T>(std::move(value));
    }

    void remove(HandleType handle) {
        const std::unique_lock<std::shared_mutex> lock(mutex_);
        items_.erase(key(handle));
    }

    std::shared_ptr<const T> find(HandleType handle) const {
        const std::shared_lock<std::shared_mutex> lock(mutex_);
        const auto found = items_.find(key(handle));
        return found == items_.end() ? nullptr : found->second;
    }

private:
    static uint64_t key(HandleType handle) {
        return uint64_t{handle.generation} << 32 | handle.index;
    }

    mutable std::shared_mutex mutex_;
    std::unordered_map<uint64_t, std::shared_ptr<const T>> items_;
};

struct Objects {
    BufferHandle transient;
    std::atomic<uint64_t> nextScope{1};
    Registry<BufferHandle, std::string> bufferNames;
    Registry<BindGroupLayoutHandle, LayoutInfo> layouts;
    Registry<BindGroupHandle, GroupInfo> groups;
    Registry<PipelineHandle, PipelineInfo> pipelines;
    Registry<AccelStructHandle, GeometryInfo> accelStructs;
};

class ValidationCommandList final : public CommandList {
public:
    explicit ValidationCommandList(Objects& objects) : objects_(objects) {}

    void begin(CommandList* inner) {
        inner_ = inner;
        events_.clear();
        inRenderPass_ = false;
        clearBindings();
    }

    CommandList* inner() const { return inner_; }
    const std::vector<BufferEvent>& events() const { return events_; }

    void copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src, uint64_t srcOffset,
                    uint64_t size) override {
        scope_ = objects_.nextScope++;
        use(src, Access::CopyRead, srcOffset, size, "copyBuffer()");
        use(dst, Access::CopyWrite, dstOffset, size, "copyBuffer()");
        inner_->copyBuffer(dst, dstOffset, src, srcOffset, size);
    }

    void copyBufferToTexture(const BufferTextureCopy& copy) override {
        useTextureCopy(copy, Access::CopyRead, "copyBufferToTexture()");
        inner_->copyBufferToTexture(copy);
    }

    void copyTextureToBuffer(const BufferTextureCopy& copy) override {
        useTextureCopy(copy, Access::CopyWrite, "copyTextureToBuffer()");
        inner_->copyTextureToBuffer(copy);
    }

    void buildAccelStructs(Span<const AccelBuild> builds) override {
        scope_ = objects_.nextScope++;
        for (const AccelBuild& build : builds) {
            const auto geometry = objects_.accelStructs.find(build.target);
            if (!geometry) continue;
            for (const AccelGeometry& item : *geometry) {
                const uint64_t indexBytes = item.indexType == IndexType::Uint16 ? 2 : 4;
                use(item.vertices, Access::AccelInput, item.vertexOffset,
                    uint64_t{item.vertexStride} * item.vertexCount, "buildAccelStructs()");
                use(item.indices, Access::AccelInput, item.indexOffset,
                    indexBytes * item.indexCount, "buildAccelStructs()");
            }
        }
        inner_->buildAccelStructs(builds);
    }

    void barrier(Span<const BufferBarrier> buffers, Span<const TextureBarrier> textures) override {
        for (const BufferBarrier& item : buffers) {
            BufferEvent event;
            event.buffer = item.buffer;
            event.name = nameOf(item.buffer);
            event.before = item.before;
            event.after = item.after;
            event.isBarrier = true;
            events_.push_back(std::move(event));
        }
        inner_->barrier(buffers, textures);
    }

    void beginComputePass(const ComputePassDesc& desc) override {
        clearBindings();
        inner_->beginComputePass(desc);
    }

    void endComputePass() override {
        clearBindings();
        inner_->endComputePass();
    }

    void beginRenderPass(const RenderPassDesc& desc) override {
        clearBindings();
        // draws in one pass can't have barriers between them
        scope_ = objects_.nextScope++;
        inRenderPass_ = true;
        inner_->beginRenderPass(desc);
    }

    void endRenderPass() override {
        inRenderPass_ = false;
        clearBindings();
        inner_->endRenderPass();
    }

    void setPipeline(PipelineHandle pipeline) override {
        pipeline_ = objects_.pipelines.find(pipeline);
        inner_->setPipeline(pipeline);
    }

    void setBindGroup(uint32_t index, BindGroupHandle group,
                      Span<const uint32_t> dynamicOffsets) override {
        if (index < kMaxBindGroups) {
            groups_[index] = objects_.groups.find(group);
            dynamicOffsets_[index].assign(dynamicOffsets.begin(), dynamicOffsets.end());
        }
        inner_->setBindGroup(index, group, dynamicOffsets);
    }

    void setPushConstants(const void* data, uint32_t size) override {
        inner_->setPushConstants(data, size);
    }

    void dispatch(uint32_t x, uint32_t y, uint32_t z) override {
        scope_ = objects_.nextScope++;
        useGroups("dispatch()");
        inner_->dispatch(x, y, z);
    }

    void dispatchIndirect(BufferHandle args, uint64_t offset) override {
        scope_ = objects_.nextScope++;
        use(args, Access::IndirectRead, offset, sizeof(DispatchArgs), "dispatchIndirect()");
        useGroups("dispatchIndirect()");
        inner_->dispatchIndirect(args, offset);
    }

    void setViewport(float x, float y, float width, float height) override {
        inner_->setViewport(x, y, width, height);
    }

    void setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override {
        inner_->setScissor(x, y, width, height);
    }

    void setVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t offset) override {
        if (slot >= vertexBuffers_.size()) vertexBuffers_.resize(size_t{slot} + 1);
        vertexBuffers_[slot] = {buffer, offset};
        inner_->setVertexBuffer(slot, buffer, offset);
    }

    void setIndexBuffer(BufferHandle buffer, uint64_t offset, IndexType type) override {
        indexBuffer_ = {buffer, offset};
        inner_->setIndexBuffer(buffer, offset, type);
    }

    void draw(const DrawArgs& args) override {
        useDraw(false, "draw()");
        inner_->draw(args);
    }

    void drawIndexed(const DrawIndexedArgs& args) override {
        useDraw(true, "drawIndexed()");
        inner_->drawIndexed(args);
    }

    void drawIndexedIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) override {
        const char* call = "drawIndexedIndirect()";
        use(args, Access::IndirectRead, offset, uint64_t{drawCount} * sizeof(DrawIndexedArgs),
            call);
        useDraw(true, call);
        inner_->drawIndexedIndirect(args, offset, drawCount);
    }

    void drawIndexedIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                                  uint64_t countOffset, uint32_t maxDraws) override {
        const char* call = "drawIndexedIndirectCount()";
        use(args, Access::IndirectRead, offset, uint64_t{maxDraws} * sizeof(DrawIndexedArgs), call);
        use(count, Access::IndirectRead, countOffset, sizeof(uint32_t), call);
        useDraw(true, call);
        inner_->drawIndexedIndirectCount(args, offset, count, countOffset, maxDraws);
    }

    void drawMesh(const DispatchArgs& args) override {
        useGroups("drawMesh()");
        inner_->drawMesh(args);
    }

    void drawMeshIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) override {
        const char* call = "drawMeshIndirect()";
        use(args, Access::IndirectRead, offset, uint64_t{drawCount} * sizeof(DispatchArgs), call);
        useGroups(call);
        inner_->drawMeshIndirect(args, offset, drawCount);
    }

    void drawMeshIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                               uint64_t countOffset, uint32_t maxDraws) override {
        const char* call = "drawMeshIndirectCount()";
        use(args, Access::IndirectRead, offset, uint64_t{maxDraws} * sizeof(DispatchArgs), call);
        use(count, Access::IndirectRead, countOffset, sizeof(uint32_t), call);
        useGroups(call);
        inner_->drawMeshIndirectCount(args, offset, count, countOffset, maxDraws);
    }

    TransientAlloc allocTransient(uint64_t size, uint32_t alignment) override {
        return inner_->allocTransient(size, alignment);
    }

    void pushDebugGroup(const char* name) override { inner_->pushDebugGroup(name); }
    void popDebugGroup() override { inner_->popDebugGroup(); }

private:
    struct BoundBuffer {
        BufferHandle buffer;
        uint64_t offset = 0;
    };

    std::string nameOf(BufferHandle buffer) const {
        const auto name = objects_.bufferNames.find(buffer);
        return name ? *name : std::string();
    }

    void clearBindings() {
        pipeline_ = nullptr;
        for (std::shared_ptr<const GroupInfo>& group : groups_) group = nullptr;
        vertexBuffers_.clear();
        indexBuffer_ = {};
    }

    void use(BufferHandle buffer, Access access, uint64_t offset, uint64_t size, const char* call) {
        // the GPU only reads transient memory
        if (!buffer || buffer == objects_.transient) return;
        BufferEvent event;
        event.buffer = buffer;
        event.name = nameOf(buffer);
        event.use.access = access;
        event.use.begin = offset;
        event.use.end = size == kRemaining ? UINT64_MAX : offset + size;
        event.use.scope = scope_;
        event.use.call = call;
        if (pipeline_) event.use.pipeline = pipeline_->name;
        events_.push_back(std::move(event));
    }

    void useTextureCopy(const BufferTextureCopy& copy, Access access, const char* call) {
        scope_ = objects_.nextScope++;
        const uint64_t rows = copy.rowsPerImage == 0 ? copy.size.height : copy.rowsPerImage;
        use(copy.buffer, access, copy.bufferOffset,
            copy.bytesPerRow * rows * copy.size.depthOrLayers, call);
    }

    void useGroups(const char* call) {
        if (!pipeline_) return;
        const Access read = inRenderPass_ ? Access::GraphicsRead : Access::ComputeRead;
        const Access write = inRenderPass_ ? Access::GraphicsWrite : Access::ComputeWrite;
        for (size_t i = 0; i < std::min<size_t>(pipeline_->groupCount, kMaxBindGroups); ++i) {
            if (!groups_[i]) continue;
            size_t nextOffset = 0;
            for (const GroupBuffer& item : *groups_[i]) {
                uint64_t offset = item.offset;
                if (item.dynamic && nextOffset < dynamicOffsets_[i].size()) {
                    offset += dynamicOffsets_[i][nextOffset++];
                }
                use(item.buffer, item.writes ? write : read, offset, item.size, call);
            }
        }
    }

    void useDraw(bool indexed, const char* call) {
        useGroups(call);
        // how much gets read isn't known, so only the start is checked
        for (const BoundBuffer& item : vertexBuffers_) {
            use(item.buffer, Access::VertexRead, item.offset, 1, call);
        }
        if (indexed) use(indexBuffer_.buffer, Access::IndexRead, indexBuffer_.offset, 1, call);
    }

    Objects& objects_;
    CommandList* inner_ = nullptr;
    std::vector<BufferEvent> events_;
    std::shared_ptr<const PipelineInfo> pipeline_;
    std::shared_ptr<const GroupInfo> groups_[kMaxBindGroups];
    std::vector<uint32_t> dynamicOffsets_[kMaxBindGroups];
    std::vector<BoundBuffer> vertexBuffers_;
    BoundBuffer indexBuffer_;
    uint64_t scope_ = 0;
    bool inRenderPass_ = false;
};

class ValidationDevice final : public Device {
public:
    ValidationDevice(Device* inner, const DeviceDesc& desc)
        : inner_(inner), log_(desc.log), logUser_(desc.logUser) {
        objects_.transient = inner->transientBuffer();
    }

    Device* inner() const { return inner_; }

    const Caps& caps() const override { return inner_->caps(); }

    Result createBuffer(const BufferDesc& desc, BufferHandle* out) override {
        const Result result = inner_->createBuffer(desc, out);
        if (result == Result::Ok) objects_.bufferNames.add(*out, desc.name);
        return result;
    }

    Result createTexture(const TextureDesc& desc, TextureHandle* out) override {
        return inner_->createTexture(desc, out);
    }

    Result createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) override {
        return inner_->createTextureView(desc, out);
    }

    Result createSampler(const SamplerDesc& desc, SamplerHandle* out) override {
        return inner_->createSampler(desc, out);
    }

    Result createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                 BindGroupLayoutHandle* out) override {
        const Result result = inner_->createBindGroupLayout(desc, out);
        if (result == Result::Ok) {
            LayoutInfo entries(desc.entries.begin(), desc.entries.end());
            // dynamic offsets are given in this order
            std::sort(entries.begin(), entries.end(),
                      [](const auto& a, const auto& b) { return a.slot < b.slot; });
            objects_.layouts.add(*out, std::move(entries));
        }
        return result;
    }

    Result createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) override {
        const Result result = inner_->createBindGroup(desc, out);
        const auto layout = objects_.layouts.find(desc.layout);
        if (result != Result::Ok || !layout) return result;
        GroupInfo group;
        for (const BindGroupLayoutEntry& slot : *layout) {
            const auto* entry =
                std::find_if(desc.entries.begin(), desc.entries.end(),
                             [&](const BindGroupEntry& item) { return item.slot == slot.slot; });
            if (entry == desc.entries.end() || !entry->buffer) continue;
            GroupBuffer item;
            item.buffer = entry->buffer;
            item.offset = entry->offset;
            item.size = entry->size;
            item.writes = slot.type == BindingType::StorageBufferReadWrite;
            item.dynamic = slot.type == BindingType::UniformBufferDynamic;
            group.push_back(item);
        }
        objects_.groups.add(*out, std::move(group));
        return result;
    }

    Result createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) override {
        const Result result = inner_->createComputePipeline(desc, out);
        if (result == Result::Ok) {
            objects_.pipelines.add(*out, {desc.name, desc.layout.groups.count});
        }
        return result;
    }

    Result createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) override {
        const Result result = inner_->createRenderPipeline(desc, out);
        if (result == Result::Ok) {
            objects_.pipelines.add(*out, {desc.name, desc.layout.groups.count});
        }
        return result;
    }

    Result createTimestampHeap(uint32_t count, TimestampHeapHandle* out) override {
        return inner_->createTimestampHeap(count, out);
    }

    Result createAccelStruct(const AccelStructDesc& desc, AccelStructHandle* out) override {
        const Result result = inner_->createAccelStruct(desc, out);
        if (result == Result::Ok) {
            objects_.accelStructs.add(*out, {desc.geometry.begin(), desc.geometry.end()});
        }
        return result;
    }

    uint64_t accelScratchBytes(AccelStructHandle handle) const override {
        return inner_->accelScratchBytes(handle);
    }

    Result pipelineStatus(PipelineHandle pipeline) override {
        return inner_->pipelineStatus(pipeline);
    }

    BufferHandle transientBuffer() const override { return objects_.transient; }

    void destroy(BufferHandle handle) override {
        objects_.bufferNames.remove(handle);
        inner_->destroy(handle);
    }

    void destroy(TextureHandle handle) override { inner_->destroy(handle); }
    void destroy(TextureViewHandle handle) override { inner_->destroy(handle); }
    void destroy(SamplerHandle handle) override { inner_->destroy(handle); }

    void destroy(BindGroupLayoutHandle handle) override {
        objects_.layouts.remove(handle);
        inner_->destroy(handle);
    }

    void destroy(BindGroupHandle handle) override {
        objects_.groups.remove(handle);
        inner_->destroy(handle);
    }

    void destroy(PipelineHandle handle) override {
        objects_.pipelines.remove(handle);
        inner_->destroy(handle);
    }

    void destroy(TimestampHeapHandle handle) override { inner_->destroy(handle); }

    void destroy(AccelStructHandle handle) override {
        objects_.accelStructs.remove(handle);
        inner_->destroy(handle);
    }

    BindlessIndex bindlessIndex(TextureViewHandle view, bool writable) override {
        return inner_->bindlessIndex(view, writable);
    }

    BindlessIndex bindlessIndex(SamplerHandle sampler) override {
        return inner_->bindlessIndex(sampler);
    }

    BindlessIndex bindlessIndex(BufferHandle buffer, uint32_t structStride,
                                bool writable) override {
        return inner_->bindlessIndex(buffer, structStride, writable);
    }

    Result beginFrame() override {
        const Result result = inner_->beginFrame();
        if (result == Result::Ok) usedLists_ = 0;
        return result;
    }

    void endFrame() override { inner_->endFrame(); }

    CommandList* beginCommands(const char* name) override {
        CommandList* inner = inner_->beginCommands(name);
        if (!inner) return nullptr;
        if (usedLists_ == lists_.size()) {
            lists_.push_back(std::make_unique<ValidationCommandList>(objects_));
        }
        ValidationCommandList* list = lists_[usedLists_++].get();
        list->begin(inner);
        return list;
    }

    Result submit(Span<CommandList* const> lists, SubmitId* out) override {
        std::vector<CommandList*> inner;
        std::vector<std::string> errors;
        for (CommandList* item : lists) {
            const auto* list = static_cast<const ValidationCommandList*>(item);
            inner.push_back(list ? list->inner() : nullptr);
            if (list) tracker_.apply(list->events(), &errors);
        }
        for (const std::string& error : errors) {
            if (log_) log_(LogLevel::Error, error.c_str(), logUser_);
        }
        SubmitId id = 0;
        const Result result = inner_->submit({inner.data(), inner.size()}, &id);
        if (result != Result::Ok) return result;
        lastSubmit_ = id;
        if (out) *out = id;
        return result;
    }

    bool isComplete(SubmitId id) override {
        const bool complete = inner_->isComplete(id);
        if (complete && id == lastSubmit_) tracker_.reset();
        return complete;
    }

    void poll() override { inner_->poll(); }

    Result waitFor(SubmitId id) override {
        const Result result = inner_->waitFor(id);
        if (result == Result::Ok && id == lastSubmit_) tracker_.reset();
        return result;
    }

    Result waitIdle() override {
        const Result result = inner_->waitIdle();
        if (result == Result::Ok) tracker_.reset();
        return result;
    }

    Result readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                      void* user) override {
        return inner_->readBuffer(buffer, offset, size, fn, user);
    }

    Result readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count, ReadFn fn,
                          void* user) override {
        return inner_->readTimestamps(heap, first, count, fn, user);
    }

    Result createSurface(const SurfaceDesc& desc, SurfaceHandle* out) override {
        return inner_->createSurface(desc, out);
    }

    Result resizeSurface(SurfaceHandle surface, uint32_t width, uint32_t height) override {
        return inner_->resizeSurface(surface, width, height);
    }

    Format surfaceFormat(SurfaceHandle surface) const override {
        return inner_->surfaceFormat(surface);
    }

    void destroy(SurfaceHandle handle) override { inner_->destroy(handle); }

    Result acquire(SurfaceHandle surface, SurfaceImage* out) override {
        return inner_->acquire(surface, out);
    }

    Result present(SurfaceHandle surface) override { return inner_->present(surface); }

private:
    Device* inner_ = nullptr;
    LogFn log_ = nullptr;
    void* logUser_ = nullptr;
    Objects objects_;
    AccessTracker tracker_;
    std::vector<std::unique_ptr<ValidationCommandList>> lists_;
    size_t usedLists_ = 0;
    SubmitId lastSubmit_ = 0;
};

std::mutex wrappedMutex;
std::vector<std::unique_ptr<ValidationDevice>> wrapped;

}

Device* wrapWithValidation(Device* device, const DeviceDesc& desc) {
    const std::lock_guard<std::mutex> lock(wrappedMutex);
    wrapped.push_back(std::make_unique<ValidationDevice>(device, desc));
    return wrapped.back().get();
}

Device* unwrapValidation(Device* device) {
    const std::lock_guard<std::mutex> lock(wrappedMutex);
    const auto found = std::find_if(wrapped.begin(), wrapped.end(),
                                    [&](const auto& item) { return item.get() == device; });
    if (found == wrapped.end()) return device;
    Device* inner = (*found)->inner();
    wrapped.erase(found);
    return inner;
}

}
