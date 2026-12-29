#pragma once

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "pool.h"
#include "sameframe/rhi.h"

namespace sameframe {

constexpr uint32_t kFramesInFlight = 2;
constexpr uint32_t kMaxBufferBindings = 31;
// shader bindings count up from 0, so vertex buffers go at the end
constexpr uint32_t kFirstVertexBuffer = 20;
constexpr uint32_t kMaxVertexBuffers = kMaxBufferBindings - kFirstVertexBuffer;

struct MetalBuffer {
    id<MTLBuffer> buffer = nil;
    uint64_t size = 0;
    Memory memory = Memory::Device;
};

struct MetalTexture {
    id<MTLTexture> texture = nil;
    Format format = Format::Unknown;
    Extent3D size;
    bool is3D = false;
};

struct MetalTextureView {
    id<MTLTexture> view = nil;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct MetalSampler {
    id<MTLSamplerState> sampler = nil;
};

struct MetalBindGroupLayout {
    std::vector<BindGroupLayoutEntry> entries;
    uint32_t bufferIndex = 0;
};

// what an argument buffer holds, copied into each list that uses it
struct MetalBindGroup {
    std::vector<uint64_t> words;
    std::vector<uint32_t> dynamicWords;  // in slot order
    uint32_t bufferIndex = 0;
};

struct MetalPipeline {
    id<MTLComputePipelineState> compute = nil;
    id<MTLRenderPipelineState> render = nil;
    id<MTLDepthStencilState> depth = nil;
    MTLSize workgroupSize = {1, 1, 1};
    MTLSize taskWorkgroupSize = {1, 1, 1};
    MTLSize meshWorkgroupSize = {1, 1, 1};
    bool isMesh = false;
    MTLPrimitiveType topology = MTLPrimitiveTypeTriangle;
    MTLCullMode cull = MTLCullModeNone;
    MTLWinding frontFace = MTLWindingCounterClockwise;
    uint32_t pushConstantIndex = 0;
};

struct MetalTimestampHeap {
    id<MTL4CounterHeap> heap = nil;
    id<MTLBuffer> filler = nil;
    uint32_t count = 0;
};

struct MetalAccelStruct {
    id<MTLAccelerationStructure> native = nil;
    MTL4AccelerationStructureDescriptor* desc = nil;
    uint64_t scratchBytes = 0;
    uint32_t maxInstances = 0;
};

struct MetalSurface {
    CAMetalLayer* layer = nil;
    id<CAMetalDrawable> drawable = nil;
    uint32_t width = 0;
    uint32_t height = 0;
    bool needsWait = false;
    TextureHandle texture;
    TextureViewHandle view;
};

// native objects waiting for the GPU to finish with them
struct MetalGarbage {
    std::vector<id<MTLAllocation>> allocations;
    std::vector<id> objects;
};

MTLPixelFormat toMetal(Format format);
MTLVertexFormat toMetalVertexFormat(Format format);
MTLCompareFunction toMetal(CompareOp op);
MTLTextureType toMetal(TextureKind kind);
MTLStages toStages(Access access, bool before);
NSString* toString(const char* text);
const char* errorText(NSError* error);

class MetalDevice;

// small shader inputs, written by one list and reused once its frame is done
class MetalArena {
public:
    void reset();
    void* alloc(MetalDevice& device, uint64_t size, MTLGPUAddress* address);

private:
    std::vector<id<MTLBuffer>> blocks_;
    size_t block_ = 0;
    uint64_t used_ = 0;
};

class MetalCommandList final : public CommandList {
public:
    explicit MetalCommandList(MetalDevice& device) : device_(device) {}
    MetalCommandList(const MetalCommandList&) = delete;
    MetalCommandList& operator=(const MetalCommandList&) = delete;

    Result init();
    Result begin(const char* name);
    Result finish();
    id<MTL4CommandBuffer> commandBuffer() const { return cmd_; }

    void copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src, uint64_t srcOffset,
                    uint64_t size) override;
    void copyBufferToTexture(const BufferTextureCopy& copy) override;
    void copyTextureToBuffer(const BufferTextureCopy& copy) override;
    void buildAccelStructs(Span<const AccelBuild> builds) override;
    void barrier(Span<const BufferBarrier> buffers, Span<const TextureBarrier> textures) override;
    void beginComputePass(const ComputePassDesc& desc) override;
    void endComputePass() override;
    void beginRenderPass(const RenderPassDesc& desc) override;
    void endRenderPass() override;
    void setPipeline(PipelineHandle pipeline) override;
    void setBindGroup(uint32_t index, BindGroupHandle group,
                      Span<const uint32_t> dynamicOffsets) override;
    void setPushConstants(const void* data, uint32_t size) override;
    void dispatch(uint32_t x, uint32_t y, uint32_t z) override;
    void dispatchIndirect(BufferHandle args, uint64_t offset) override;
    void setViewport(float x, float y, float width, float height) override;
    void setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
    void setVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t offset) override;
    void setIndexBuffer(BufferHandle buffer, uint64_t offset, IndexType type) override;
    void draw(const DrawArgs& args) override;
    void drawIndexed(const DrawIndexedArgs& args) override;
    void drawIndexedIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) override;
    void drawIndexedIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                                  uint64_t countOffset, uint32_t maxDraws) override;
    void drawMesh(const DispatchArgs& args) override;
    void drawMeshIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) override;
    void drawMeshIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                               uint64_t countOffset, uint32_t maxDraws) override;
    TransientAlloc allocTransient(uint64_t size, uint32_t alignment) override;
    void pushDebugGroup(const char* name) override;
    void popDebugGroup() override;

private:
    enum class State : uint8_t { Idle, Recording, ComputePass, RenderPass };

    struct Stages {
        MTLStages before = 0;
        MTLStages after = 0;

        void add(Stages other) {
            before |= other.before;
            after |= other.after;
        }
        bool covers(Stages other) const {
            return (other.before & ~before) == 0 && (other.after & ~after) == 0;
        }
        explicit operator bool() const { return before != 0 && after != 0; }
    };

    bool require(State state, const char* call);
    bool requireMesh(const char* call);
    void error(const char* message);
    const MetalBuffer* buffer(BufferHandle handle, const char* call);
    void wait(Stages stages);
    void waitForEarlier(id<MTL4CommandEncoder> encoder);
    id<MTL4ComputeCommandEncoder> openCompute(const char* name);
    id<MTL4ComputeCommandEncoder> copies();
    void closeCompute();
    id<MTL4CounterHeap> checkTimestamps(const PassTimestamps& timestamps);
    void recordCopy(const BufferTextureCopy& copy, bool toTexture);
    bool writeInstances(Span<const AccelInstance> instances, MTL4BufferRange* out);

    MetalDevice& device_;
    id<MTL4CommandAllocator> allocator_ = nil;
    id<MTL4CommandBuffer> cmd_ = nil;
    id<MTL4ArgumentTable> table_ = nil;
    id<MTL4ComputeCommandEncoder> compute_ = nil;
    id<MTL4RenderCommandEncoder> render_ = nil;
    MetalArena arena_;
    State state_ = State::Idle;
    bool failed_ = false;

    Stages pending_;     // for the next encoder
    Stages queueWaits_;  // the open encoder already waits for these
    Stages passWaits_;   // later encoders have to wait for the open one

    PassTimestamps timestamps_;
    MetalPipeline pipeline_;
    bool hasPipeline_ = false;
    uint32_t passWidth_ = 0;
    uint32_t passHeight_ = 0;
    bool emptyScissor_ = false;
    MTLGPUAddress indices_ = 0;
    uint64_t indexBytes_ = 0;
    IndexType indexType_ = IndexType::Uint32;
};

class MetalDevice final : public Device {
public:
    MetalDevice();

    Result init(const DeviceDesc& desc);
    void shutdown();

    const Caps& caps() const override { return caps_; }

    Result createBuffer(const BufferDesc& desc, BufferHandle* out) override;
    Result createTexture(const TextureDesc& desc, TextureHandle* out) override;
    Result createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) override;
    Result createSampler(const SamplerDesc& desc, SamplerHandle* out) override;
    Result createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                 BindGroupLayoutHandle* out) override;
    Result createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) override;
    Result createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) override;
    Result createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) override;
    Result createTimestampHeap(uint32_t count, TimestampHeapHandle* out) override;
    Result createAccelStruct(const AccelStructDesc& desc, AccelStructHandle* out) override;
    uint64_t accelScratchBytes(AccelStructHandle handle) const override;
    Result pipelineStatus(PipelineHandle pipeline) override;
    BufferHandle transientBuffer() const override { return transientBuffer_; }

    void destroy(BufferHandle handle) override;
    void destroy(TextureHandle handle) override;
    void destroy(TextureViewHandle handle) override;
    void destroy(SamplerHandle handle) override;
    void destroy(BindGroupLayoutHandle handle) override;
    void destroy(BindGroupHandle handle) override;
    void destroy(PipelineHandle handle) override;
    void destroy(TimestampHeapHandle handle) override;
    void destroy(AccelStructHandle handle) override;

    BindlessIndex bindlessIndex(TextureViewHandle view, bool writable) override;
    BindlessIndex bindlessIndex(SamplerHandle sampler) override;
    BindlessIndex bindlessIndex(BufferHandle buffer, uint32_t structStride, bool writable) override;

    Result beginFrame() override;
    void endFrame() override;
    CommandList* beginCommands(const char* name) override;
    Result submit(Span<CommandList* const> lists, SubmitId* out) override;
    bool isComplete(SubmitId id) override;
    void poll() override;
    Result waitFor(SubmitId id) override;
    Result waitIdle() override;
    Result readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                      void* user) override;
    Result readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count, ReadFn fn,
                          void* user) override;

    Result createSurface(const SurfaceDesc& desc, SurfaceHandle* out) override;
    Result resizeSurface(SurfaceHandle surface, uint32_t width, uint32_t height) override;
    Format surfaceFormat(SurfaceHandle surface) const override;
    void destroy(SurfaceHandle handle) override;
    Result acquire(SurfaceHandle surface, SurfaceImage* out) override;
    Result present(SurfaceHandle surface) override;

    void log(LogLevel level, const char* format, ...);
    TransientAlloc allocTransient(uint64_t size, uint32_t alignment);
    // shaders can only reach memory that's in here
    void makeResident(id<MTLAllocation> allocation);

    id<MTLDevice> device = nil;

    Pool<MetalBuffer, BufferHandle> buffers;
    Pool<MetalTexture, TextureHandle> textures;
    Pool<MetalTextureView, TextureViewHandle> views;
    Pool<MetalSampler, SamplerHandle> samplers;
    Pool<MetalBindGroupLayout, BindGroupLayoutHandle> layouts;
    Pool<MetalBindGroup, BindGroupHandle> groups;
    Pool<MetalPipeline, PipelineHandle> pipelines;
    Pool<MetalTimestampHeap, TimestampHeapHandle> timestampHeaps;
    Pool<MetalSurface, SurfaceHandle> surfaces;
    Pool<MetalAccelStruct, AccelStructHandle> accelStructs;

private:
    struct Frame {
        uint64_t submitValue = 0;
        std::vector<std::unique_ptr<MetalCommandList>> lists;
        uint32_t usedLists = 0;
        MetalGarbage garbage;
    };

    struct PendingRead {
        uint64_t submitValue = 0;
        BufferHandle buffer;
        TimestampHeapHandle heap;
        uint64_t offset = 0;
        uint64_t size = 0;
        ReadFn fn = nullptr;
        void* user = nullptr;
    };

    // filled in on one of Metal's own threads
    struct GpuErrors {
        std::mutex mutex;
        std::vector<std::string> messages;
        std::atomic<bool> any{false};
    };

    Result pickAdapter(const DeviceDesc& desc);
    void fillCaps();
    Result allocateBuffer(const BufferDesc& desc, bool cpuWrites, BufferHandle* out);
    MTL4FunctionDescriptor* createFunction(const ShaderCode& shader);
    bool checkLayout(const PipelineLayout& desc);
    template <typename Info>
    bool setFragment(Info* info, const RenderPipelineDesc& desc);
    // both nil after an error
    MTL4PipelineDescriptor* describeVertices(const RenderPipelineDesc& desc);
    MTL4PipelineDescriptor* describeMeshes(const RenderPipelineDesc& desc);
    MTL4AccelerationStructureTriangleGeometryDescriptor* createGeometry(const AccelGeometry& item);
    void collect(MetalGarbage& garbage);
    void commitResidency();
    void finishRead(const PendingRead& read);
    void releaseDrawable(MetalSurface& surface);
    Result checkErrors();

    LogFn log_ = nullptr;
    void* logUser_ = nullptr;
    Caps caps_;

    id<MTL4CommandQueue> queue_ = nil;
    id<MTL4Compiler> compiler_ = nil;
    id<MTLSharedEvent> timeline_ = nil;
    std::shared_ptr<GpuErrors> errors_ = std::make_shared<GpuErrors>();

    id<MTLResidencySet> residency_ = nil;
    std::mutex residencyMutex_;
    bool residencyChanged_ = false;

    BufferHandle transientBuffer_;
    char* transientMapped_ = nullptr;
    uint64_t transientPerFrame_ = 0;
    std::atomic<uint64_t> transientUsed_{0};

    Frame frames_[kFramesInFlight];
    std::mutex garbageMutex_;
    uint32_t frameSlot_ = 0;
    bool inFrame_ = false;
    uint64_t lastSubmit_ = 0;
    std::vector<PendingRead> reads_;
};

}
