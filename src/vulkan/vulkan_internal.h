#pragma once

#include <vk_mem_alloc.h>
#include <volk.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include "pool.h"
#include "sameframe/rhi.h"

namespace sameframe {

constexpr uint32_t kFramesInFlight = 2;
constexpr uint32_t kNoIndex = UINT32_MAX;

// the bindings in shaders/bindless.slang, which are Slang's BindlessDescriptorOptions.None
enum class BindlessKind : uint8_t { Sampler, SampledTexture, StorageTexture, StorageBuffer };
constexpr size_t kBindlessKinds = 4;
constexpr uint32_t kBindlessCounts[kBindlessKinds] = {1024, 16384, 16384, 16384};

struct BindlessSlot {
    BindlessKind kind = BindlessKind::Sampler;
    uint32_t index = kNoIndex;
};

struct VulkanBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    void* mapped = nullptr;
    uint64_t size = 0;
    Memory memory = Memory::Device;
    uint32_t bindless = kNoIndex;
};

struct VulkanTexture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;  // null for surface images
    Format format = Format::Unknown;
    Extent3D size;
    bool is3D = false;
};

struct VulkanTextureView {
    VkImageView view = VK_NULL_HANDLE;
    Format format = Format::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bindlessRead = kNoIndex;
    uint32_t bindlessWrite = kNoIndex;
};

struct VulkanSampler {
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t bindless = kNoIndex;
};

struct VulkanBindGroupLayout {
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    std::vector<BindGroupLayoutEntry> entries;
};

struct VulkanBindGroup {
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t dynamicCount = 0;
};

struct VulkanPipeline {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    VkShaderStageFlags pushConstantStages = 0;
    bool bindless = false;
};

struct VulkanTimestampHeap {
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t count = 0;
};

struct VulkanAccelStruct {
    VkAccelerationStructureKHR native = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkDeviceAddress address = 0;
    uint64_t scratchBytes = 0;
    uint32_t maxInstances = 0;
    std::vector<VkAccelerationStructureGeometryKHR> geometry;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
};

struct VulkanSurface {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    Format format = Format::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
    bool vsync = true;
    bool acquired = false;
    bool needsWait = false;
    bool outdated = false;
    uint32_t imageIndex = 0;
    VkSemaphore acquireSemaphores[kFramesInFlight] = {};
    std::vector<VkSemaphore> presentSemaphores;
    std::vector<TextureHandle> textures;
    std::vector<TextureViewHandle> views;
};

// native objects waiting for the GPU to finish with them
struct Garbage {
    std::vector<VulkanBuffer> buffers;
    std::vector<VulkanTexture> textures;
    std::vector<VkImageView> views;
    std::vector<VkSampler> samplers;
    std::vector<VkDescriptorSetLayout> layouts;
    std::vector<VulkanBindGroup> groups;
    std::vector<VulkanPipeline> pipelines;
    std::vector<VkQueryPool> queryPools;
    std::vector<VulkanAccelStruct> accelStructs;
    std::vector<BindlessSlot> bindless;

    void add(BindlessKind kind, uint32_t index) {
        if (index != kNoIndex) bindless.push_back({kind, index});
    }
};

struct AccessInfo {
    VkPipelineStageFlags2 stages = 0;
    VkAccessFlags2 access = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

VkFormat toVulkan(Format format);
bool isDepth(Format format);
uint32_t bytesPerTexel(Format format);
VkImageAspectFlags aspectOf(Format format);
AccessInfo accessInfo(Access access, bool before);
VkDescriptorType toVulkan(BindingType type);
VkShaderStageFlags toVulkan(ShaderStage stages);
VkCompareOp toVulkan(CompareOp op);
VkImageViewType toVulkan(TextureKind kind);
Result toResult(VkResult result);

class VulkanDevice;

class VulkanCommandList final : public CommandList {
public:
    explicit VulkanCommandList(VulkanDevice& device) : device_(device) {}

    Result init();
    void shutdown();
    Result begin(const char* name);
    Result finish();

    VkCommandBuffer commandBuffer() const { return cmd_; }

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

    bool require(State state, const char* call);
    bool requireMesh(const char* call);
    void error(const char* message);
    VkBuffer buffer(BufferHandle handle, const char* call);
    void beginTimestamps(const PassTimestamps& timestamps);
    void endTimestamps();
    void writeTimestamp(VkQueryPool pool, uint32_t index);
    void recordCopy(const BufferTextureCopy& copy, bool toTexture);
    VkDeviceAddress writeInstances(Span<const AccelInstance> instances);
    void waitForAccelStructs(bool built);

    VulkanDevice& device_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    State state_ = State::Idle;
    bool failed_ = false;
    bool wroteReadback_ = false;
    PassTimestamps timestamps_;
    VulkanPipeline pipeline_;
};

class VulkanDevice final : public Device {
public:
    VulkanDevice();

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
    Result check(VkResult result, const char* what);
    void setName(VkObjectType type, uint64_t object, const char* name);
    TransientAlloc allocTransient(uint64_t size, uint32_t alignment);
    VkDescriptorSet bindlessSet() const { return bindlessSet_; }
    VkDeviceAddress address(VkBuffer buffer) const;

    VkDevice device = VK_NULL_HANDLE;
    VolkDeviceTable vk = {};
    uint32_t queueFamily = 0;
    bool hasDebugUtils = false;
    bool splitsTimestamps = false;

    Pool<VulkanBuffer, BufferHandle> buffers;
    Pool<VulkanTexture, TextureHandle> textures;
    Pool<VulkanTextureView, TextureViewHandle> views;
    Pool<VulkanSampler, SamplerHandle> samplers;
    Pool<VulkanBindGroupLayout, BindGroupLayoutHandle> layouts;
    Pool<VulkanBindGroup, BindGroupHandle> groups;
    Pool<VulkanPipeline, PipelineHandle> pipelines;
    Pool<VulkanTimestampHeap, TimestampHeapHandle> timestampHeaps;
    Pool<VulkanSurface, SurfaceHandle> surfaces;
    Pool<VulkanAccelStruct, AccelStructHandle> accelStructs;

private:
    struct Frame {
        uint64_t submitValue = 0;
        std::vector<std::unique_ptr<VulkanCommandList>> lists;
        uint32_t usedLists = 0;
        Garbage garbage;
    };

    struct BindlessArray {
        uint32_t used = 0;
        std::vector<uint32_t> free;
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

    Result createInstance(const DeviceDesc& desc);
    Result pickAdapter(const DeviceDesc& desc);
    Result createLogicalDevice(const DeviceDesc& desc);
    void fillCaps();
    Result createBindlessSet();
    BindlessIndex addBindless(BindlessKind kind, const VkDescriptorBufferInfo* buffer,
                              const VkDescriptorImageInfo* image);
    Result allocateBuffer(const BufferDesc& desc, bool cpuWrites, BufferHandle* out);
    bool addGeometry(const AccelGeometry& item, VulkanAccelStruct* accel,
                     std::vector<uint32_t>* counts) const;
    Result createPipelineLayout(const PipelineLayout& desc, VkShaderStageFlags stages,
                                VkPipelineLayout* out);
    Result createShaderModule(const ShaderCode& shader, VkShaderModule* out);
    Result createSwapchain(VulkanSurface& surface);
    void destroySwapchain(VulkanSurface& surface);
    void destroySurface(VulkanSurface& surface);
    Result queueSubmit(const VkSubmitInfo2& info);
    void collect(Garbage& garbage);
    void finishRead(const PendingRead& read);

    static VKAPI_ATTR VkBool32 VKAPI_CALL onDebugMessage(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
        const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);

    LogFn log_ = nullptr;
    void* logUser_ = nullptr;
    Caps caps_;
    float timestampPeriod_ = 1.0f;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkSemaphore timeline_ = VK_NULL_HANDLE;
    bool hasSwapchain_ = false;
    bool hasLatestReady_ = false;
    bool layerKnowsMaintenance8_ = true;  // older validation layers report it as an error
    bool layerKnowsLatestReady_ = true;   // and this

    std::vector<VkDescriptorPool> descriptorPools_;
    std::mutex descriptorMutex_;

    VkDescriptorPool bindlessPool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout bindlessLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout emptyLayout_ = VK_NULL_HANDLE;  // fills unused bind groups
    VkDescriptorSet bindlessSet_ = VK_NULL_HANDLE;
    BindlessArray bindlessArrays_[kBindlessKinds];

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
    std::vector<VkCommandBufferSubmitInfo> submitScratch_;
};

}
