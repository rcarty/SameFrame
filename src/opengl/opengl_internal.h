#pragma once

#include <glad/gl.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "opengl/opengl_context.h"
#include "pool.h"
#include "sameframe/rhi.h"

namespace sameframe {

constexpr uint32_t kFramesInFlight = 2;
constexpr uint32_t kMaxDynamicOffsets = 8;
constexpr uint32_t kMaxVertexBuffers = 8;
constexpr const char* kShadowLod = "GL_EXT_texture_shadow_lod";

struct OpenglFormat {
    GLenum internal = 0;  // 0 if textures can't use it
    GLenum layout = 0;
    GLenum type = 0;
    uint32_t bytes = 0;
};

struct OpenglBuffer {
    GLuint buffer = 0;
    uint64_t size = 0;
    char* mapped = nullptr;
};

struct OpenglTexture {
    GLuint texture = 0;
    GLenum target = 0;
    Format format = Format::Unknown;
    Extent3D size;
    uint32_t mipCount = 1;
};

struct OpenglTextureView {
    GLuint texture = 0;
    Format format = Format::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct OpenglSampler {
    GLuint sampler = 0;
};

struct OpenglBindGroupLayout {
    std::vector<BindGroupLayoutEntry> entries;
};

struct OpenglBinding {
    BindingType type = BindingType::UniformBuffer;
    GLuint object = 0;
    GLenum format = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint32_t dynamicIndex = 0;
};

// in the same order as its layout
struct OpenglBindGroup {
    std::vector<OpenglBinding> bindings;
    uint32_t dynamicCount = 0;
};

enum class OpenglSlotKind : uint8_t { PushConstants, Uniform, Storage, Image, Texture };

// OpenGL has no sets, so each binding a shader uses gets a number of its own
struct OpenglSlot {
    static constexpr uint32_t kNone = UINT32_MAX;

    OpenglSlotKind kind = OpenglSlotKind::Uniform;
    uint32_t set = 0;
    uint32_t binding = 0;
    // a texture is always paired with a sampler, or with none if it's only loaded from
    uint32_t samplerSet = kNone;
    uint32_t samplerBinding = kNone;
    GLuint index = 0;
};

struct OpenglPipeline {
    GLuint program = 0;
    GLuint vertexArray = 0;  // 0 for compute
    std::vector<OpenglSlot> slots;
    GLsizei strides[kMaxVertexBuffers] = {};
    uint32_t vertexBufferCount = 0;
    GLenum topology = GL_TRIANGLES;
    CullMode cull = CullMode::Back;
    bool frontCounterClockwise = true;
    bool depthTest = false;
    bool depthWrite = false;
    GLenum depthCompare = GL_ALWAYS;
    uint32_t colorCount = 0;
    BlendMode blends[kMaxColorTargets] = {};
};

struct OpenglTimestampHeap {
    std::vector<GLuint> queries;
};

struct OpenglSurface {
    OpenglWindow window;
    bool vsync = true;
    uint32_t width = 0;
    uint32_t height = 0;
    TextureHandle texture;
    TextureViewHandle view;
};

OpenglFormat toOpengl(Format format);
GLenum toOpengl(CompareOp op);
GLenum toOpengl(TextureKind kind);
bool isInteger(Format format);

// what the driver needs from the GLSL
struct GlslOptions {
    bool isNvidia = false;
    bool hasShadowLod = false;
};

// changes SPIR-V that SPIRV-Cross would get wrong, without changing what it does
std::vector<uint32_t> avoidTranslatorBugs(const std::vector<uint32_t>& code);

// adds the slots it uses, and shares numbers with those already there
bool translateShader(const ShaderCode& shader, ShaderStage stage, const GlslOptions& options,
                     std::vector<OpenglSlot>* slots, std::string* glsl, std::string* error);

// one for each set of targets, as changing them can leave NVIDIA with the last ones' depth
class OpenglFramebuffers {
public:
    struct Targets {
        GLuint colors[kMaxColorTargets] = {};
        GLuint depth = 0;
    };

    GLuint get(const Targets& targets);
    // call it before the textures go, as OpenGL reuses their names
    void forget(const std::vector<GLuint>& textures);

private:
    struct Item {
        Targets targets;
        GLuint framebuffer = 0;
    };

    std::vector<Item> items_;
};

// what the recorded commands have set so far
struct OpenglState {
    const OpenglPipeline* pipeline = nullptr;
    const OpenglBindGroup* groups[kMaxBindGroups] = {};
    uint32_t dynamicOffsets[kMaxBindGroups][kMaxDynamicOffsets] = {};
    bool groupChanged[kMaxBindGroups] = {};
    GLuint noSampler = 0;
    OpenglFramebuffers* framebuffers = nullptr;
    GLuint drawFramebuffer = 0;
    GLuint copyFramebuffer = 0;
    GLuint indexCopy = 0;
    GLenum indexType = GL_UNSIGNED_INT;
    uint64_t indexOffset = 0;

    void bindGroups();
};

// commands wait here until submit(), as only one thread can use OpenGL
class OpenglCommands {
public:
    template <typename Fn>
    void add(const Fn& fn) {
        static_assert(std::is_trivially_copyable_v<Fn> && alignof(Fn) <= alignof(Header));
        Header header;
        header.run = [](const void* data, OpenglState& state) {
            (*static_cast<const Fn*>(data))(state);
        };
        header.size = (sizeof(Fn) + alignof(Header) - 1) / alignof(Header) * alignof(Header);
        const size_t at = bytes_.size();
        bytes_.resize(at + sizeof(Header) + header.size);
        std::memcpy(bytes_.data() + at, &header, sizeof(Header));
        std::memcpy(bytes_.data() + at + sizeof(Header), static_cast<const void*>(&fn), sizeof(Fn));
    }

    void run(OpenglState& state) const {
        for (size_t at = 0; at < bytes_.size();) {
            Header header;
            std::memcpy(&header, bytes_.data() + at, sizeof(Header));
            at += sizeof(Header);
            header.run(bytes_.data() + at, state);
            at += header.size;
        }
    }

    void clear() { bytes_.clear(); }

private:
    struct Header {
        void (*run)(const void* data, OpenglState& state) = nullptr;
        size_t size = 0;
    };

    std::vector<unsigned char> bytes_;
};

class OpenglDevice;

class OpenglCommandList final : public CommandList {
public:
    explicit OpenglCommandList(OpenglDevice& device) : device_(device) {}

    void begin(const char* name);
    Result finish();
    void run(OpenglState& state) const { commands_.run(state); }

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

    struct VertexSource {
        GLuint buffer = 0;
        uint64_t offset = 0;
    };

    // what endRenderPass() still has to do
    struct PassEnd {
        GLuint resolves[kMaxColorTargets] = {};
        GLenum discards[kMaxColorTargets + 1] = {};
        uint32_t colorCount = 0;
        uint32_t discardCount = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    bool require(State state, const char* call);
    bool requireDraw(const char* call);
    void error(const char* message);
    const OpenglBuffer* buffer(BufferHandle handle, const char* call);
    const OpenglTexture* textureCopy(const BufferTextureCopy& copy, const OpenglBuffer** data);
    bool beginTimestamps(const PassTimestamps& timestamps);
    void endTimestamps();
    void clearBindings();
    // OpenGL keeps these with the pipeline, so they're set again after it changes
    void bindVertices();
    void moveIndices();

    OpenglDevice& device_;
    OpenglCommands commands_;
    State state_ = State::Idle;
    bool failed_ = false;
    const OpenglPipeline* pipeline_ = nullptr;
    VertexSource vertexBuffers_[kMaxVertexBuffers];
    VertexSource indexBuffer_;
    uint64_t indexEnd_ = 0;
    bool verticesChanged_ = false;
    GLuint endQuery_ = 0;
    PassEnd passEnd_;
};

class OpenglDevice final : public Device {
public:
    OpenglDevice();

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
    TransientAlloc allocTransient(uint64_t size, uint32_t alignment);
    uint64_t transientEnd() const { return frameSlot_ * transientPerFrame_ + transientUsed_; }

    Pool<OpenglBuffer, BufferHandle> buffers;
    Pool<OpenglTexture, TextureHandle> textures;
    Pool<OpenglTextureView, TextureViewHandle> views;
    Pool<OpenglSampler, SamplerHandle> samplers;
    Pool<OpenglBindGroupLayout, BindGroupLayoutHandle> layouts;
    // lists point at these two, so they stay put until the frame is over
    Pool<std::shared_ptr<const OpenglBindGroup>, BindGroupHandle> groups;
    Pool<std::shared_ptr<const OpenglPipeline>, PipelineHandle> pipelines;
    Pool<OpenglTimestampHeap, TimestampHeapHandle> timestampHeaps;
    Pool<OpenglSurface, SurfaceHandle> surfaces;

private:
    struct Garbage {
        std::vector<GLuint> buffers;
        std::vector<GLuint> textures;
        std::vector<GLuint> samplers;
        std::vector<GLuint> queries;
        std::vector<std::shared_ptr<const OpenglBindGroup>> groups;
        std::vector<std::shared_ptr<const OpenglPipeline>> pipelines;
    };

    struct PendingSubmit {
        SubmitId id = 0;
        GLsync fence = nullptr;
    };

    struct PendingRead {
        SubmitId after = 0;
        const char* data = nullptr;
        uint64_t size = 0;
        std::vector<GLuint> queries;  // empty when reading a buffer
        ReadFn fn = nullptr;
        void* user = nullptr;
    };

    struct Stage {
        const ShaderCode* shader = nullptr;
        ShaderStage stage = ShaderStage::None;
    };

    struct Job {
        void (*run)(void* fn) = nullptr;
        void* fn = nullptr;
        bool done = false;
    };

    // waits for the OpenGL thread to run it
    template <typename Fn>
    void onThread(Fn fn) const {
        runJob([](void* data) { (*static_cast<Fn*>(data))(); }, &fn);
    }
    void runJob(void (*run)(void* fn), void* fn) const;
    void runThread();

    Result start(const DeviceDesc& desc);
    void setFixedState();
    void stop();
    void fillCaps();
    // logs what went wrong since the last call
    bool succeeded(const char* call);
    Result createMappedBuffer(const BufferDesc& desc, GLbitfield access, BufferHandle* out);
    Result createProgram(const char* name, Span<const Stage> stages, const PipelineLayout& layout,
                         OpenglPipeline* out);
    // swaps each binding's number for its place in the layout
    Result findSlots(const PipelineLayout& layout, std::vector<OpenglSlot>* slots);
    Result addPipeline(OpenglPipeline pipeline, PipelineHandle* out);
    bool wait(SubmitId id, uint64_t timeout);
    void collect(Garbage& garbage);
    void destroyImage(OpenglSurface& surface);
    Result createImage(OpenglSurface& surface);

    LogFn log_ = nullptr;
    void* logUser_ = nullptr;
    Caps caps_;
    bool validates_ = false;
    GlslOptions glslOptions_;

    std::thread thread_;
    mutable std::mutex jobMutex_;
    mutable std::condition_variable jobAdded_;
    mutable std::condition_variable jobDone_;
    mutable std::deque<Job*> jobs_;
    bool stopping_ = false;

    std::unique_ptr<OpenglContext> context_;
    OpenglFramebuffers framebuffers_;
    GLuint copyFramebuffer_ = 0;
    GLuint noSampler_ = 0;
    GLuint indexCopy_ = 0;

    BufferHandle transientBuffer_;
    char* transientMemory_ = nullptr;
    uint64_t transientPerFrame_ = 0;
    std::atomic<uint64_t> transientUsed_{0};

    std::mutex garbageMutex_;
    Garbage garbage_[kFramesInFlight];

    std::vector<std::unique_ptr<OpenglCommandList>> lists_;
    size_t usedLists_ = 0;
    bool inFrame_ = false;
    SubmitId frameSubmits_[kFramesInFlight] = {};
    uint32_t frameSlot_ = 0;
    SubmitId lastSubmit_ = 0;
    std::atomic<SubmitId> lastComplete_{0};
    std::deque<PendingSubmit> submits_;
    std::vector<PendingRead> reads_;
};

}
