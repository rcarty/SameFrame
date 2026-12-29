#pragma once

#include <cstddef>
#include <cstdint>

namespace sameframe {

template <typename T>
struct Span {
    T* data = nullptr;
    size_t count = 0;

    constexpr Span() = default;
    constexpr Span(T* d, size_t n) : data(d), count(n) {}
    template <size_t N>
    constexpr Span(T (&a)[N]) : data(a), count(N) {}

    // no initializer_list constructor, it would dangle in a desc
    constexpr T* begin() const { return data; }
    constexpr T* end() const { return data + count; }
    constexpr T& operator[](size_t i) const { return data[i]; }
};

template <typename Tag>
struct Handle {
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 is null

    constexpr explicit operator bool() const { return generation != 0; }
    constexpr bool operator==(Handle o) const {
        return index == o.index && generation == o.generation;
    }
    constexpr bool operator!=(Handle o) const { return !(*this == o); }
};

using BufferHandle = Handle<struct BufferTag>;
using TextureHandle = Handle<struct TextureTag>;
using TextureViewHandle = Handle<struct TextureViewTag>;
using SamplerHandle = Handle<struct SamplerTag>;
using BindGroupLayoutHandle = Handle<struct BindGroupLayoutTag>;
using BindGroupHandle = Handle<struct BindGroupTag>;
using PipelineHandle = Handle<struct PipelineTag>;
using TimestampHeapHandle = Handle<struct TimestampHeapTag>;
using SurfaceHandle = Handle<struct SurfaceTag>;
using AccelStructHandle = Handle<struct AccelStructTag>;

template <typename E>
struct IsFlags {
    static constexpr bool kValue = false;
};
template <bool B, typename T>
struct EnableIf {};
template <typename T>
struct EnableIf<true, T> {
    using Type = T;
};
template <typename E>
constexpr typename EnableIf<IsFlags<E>::kValue, E>::Type operator|(E a, E b) {
    return static_cast<E>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
template <typename E>
constexpr typename EnableIf<IsFlags<E>::kValue, bool>::Type hasAny(E flags, E bits) {
    return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(bits)) != 0;
}

enum class Result : uint8_t {
    Ok,
    NotReady,
    Unsupported,
    InvalidArgument,
    OutOfMemory,
    SurfaceOutdated,
    DeviceLost,
};

enum class Backend : uint8_t { Vulkan, D3D12, WebGPU, Metal, OpenGL };

enum class LogLevel : uint8_t { Info, Warning, Error };
// can be called from any thread
using LogFn = void (*)(LogLevel level, const char* message, void* user);

struct Extent3D {
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t depthOrLayers = 1;
};

struct Origin3D {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t zOrLayer = 0;
};

enum class Feature : uint32_t {
    None = 0,
    Bindless = 1u << 0,
    DrawIndirectCount = 1u << 1,
    WaveOps = 1u << 2,
    Timestamps = 1u << 3,
    BlockingWait = 1u << 4,
    RayQuery = 1u << 5,
    MeshShader = 1u << 6,
    Atomic64MinMax = 1u << 7,  // storage buffers only
};
template <>
struct IsFlags<Feature> {
    static constexpr bool kValue = true;
};

constexpr uint32_t kRemaining = 0;
constexpr uint32_t kMaxBindGroups = 4;
constexpr uint32_t kMaxColorTargets = 8;
constexpr uint32_t kMaxPushConstantBytes = 64;
constexpr uint32_t kUniformAlignment = 256;
constexpr uint32_t kTextureRowAlignment = 256;
constexpr uint32_t kTextureOffsetAlignment = 512;
constexpr uint32_t kAccelScratchAlignment = 256;

struct Caps {
    Backend backend = Backend::Vulkan;
    Feature features = Feature::None;
    char adapterName[256] = {};
    char driver[256] = {};  // its version, in the driver's own words
    uint64_t maxBufferSize = 0;
    uint64_t maxStorageBindingSize = 0;
    uint32_t maxStorageBuffersPerStage = 0;
    uint32_t maxTextureSize2D = 0;
    uint32_t maxWorkgroupsPerDimension = 0;
    uint32_t minWaveSize = 0;
    uint32_t maxWaveSize = 0;
};

enum class Format : uint8_t {
    Unknown,
    R8Unorm,
    RG8Unorm,
    RGBA8Unorm,
    RGBA8UnormSrgb,
    BGRA8Unorm,
    BGRA8UnormSrgb,
    RGB10A2Unorm,
    RG11B10Float,
    R16Float,
    RG16Float,
    RGBA16Float,
    R32Uint,
    R32Float,
    RG32Uint,
    RG32Float,
    RGB32Float,
    RGBA32Uint,
    RGBA32Float,
    Depth32Float,  // reversed Z, clear to 0
};

enum class Memory : uint8_t {
    Device,
    Readback,
};

enum class BufferUsage : uint32_t {
    None = 0,
    CopySrc = 1u << 0,
    CopyDst = 1u << 1,
    Vertex = 1u << 2,
    Index = 1u << 3,
    Uniform = 1u << 4,
    Storage = 1u << 5,
    Indirect = 1u << 6,
    AccelInput = 1u << 7,  // geometry for Device::createAccelStruct()
};
template <>
struct IsFlags<BufferUsage> {
    static constexpr bool kValue = true;
};

struct BufferDesc {
    const char* name = "";
    uint64_t size = 0;
    BufferUsage usage = BufferUsage::None;
    Memory memory = Memory::Device;
};

enum class TextureUsage : uint32_t {
    None = 0,
    CopySrc = 1u << 0,
    CopyDst = 1u << 1,
    Sampled = 1u << 2,
    Storage = 1u << 3,
    RenderTarget = 1u << 4,
};
template <>
struct IsFlags<TextureUsage> {
    static constexpr bool kValue = true;
};

enum class TextureKind : uint8_t { Tex2D, Tex2DArray, TexCube, Tex3D };

struct TextureDesc {
    const char* name = "";
    TextureKind kind = TextureKind::Tex2D;
    Format format = Format::Unknown;
    Extent3D size;
    uint32_t mipCount = 1;
    uint32_t sampleCount = 1;  // 1 or 4
    TextureUsage usage = TextureUsage::None;
};

struct TextureViewDesc {
    TextureHandle texture;
    TextureKind kind = TextureKind::Tex2D;
    Format format = Format::Unknown;  // Unknown means the texture's own
    uint32_t baseMip = 0;
    uint32_t mipCount = kRemaining;
    uint32_t baseLayer = 0;
    uint32_t layerCount = kRemaining;
};

enum class Filter : uint8_t { Nearest, Linear };
enum class AddressMode : uint8_t { Repeat, MirrorRepeat, ClampToEdge };
enum class CompareOp : uint8_t {
    Never,
    Less,
    Equal,
    LessEqual,
    Greater,
    NotEqual,
    GreaterEqual,
    Always
};

struct SamplerDesc {
    Filter minFilter = Filter::Linear;
    Filter magFilter = Filter::Linear;
    Filter mipFilter = Filter::Linear;
    AddressMode addressU = AddressMode::Repeat;
    AddressMode addressV = AddressMode::Repeat;
    AddressMode addressW = AddressMode::Repeat;
    uint32_t maxAnisotropy = 1;
    bool comparison = false;
    CompareOp compare = CompareOp::Always;
};

enum class ShaderStage : uint32_t {
    None = 0,
    Vertex = 1u << 0,
    Fragment = 1u << 1,
    Compute = 1u << 2,
    Task = 1u << 3,  // D3D12 calls it an amplification shader
    Mesh = 1u << 4,
};
template <>
struct IsFlags<ShaderStage> {
    static constexpr bool kValue = true;
};

enum class BindingType : uint8_t {
    UniformBuffer,
    UniformBufferDynamic,
    StorageBufferRead,
    StorageBufferReadWrite,
    SampledTexture,
    StorageTextureWrite,
    StorageTextureReadWrite,
    Sampler,
    ComparisonSampler,
    AccelStruct,
};

enum class SampleType : uint8_t { Float, UnfilterableFloat, Uint, Depth };

struct BindGroupLayoutEntry {
    uint32_t slot = 0;
    uint32_t nativeSlot = 0;  // D3D12 register or Metal argument buffer index
    BindingType type = BindingType::UniformBuffer;
    ShaderStage stages = ShaderStage::None;
    TextureKind textureKind = TextureKind::Tex2D;
    Format storageFormat = Format::Unknown;
    SampleType sampleType = SampleType::Float;
    uint32_t structStride = 0;  // 0 means raw
};

struct BindGroupLayoutDesc {
    const char* name = "";
    uint32_t nativeSpace = 0;  // D3D12 space or Metal buffer index
    Span<const BindGroupLayoutEntry> entries;
};

struct BindGroupEntry {
    uint32_t slot = 0;
    BufferHandle buffer;
    uint64_t offset = 0;
    uint64_t size = kRemaining;
    TextureViewHandle texture;
    SamplerHandle sampler;
    AccelStructHandle accelStruct;  // a top level
};

struct BindGroupDesc {
    const char* name = "";
    BindGroupLayoutHandle layout;
    Span<const BindGroupEntry> entries;
};

// a heap index or a Metal resource ID, so never do maths on it
struct BindlessIndex {
    uint64_t value = UINT64_MAX;  // null

    constexpr explicit operator bool() const { return value != UINT64_MAX; }
};

enum class IndexType : uint8_t { Uint16, Uint32 };

// triangles, with an RGB32Float position at the start of each vertex
struct AccelGeometry {
    BufferHandle vertices;
    uint64_t vertexOffset = 0;
    uint32_t vertexStride = 0;
    uint32_t vertexCount = 0;
    BufferHandle indices;
    uint64_t indexOffset = 0;
    uint32_t indexCount = 0;
    IndexType indexType = IndexType::Uint32;
    bool opaque = true;  // false lets the shader accept or skip each hit
};

// a bottom level has geometry, and a top level has room for instances of them
struct AccelStructDesc {
    const char* name = "";
    Span<const AccelGeometry> geometry;
    uint32_t maxInstances = 0;
};

struct AccelInstance {
    AccelStructHandle bottomLevel;
    float worldFromLocal[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};  // rows
    uint32_t id = 0;                                                  // 24 bits
    uint8_t mask = 0xff;
    bool doubleSided = false;  // ignores the ray's culling flags
};

struct AccelBuild {
    AccelStructHandle target;
    Span<const AccelInstance> instances;  // for a top level
    BufferHandle scratch;                 // BufferUsage::Storage, and not shared within a call
    uint64_t scratchOffset = 0;           // multiple of kAccelScratchAlignment
};

struct ShaderCode {
    Span<const uint8_t> code;
    const char* entryPoint = "main";
};

struct PipelineLayout {
    Span<const BindGroupLayoutHandle> groups;
    uint32_t pushConstantBytes = 0;
    uint32_t pushConstantNativeSlot = 0;  // D3D12 register or Metal buffer index
    bool bindless = false;                // needs Feature::Bindless
};

struct ComputePipelineDesc {
    const char* name = "";
    ShaderCode shader;
    PipelineLayout layout;
    uint32_t workgroupSize[3] = {1, 1, 1};
};

enum class Topology : uint8_t { TriangleList, TriangleStrip, LineList, PointList };
enum class CullMode : uint8_t { None, Front, Back };
enum class BlendMode : uint8_t { Opaque, Alpha, PremultipliedAlpha, Additive };

struct VertexAttribute {
    uint32_t location = 0;
    uint32_t bufferSlot = 0;
    uint32_t offset = 0;
    Format format = Format::Unknown;
    const char* semantic = "";
    uint32_t semanticIndex = 0;
};

struct VertexBufferLayout {
    uint32_t stride = 0;
    bool perInstance = false;
};

struct ColorTargetState {
    Format format = Format::Unknown;
    BlendMode blend = BlendMode::Opaque;
};

struct RenderPipelineDesc {
    const char* name = "";
    ShaderCode vertex;
    // instead of vertex and its buffers, with Feature::MeshShader, and task can be left out
    ShaderCode task;
    ShaderCode mesh;
    uint32_t taskWorkgroupSize[3] = {1, 1, 1};
    uint32_t meshWorkgroupSize[3] = {1, 1, 1};
    ShaderCode fragment;
    PipelineLayout layout;
    Span<const VertexBufferLayout> vertexBuffers;
    Span<const VertexAttribute> vertexAttributes;
    Topology topology = Topology::TriangleList;
    IndexType stripIndexType = IndexType::Uint32;
    CullMode cull = CullMode::Back;
    bool frontCounterClockwise = true;
    Span<const ColorTargetState> colorTargets;
    Format depthFormat = Format::Unknown;
    bool depthWrite = false;
    CompareOp depthCompare = CompareOp::Always;
    uint32_t sampleCount = 1;
};

enum class Access : uint32_t {
    None = 0,  // old contents are discarded
    CopyRead = 1u << 0,
    CopyWrite = 1u << 1,
    IndirectRead = 1u << 2,
    VertexRead = 1u << 3,
    IndexRead = 1u << 4,
    ComputeRead = 1u << 5,
    ComputeWrite = 1u << 6,
    GraphicsRead = 1u << 7,
    GraphicsWrite = 1u << 8,
    ColorTarget = 1u << 9,
    DepthRead = 1u << 10,
    DepthWrite = 1u << 11,
    Present = 1u << 12,
    AccelInput = 1u << 13,
};
template <>
struct IsFlags<Access> {
    static constexpr bool kValue = true;
};

struct BufferBarrier {
    BufferHandle buffer;
    Access before = Access::None;
    Access after = Access::None;
};

struct TextureBarrier {
    TextureHandle texture;
    Access before = Access::None;
    Access after = Access::None;
    uint32_t baseMip = 0;
    uint32_t mipCount = kRemaining;
    uint32_t baseLayer = 0;
    uint32_t layerCount = kRemaining;
};

struct PassTimestamps {
    TimestampHeapHandle heap;
    uint32_t beginIndex = 0;
    uint32_t endIndex = 1;
};

enum class LoadOp : uint8_t { Load, Clear, DontCare };
enum class StoreOp : uint8_t { Store, DontCare };

struct ColorAttachment {
    TextureViewHandle view;
    TextureViewHandle resolve;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::Store;
    float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct DepthAttachment {
    TextureViewHandle view;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::DontCare;
    float clear = 0.0f;
    bool readOnly = false;
};

struct RenderPassDesc {
    const char* name = "";
    Span<const ColorAttachment> colors;
    DepthAttachment depth;
    PassTimestamps timestamps;
};

struct ComputePassDesc {
    const char* name = "";
    PassTimestamps timestamps;
};

struct TransientAlloc {
    void* cpu = nullptr;
    BufferHandle buffer;
    uint64_t offset = 0;
};

struct BufferTextureCopy {
    BufferHandle buffer;
    uint64_t bufferOffset = 0;  // multiple of kTextureOffsetAlignment
    uint32_t bytesPerRow = 0;   // multiple of kTextureRowAlignment
    uint32_t rowsPerImage = 0;
    TextureHandle texture;
    uint32_t mip = 0;
    Origin3D origin;
    Extent3D size;
};

struct DrawArgs {
    uint32_t vertexCount = 0;
    uint32_t instanceCount = 1;
    uint32_t firstVertex = 0;
    uint32_t firstInstance = 0;
};
struct DrawIndexedArgs {
    uint32_t indexCount = 0;
    uint32_t instanceCount = 1;
    uint32_t firstIndex = 0;
    int32_t baseVertex = 0;
    uint32_t firstInstance = 0;
};
struct DispatchArgs {
    uint32_t x = 1;
    uint32_t y = 1;
    uint32_t z = 1;
};
static_assert(sizeof(DrawArgs) == 16 && sizeof(DrawIndexedArgs) == 20 && sizeof(DispatchArgs) == 12,
              "indirect argument structs must be tightly packed");

// use one per thread, it has no locks
class CommandList {
public:
    // offsets and size are multiples of 4, and the buffers must differ
    virtual void copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src,
                            uint64_t srcOffset, uint64_t size) = 0;
    virtual void copyBufferToTexture(const BufferTextureCopy& copy) = 0;
    virtual void copyTextureToBuffer(const BufferTextureCopy& copy) = 0;

    // later builds and shaders wait for these, so only the geometry needs barriers
    virtual void buildAccelStructs(Span<const AccelBuild> builds) = 0;

    // not inside a render pass
    virtual void barrier(Span<const BufferBarrier> buffers,
                         Span<const TextureBarrier> textures) = 0;

    virtual void beginComputePass(const ComputePassDesc& desc) = 0;
    virtual void endComputePass() = 0;
    virtual void beginRenderPass(const RenderPassDesc& desc) = 0;
    virtual void endRenderPass() = 0;

    virtual void setPipeline(PipelineHandle pipeline) = 0;
    virtual void setBindGroup(uint32_t index, BindGroupHandle group,
                              Span<const uint32_t> dynamicOffsets = {}) = 0;
    virtual void setPushConstants(const void* data, uint32_t size) = 0;

    virtual void dispatch(uint32_t x, uint32_t y, uint32_t z) = 0;
    virtual void dispatchIndirect(BufferHandle args, uint64_t offset) = 0;

    // clip space is Y up and Z 0 to 1 on every backend
    virtual void setViewport(float x, float y, float width, float height) = 0;
    virtual void setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) = 0;
    virtual void setVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t offset) = 0;
    virtual void setIndexBuffer(BufferHandle buffer, uint64_t offset, IndexType type) = 0;
    virtual void draw(const DrawArgs& args) = 0;
    virtual void drawIndexed(const DrawIndexedArgs& args) = 0;
    virtual void drawIndexedIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) = 0;
    virtual void drawIndexedIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                                          uint64_t countOffset, uint32_t maxDraws) = 0;

    // these start task or mesh workgroups, at most 65535 each way and 4194304 in all
    virtual void drawMesh(const DispatchArgs& args) = 0;
    virtual void drawMeshIndirect(BufferHandle args, uint64_t offset, uint32_t drawCount) = 0;
    virtual void drawMeshIndirectCount(BufferHandle args, uint64_t offset, BufferHandle count,
                                       uint64_t countOffset, uint32_t maxDraws) = 0;

    // cpu is null when the frame's memory runs out
    virtual TransientAlloc allocTransient(uint64_t size,
                                          uint32_t alignment = kUniformAlignment) = 0;

    virtual void pushDebugGroup(const char* name) = 0;
    virtual void popDebugGroup() = 0;

protected:
    ~CommandList() = default;
};

struct NativeWindow {
    enum class Kind : uint8_t { Win32, Xlib, Wayland, MetalLayer, Canvas };
    Kind kind = Kind::Win32;
    void* display = nullptr;  // HINSTANCE, Display* or wl_display*
    void* window = nullptr;   // HWND, wl_surface* or CAMetalLayer*
    uint64_t xlibWindow = 0;
    const char* canvasSelector = nullptr;
};

struct SurfaceDesc {
    NativeWindow window;
    uint32_t width = 0;
    uint32_t height = 0;
    bool vsync = true;
};

// only valid until present()
struct SurfaceImage {
    TextureHandle texture;
    TextureViewHandle view;
    Format format = Format::Unknown;
    uint32_t width = 0;
    uint32_t height = 0;
};

using SubmitId = uint64_t;

// data is only valid during the call
using ReadFn = void (*)(Result result, const void* data, uint64_t size, void* user);

// create and destroy are safe from any thread, the rest isn't
class Device {
public:
    virtual const Caps& caps() const = 0;

    // browsers report some errors later, through the log callback
    virtual Result createBuffer(const BufferDesc& desc, BufferHandle* out) = 0;
    virtual Result createTexture(const TextureDesc& desc, TextureHandle* out) = 0;
    virtual Result createTextureView(const TextureViewDesc& desc, TextureViewHandle* out) = 0;
    virtual Result createSampler(const SamplerDesc& desc, SamplerHandle* out) = 0;
    virtual Result createBindGroupLayout(const BindGroupLayoutDesc& desc,
                                         BindGroupLayoutHandle* out) = 0;
    virtual Result createBindGroup(const BindGroupDesc& desc, BindGroupHandle* out) = 0;
    virtual Result createComputePipeline(const ComputePipelineDesc& desc, PipelineHandle* out) = 0;
    virtual Result createRenderPipeline(const RenderPipelineDesc& desc, PipelineHandle* out) = 0;
    virtual Result createTimestampHeap(uint32_t count, TimestampHeapHandle* out) = 0;

    // these need Feature::RayQuery, and front faces are counter-clockwise
    virtual Result createAccelStruct(const AccelStructDesc& desc, AccelStructHandle* out) = 0;
    virtual uint64_t accelScratchBytes(AccelStructHandle handle) const = 0;

    virtual Result pipelineStatus(PipelineHandle pipeline) = 0;

    virtual BufferHandle transientBuffer() const = 0;

    virtual void destroy(BufferHandle handle) = 0;
    virtual void destroy(TextureHandle handle) = 0;
    virtual void destroy(TextureViewHandle handle) = 0;
    virtual void destroy(SamplerHandle handle) = 0;
    virtual void destroy(BindGroupLayoutHandle handle) = 0;
    virtual void destroy(BindGroupHandle handle) = 0;
    virtual void destroy(PipelineHandle handle) = 0;
    virtual void destroy(TimestampHeapHandle handle) = 0;
    virtual void destroy(AccelStructHandle handle) = 0;

    // the same index each time, until the resource is destroyed
    // validation can't see what a shader reaches this way, so take care with barriers
    virtual BindlessIndex bindlessIndex(TextureViewHandle view, bool writable) = 0;
    virtual BindlessIndex bindlessIndex(SamplerHandle sampler) = 0;
    virtual BindlessIndex bindlessIndex(BufferHandle buffer, uint32_t structStride,
                                        bool writable) = 0;

    // NotReady only happens in a browser, skip the frame
    virtual Result beginFrame() = 0;
    virtual void endFrame() = 0;

    virtual CommandList* beginCommands(const char* name) = 0;
    virtual Result submit(Span<CommandList* const> lists, SubmitId* out = nullptr) = 0;
    virtual bool isComplete(SubmitId id) = 0;
    virtual void poll() = 0;
    virtual Result waitFor(SubmitId id) = 0;
    virtual Result waitIdle() = 0;

    virtual Result readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                              void* user) = 0;
    // one uint64_t of nanoseconds each
    virtual Result readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count,
                                  ReadFn fn, void* user) = 0;

    virtual Result createSurface(const SurfaceDesc& desc, SurfaceHandle* out) = 0;
    virtual Result resizeSurface(SurfaceHandle surface, uint32_t width, uint32_t height) = 0;
    virtual Format surfaceFormat(SurfaceHandle surface) const = 0;
    virtual void destroy(SurfaceHandle handle) = 0;
    virtual Result acquire(SurfaceHandle surface, SurfaceImage* out) = 0;
    virtual Result present(SurfaceHandle surface) = 0;

protected:
    ~Device() = default;
};

struct DeviceDesc {
    Backend backend = Backend::Vulkan;
    Feature required = Feature::None;
    const char* adapterName = "";  // empty picks the fastest GPU
    bool rhiValidation = true;
    bool nativeValidation = true;
    uint32_t transientBytesPerFrame = 16u << 20;
    LogFn log = nullptr;
    void* logUser = nullptr;
};

using DeviceFn = void (*)(Result result, Device* device, void* user);

Span<const Backend> compiledBackends();

// calls fn before returning, except in a browser
void createDevice(const DeviceDesc& desc, DeviceFn fn, void* user);

void destroyDevice(Device* device);

}
