#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <D3D12MemAlloc.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include "pool.h"
#include "sameframe/rhi.h"

namespace sameframe {

using Microsoft::WRL::ComPtr;

constexpr uint32_t kFramesInFlight = 2;
constexpr uint32_t kSwapchainImages = 3;
constexpr uint32_t kMaxVertexBuffers = 16;
constexpr uint32_t kNoIndex = UINT32_MAX;

class DescriptorHeap {
public:
    // the last bindlessCount are kept apart, so single ones don't break up the rest
    HRESULT init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity,
                 bool shaderVisible, uint32_t bindlessCount = 0);

    // kNoIndex when the heap is full
    uint32_t allocate(uint32_t count);
    uint32_t allocateBindless();
    void release(uint32_t first, uint32_t count);

    ID3D12DescriptorHeap* heap() const { return heap_.Get(); }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(uint32_t index) const;

private:
    struct Range {
        uint32_t first = 0;
        uint32_t count = 0;
    };

    static uint32_t take(std::vector<Range>& free, uint32_t count);

    ComPtr<ID3D12DescriptorHeap> heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuStart_ = {};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuStart_ = {};
    uint32_t stride_ = 0;
    uint32_t bindlessStart_ = 0;
    std::vector<Range> free_;
    std::vector<Range> freeBindless_;
    std::mutex mutex_;
};

// a buffer needs a descriptor for each way it's read
struct D3D12BindlessBuffer {
    uint32_t structStride = 0;
    bool writable = false;
    uint32_t index = kNoIndex;
};

struct D3D12Buffer {
    ID3D12Resource* resource = nullptr;
    D3D12MA::Allocation* allocation = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    void* mapped = nullptr;
    uint64_t size = 0;
    Memory memory = Memory::Device;
    std::vector<D3D12BindlessBuffer> bindless;
};

struct D3D12Texture {
    ID3D12Resource* resource = nullptr;
    D3D12MA::Allocation* allocation = nullptr;  // null for surface images
    Format format = Format::Unknown;
    Extent3D size;
    uint32_t mipCount = 1;
    uint32_t layerCount = 1;
    uint32_t sampleCount = 1;
    TextureUsage usage = TextureUsage::None;
    bool is3D = false;
};

struct D3D12TextureView {
    ID3D12Resource* resource = nullptr;
    TextureKind kind = TextureKind::Tex2D;
    Format format = Format::Unknown;
    uint32_t baseMip = 0;
    uint32_t mipCount = 1;
    uint32_t baseLayer = 0;
    uint32_t layerCount = 1;
    uint32_t sampleCount = 1;
    uint32_t subresource = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t rtv = kNoIndex;
    uint32_t dsv = kNoIndex;  // the read-only one comes straight after
    uint32_t bindlessRead = kNoIndex;
    uint32_t bindlessWrite = kNoIndex;
};

struct D3D12Sampler {
    D3D12_SAMPLER_DESC desc = {};
    uint32_t bindless = kNoIndex;
};

struct D3D12BindGroupLayout {
    std::vector<BindGroupLayoutEntry> entries;  // in slot order
    uint32_t space = 0;
    uint32_t resourceCount = 0;
    uint32_t samplerCount = 0;
    uint32_t dynamicCount = 0;
};

struct D3D12BindGroup {
    uint32_t firstResource = 0;
    uint32_t resourceCount = 0;
    uint32_t firstSampler = 0;
    uint32_t samplerCount = 0;
    std::vector<D3D12_GPU_VIRTUAL_ADDRESS> dynamicBuffers;  // in slot order
};

// where each bind group landed in the root signature
struct RootGroup {
    uint32_t resources = kNoIndex;
    uint32_t samplers = kNoIndex;
    uint32_t firstDynamic = kNoIndex;
    uint32_t dynamicCount = 0;
};

struct D3D12Pipeline {
    ID3D12PipelineState* state = nullptr;
    ID3D12RootSignature* root = nullptr;
    bool compute = false;
    bool mesh = false;
    D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    uint32_t vertexBufferCount = 0;
    uint32_t strides[kMaxVertexBuffers] = {};
    RootGroup groups[kMaxBindGroups];
    uint32_t groupCount = 0;
    uint32_t pushConstants = kNoIndex;
    uint32_t pushConstantBytes = 0;
};

struct D3D12TimestampHeap {
    ID3D12QueryHeap* queries = nullptr;
    ID3D12Resource* results = nullptr;
    D3D12MA::Allocation* allocation = nullptr;
    const uint64_t* mapped = nullptr;
    uint32_t count = 0;
};

struct D3D12AccelStruct {
    ID3D12Resource* resource = nullptr;
    D3D12MA::Allocation* allocation = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    uint64_t scratchBytes = 0;
    uint32_t maxInstances = 0;
    std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometry;
};

struct D3D12Surface {
    IDXGISwapChain3* swapchain = nullptr;
    Format format = Format::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
    bool vsync = true;
    bool acquired = false;
    bool drawn = false;
    bool outdated = false;
    uint32_t imageIndex = 0;
    TextureHandle textures[kSwapchainImages];
    TextureViewHandle views[kSwapchainImages];
};

// native objects waiting for the GPU to finish with them
struct D3D12Garbage {
    struct Descriptors {
        DescriptorHeap* heap = nullptr;
        uint32_t first = 0;
        uint32_t count = 0;
    };
    std::vector<IUnknown*> objects;
    std::vector<Descriptors> descriptors;

    void add(IUnknown* object) {
        if (object) objects.push_back(object);
    }
    void add(DescriptorHeap& heap, uint32_t first, uint32_t count) {
        if (count > 0 && first != kNoIndex) descriptors.push_back({&heap, first, count});
    }
};

struct D3D12AccessInfo {
    D3D12_BARRIER_SYNC sync = D3D12_BARRIER_SYNC_NONE;
    D3D12_BARRIER_ACCESS access = D3D12_BARRIER_ACCESS_COMMON;
    D3D12_BARRIER_LAYOUT layout = D3D12_BARRIER_LAYOUT_UNDEFINED;
};

DXGI_FORMAT toDxgi(Format format);
bool isDepth(DXGI_FORMAT format);
uint32_t dxgiTexelBytes(Format format);
D3D12AccessInfo bufferAccess(Access access);
D3D12AccessInfo textureAccess(Access access, bool before);
D3D12_COMPARISON_FUNC toD3D12(CompareOp op);
bool isSampler(BindingType type);
Result hresultToResult(HRESULT result);
D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS accelInputs(const D3D12AccelStruct& accel);

class D3D12Device;

class D3D12CommandList final : public CommandList {
public:
    explicit D3D12CommandList(D3D12Device& device) : device_(device) {}

    Result init();
    Result begin(const char* name);
    Result finish();

    ID3D12CommandList* native() const { return cmd_.Get(); }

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

    struct Resolve {
        D3D12TextureView from;
        D3D12TextureView to;
    };

    bool require(State state, const char* call);
    void error(const char* message);
    const D3D12Buffer* buffer(BufferHandle handle, const char* call);
    void beginTimestamps(const PassTimestamps& timestamps);
    void endTimestamps();
    void recordCopy(const BufferTextureCopy& copy, bool toTexture);
    D3D12_GPU_VIRTUAL_ADDRESS writeInstances(Span<const AccelInstance> instances);
    void waitForAccelStructs(bool built);
    void resolveTargets();
    bool prepareDraw(const char* call);
    bool requireMesh(const char* call);

    D3D12Device& device_;
    ComPtr<ID3D12CommandAllocator> allocator_;
    ComPtr<ID3D12GraphicsCommandList7> cmd_;
    State state_ = State::Idle;
    bool failed_ = false;
    PassTimestamps timestamps_;
    D3D12Pipeline pipeline_;
    D3D12_VERTEX_BUFFER_VIEW vertexBuffers_[kMaxVertexBuffers] = {};
    bool vertexBuffersChanged_ = false;
    Resolve resolves_[kMaxColorTargets];
    uint32_t resolveCount_ = 0;
};

class D3D12Device final : public Device {
public:
    D3D12Device();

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
    Result check(HRESULT result, const char* what);
    TransientAlloc allocTransient(uint64_t size, uint32_t alignment);

    ComPtr<ID3D12Device10> device;
    ComPtr<ID3D12CommandSignature> dispatchSignature;
    ComPtr<ID3D12CommandSignature> drawIndexedSignature;
    ComPtr<ID3D12CommandSignature> drawMeshSignature;  // null without Feature::MeshShader
    DescriptorHeap resourceHeap;
    DescriptorHeap samplerHeap;
    DescriptorHeap rtvHeap;
    DescriptorHeap dsvHeap;

    Pool<D3D12Buffer, BufferHandle> buffers;
    Pool<D3D12Texture, TextureHandle> textures;
    Pool<D3D12TextureView, TextureViewHandle> views;
    Pool<D3D12Sampler, SamplerHandle> samplers;
    Pool<D3D12BindGroupLayout, BindGroupLayoutHandle> layouts;
    Pool<D3D12BindGroup, BindGroupHandle> groups;
    Pool<D3D12Pipeline, PipelineHandle> pipelines;
    Pool<D3D12TimestampHeap, TimestampHeapHandle> timestampHeaps;
    Pool<D3D12Surface, SurfaceHandle> surfaces;
    Pool<D3D12AccelStruct, AccelStructHandle> accelStructs;

private:
    struct Frame {
        uint64_t submitValue = 0;
        std::vector<std::unique_ptr<D3D12CommandList>> lists;
        uint32_t usedLists = 0;
        D3D12Garbage garbage;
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

    Result createFactory(const DeviceDesc& desc);
    Result pickAdapter(const DeviceDesc& desc);
    Result createQueue();
    Result createSignatures();
    void listenForMessages();
    void fillCaps(const DXGI_ADAPTER_DESC3& adapter);
    Result allocateBuffer(const BufferDesc& desc, bool cpuWrites, BufferHandle* out);
    bool addGeometry(const AccelGeometry& item, D3D12AccelStruct* accel) const;
    Result createRootSignature(const PipelineLayout& desc, bool compute, D3D12Pipeline* pipeline);
    Result addPipeline(D3D12Pipeline& pipeline, HRESULT created, const char* name,
                       PipelineHandle* out);
    BindlessIndex addBindless(const BindGroupLayoutEntry& slot, const BindGroupEntry& entry);
    bool writeDescriptor(const BindGroupLayoutEntry& slot, const BindGroupEntry& entry,
                         D3D12_CPU_DESCRIPTOR_HANDLE target);
    bool writeTexture(const D3D12TextureView& view, bool writable,
                      D3D12_CPU_DESCRIPTOR_HANDLE target);
    Result wrapImages(D3D12Surface& surface);
    void releaseImages(D3D12Surface& surface);
    void destroySurface(D3D12Surface& surface);
    Result signal();
    void collect(D3D12Garbage& garbage);
    void finishRead(const PendingRead& read, Result result);

    static void CALLBACK onDebugMessage(D3D12_MESSAGE_CATEGORY category,
                                        D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id,
                                        const char* message, void* user);

    LogFn log_ = nullptr;
    void* logUser_ = nullptr;
    Caps caps_;
    uint64_t timestampFrequency_ = 1;

    ComPtr<ID3D12DeviceFactory> deviceFactory_;
    ComPtr<IDXGIFactory6> factory_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    ComPtr<D3D12MA::Allocator> allocator_;
    ComPtr<ID3D12InfoQueue1> infoQueue_;
    DWORD messageCookie_ = 0;
    bool hasTearing_ = false;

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
    std::vector<ID3D12CommandList*> submitScratch_;
};

template <typename T>
void setD3D12Name(T* object, const char* name) {
    if (!object || !name || !*name) return;
    UINT length = 0;
    while (name[length] != 0) ++length;
    object->SetPrivateData(WKPDID_D3DDebugObjectName, length, name);
}

}
