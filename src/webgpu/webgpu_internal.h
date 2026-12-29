#pragma once

#include <webgpu/webgpu.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "pool.h"
#include "sameframe/rhi.h"

namespace sameframe {

constexpr uint32_t kFramesInFlight = 2;

struct WebgpuBuffer {
    WGPUBuffer buffer = nullptr;
    uint64_t size = 0;
    Memory memory = Memory::Device;
};

struct WebgpuTexture {
    WGPUTexture texture = nullptr;
    Format format = Format::Unknown;
};

struct WebgpuTextureView {
    WGPUTextureView view = nullptr;
};

struct WebgpuSampler {
    WGPUSampler sampler = nullptr;
};

struct WebgpuBindGroupLayout {
    WGPUBindGroupLayout layout = nullptr;
    std::vector<BindGroupLayoutEntry> entries;
};

struct WebgpuBindGroup {
    WGPUBindGroup group = nullptr;
    uint32_t dynamicCount = 0;
};

struct WebgpuPipeline {
    WGPURenderPipeline render = nullptr;
    WGPUComputePipeline compute = nullptr;
    Result status = Result::NotReady;
};

struct WebgpuTimestampHeap {
    WGPUQuerySet set = nullptr;
    WGPUBuffer resolve = nullptr;
    uint32_t count = 0;
};

struct WebgpuSurface {
    WGPUSurface surface = nullptr;
    WGPUPresentMode presentMode = WGPUPresentMode_Fifo;
    Format format = Format::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
    bool outdated = true;
    TextureHandle texture;
    TextureViewHandle view;
};

struct TransientRange {
    uint64_t begin = 0;
    uint64_t end = 0;
};

WGPUStringView toWebgpu(const char* text);
std::string toString(WGPUStringView text);
WGPUTextureFormat toWebgpu(Format format);
WGPUVertexFormat toVertexFormat(Format format);
WGPUCompareFunction toWebgpu(CompareOp op);
WGPUTextureViewDimension toWebgpu(TextureKind kind);
WGPUShaderStage toWebgpu(ShaderStage stages);

class WebgpuDevice;

class WebgpuCommandList final : public CommandList {
public:
    explicit WebgpuCommandList(WebgpuDevice& device) : device_(device) {}
    ~WebgpuCommandList() { reset(); }
    WebgpuCommandList(const WebgpuCommandList&) = delete;
    WebgpuCommandList& operator=(const WebgpuCommandList&) = delete;

    Result begin(const char* name);
    Result finish(WGPUCommandBuffer* out);

    const std::vector<TransientRange>& transientRanges() const { return transientRanges_; }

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

    void reset();
    bool require(State state, const char* call);
    void error(const char* message);
    WGPUBuffer buffer(BufferHandle handle, const char* call);
    WGPUPassTimestampWrites timestampWrites(const PassTimestamps& timestamps);
    bool textureCopy(const BufferTextureCopy& copy, WGPUTexelCopyBufferInfo* data,
                     WGPUTexelCopyTextureInfo* texture);

    WebgpuDevice& device_;
    WGPUCommandEncoder encoder_ = nullptr;
    WGPUComputePassEncoder compute_ = nullptr;
    WGPURenderPassEncoder render_ = nullptr;
    State state_ = State::Idle;
    bool failed_ = false;
    bool hasPipeline_ = false;
    std::vector<TransientRange> transientRanges_;
};

class WebgpuDevice final : public Device {
public:
    WebgpuDevice();

    void start(const DeviceDesc& desc, DeviceFn fn, void* user);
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
    uint64_t accelScratchBytes(AccelStructHandle /*handle*/) const override { return 0; }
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
    void destroy(AccelStructHandle /*handle*/) override {}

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
    TransientAlloc allocTransient(uint64_t size, uint32_t alignment, uint64_t* previousEnd);

    WGPUDevice device = nullptr;

    Pool<WebgpuBuffer, BufferHandle> buffers;
    Pool<WebgpuTexture, TextureHandle> textures;
    Pool<WebgpuTextureView, TextureViewHandle> views;
    Pool<WebgpuSampler, SamplerHandle> samplers;
    Pool<WebgpuBindGroupLayout, BindGroupLayoutHandle> layouts;
    Pool<WebgpuBindGroup, BindGroupHandle> groups;
    Pool<WebgpuPipeline, PipelineHandle> pipelines;
    Pool<WebgpuTimestampHeap, TimestampHeapHandle> timestampHeaps;
    Pool<WebgpuSurface, SurfaceHandle> surfaces;

private:
    struct Startup;
    struct PendingRead;
    struct PendingPipeline;

    struct PendingSubmit {
        SubmitId id = 0;
        WGPUFuture future = {};
    };

    Result createInstance();
    void requestAdapter(Startup* startup);
    void requestDevice(Startup* startup);
    static size_t loadCached(const void* key, size_t keySize, void* value, size_t valueSize,
                             void* user);
    static void storeCached(const void* key, size_t keySize, const void* value, size_t valueSize,
                            void* user);
    void finishStartup(Startup* startup, Result result);
    static void completeStartup(Startup* startup);
    bool acceptAdapter(WGPUAdapter adapter, const Startup& startup);
    void fillCaps(const WGPUAdapterInfo& info);
    Result createTransientBuffer(uint32_t bytesPerFrame);

    WGPUCallbackMode callbackMode() const;
    bool wait(WGPUFuture future, uint64_t timeout);
    WGPUBuffer createNativeBuffer(const char* name, uint64_t size, WGPUBufferUsage usage);
    Result createPipelineLayout(const PipelineLayout& desc, WGPUPipelineLayout* out);
    Result createShaderModule(const ShaderCode& shader, WGPUShaderModule* out);
    bool shaderParsed(WGPUShaderModule module);
    PendingPipeline* addPipeline(PipelineHandle* out);
    void catchErrors();
    static void pipelineReady(void* user, WGPUCreatePipelineAsyncStatus status,
                              WebgpuPipeline pipeline, WGPUStringView message);
    Result finishPipeline(WebgpuPipeline pipeline, PipelineHandle* out);
    Result startRead(WGPUCommandEncoder encoder, WGPUBuffer source, uint64_t offset, uint64_t size,
                     ReadFn fn, void* user);
    void finishRead(PendingRead* read, WGPUMapAsyncStatus status);
    void submitDone();
    void configure(WebgpuSurface& surface);
    void releaseImage(WebgpuSurface& surface);
    void collect();

    LogFn log_ = nullptr;
    void* logUser_ = nullptr;
    Caps caps_;

    WGPUInstance instance_ = nullptr;
    WGPUAdapter adapter_ = nullptr;
    WGPUQueue queue_ = nullptr;
    bool canBlock_ = false;
    std::atomic<bool> lost_{false};

    // compiled shaders, as pipelines and reloads often share them
    std::mutex cacheMutex_;
    std::unordered_map<std::string, std::string> cache_;

    BufferHandle transientBuffer_;
    std::unique_ptr<char[]> transientMemory_;
    uint64_t transientSize_ = 0;
    std::atomic<uint64_t> transientUsed_{0};

    // buffers and textures that a list from this frame might still use
    std::mutex garbageMutex_;
    std::vector<WGPUBuffer> oldBuffers_;
    std::vector<WGPUTexture> oldTextures_;

    std::vector<std::unique_ptr<WebgpuCommandList>> lists_;
    size_t usedLists_ = 0;
    bool inFrame_ = false;
    SubmitId frameSubmits_[kFramesInFlight] = {};
    uint32_t frameSlot_ = 0;
    SubmitId lastSubmit_ = 0;
    std::vector<PendingSubmit> submits_;
    std::vector<std::unique_ptr<PendingRead>> reads_;
};

}
