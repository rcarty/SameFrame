#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "d3d12/d3d12_backend.h"
#include "d3d12/d3d12_internal.h"
#include "format.h"

// Windows reads these from the exe to find the Agility SDK
extern "C" {
// NOLINTBEGIN(readability-identifier-naming)
__declspec(dllexport) extern const UINT D3D12SDKVersion = D3D12_SDK_VERSION;
__declspec(dllexport) const char* D3D12SDKPath = ".\\D3D12\\";
// NOLINTEND(readability-identifier-naming)
}

namespace sameframe {

namespace {

constexpr D3D_FEATURE_LEVEL kFeatureLevel = D3D_FEATURE_LEVEL_12_0;
constexpr uint32_t kResourceDescriptors = 65536;
constexpr uint32_t kSamplerDescriptors = 2048;
constexpr uint32_t kBindlessResources = 32768;
constexpr uint32_t kBindlessSamplers = 1024;
constexpr uint32_t kTargetDescriptors = 4096;

void adapterName(const DXGI_ADAPTER_DESC3& desc, char* out, int size) {
    if (WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, out, size, nullptr, nullptr) == 0) {
        out[0] = 0;
    }
}

template <typename T>
bool readFeature(ID3D12Device* device, D3D12_FEATURE feature, T* out) {
    // only missing if Windows ignored our Agility SDK
    ComPtr<ID3D12Device16> newer;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&newer)))) {
        return SUCCEEDED(newer->CheckFeatureSupport1(feature, out, sizeof(T), D3D12_SDK_VERSION));
    }
    return SUCCEEDED(device->CheckFeatureSupport(feature, out, sizeof(T)));
}

bool hasRequiredFeatures(ID3D12Device* device) {
    D3D12_FEATURE_DATA_SHADER_MODEL model = {D3D_SHADER_MODEL_6_6};
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 options = {};
    return readFeature(device, D3D12_FEATURE_SHADER_MODEL, &model) &&
           model.HighestShaderModel >= D3D_SHADER_MODEL_6_6 &&
           readFeature(device, D3D12_FEATURE_D3D12_OPTIONS12, &options) &&
           options.EnhancedBarriersSupported;
}

}

D3D12Device::D3D12Device()
    : buffers(16384),
      textures(16384),
      views(16384),
      samplers(1024),
      layouts(4096),
      groups(16384),
      pipelines(4096),
      timestampHeaps(256),
      surfaces(16),
      accelStructs(16384) {}

void D3D12Device::log(LogLevel level, const char* format, ...) {
    if (!log_) return;
    va_list args;
    va_start(args, format);
    const std::string message = formatMessage(format, args);
    va_end(args);
    log_(level, message.c_str(), logUser_);
}

Result D3D12Device::check(HRESULT result, const char* what) {
    if (SUCCEEDED(result)) return Result::Ok;
    log(LogLevel::Error, "%s failed with 0x%08lx", what, static_cast<unsigned long>(result));
    const Result converted = hresultToResult(result);
    if (converted == Result::DeviceLost && device) {
        log(LogLevel::Error, "the GPU was lost, reason 0x%08lx",
            static_cast<unsigned long>(device->GetDeviceRemovedReason()));
    }
    return converted;
}

void CALLBACK D3D12Device::onDebugMessage(D3D12_MESSAGE_CATEGORY /*category*/,
                                          D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID /*id*/,
                                          const char* message, void* user) {
    if (severity > D3D12_MESSAGE_SEVERITY_WARNING) return;
    const auto* self = static_cast<const D3D12Device*>(user);
    const LogLevel level =
        severity == D3D12_MESSAGE_SEVERITY_WARNING ? LogLevel::Warning : LogLevel::Error;
    if (self->log_) self->log_(level, message, self->logUser_);
}

Result D3D12Device::init(const DeviceDesc& desc) {
    log_ = desc.log;
    logUser_ = desc.logUser;
    Result result = createFactory(desc);
    if (result == Result::Ok) result = pickAdapter(desc);
    if (result == Result::Ok) result = createQueue();
    if (result == Result::Ok) result = createSignatures();
    if (result != Result::Ok) return result;

    constexpr uint64_t kPage = 65536;
    transientPerFrame_ = (desc.transientBytesPerFrame + kPage - 1) / kPage * kPage;
    BufferDesc transient;
    transient.name = "transient";
    transient.size = transientPerFrame_ * kFramesInFlight;
    transient.usage = BufferUsage::CopySrc | BufferUsage::Uniform | BufferUsage::Vertex |
                      BufferUsage::Index | BufferUsage::Storage | BufferUsage::Indirect |
                      BufferUsage::AccelInput;
    result = allocateBuffer(transient, true, &transientBuffer_);
    if (result != Result::Ok) return result;
    transientMapped_ = static_cast<char*>(buffers.get(transientBuffer_)->mapped);
    return Result::Ok;
}

Result D3D12Device::createFactory(const DeviceDesc& desc) {
    // a private device, as Dawn would share a normal one and stop at its debug messages
    Result result =
        check(D3D12GetInterface(CLSID_D3D12DeviceFactory, IID_PPV_ARGS(&deviceFactory_)),
              "D3D12GetInterface");
    if (result != Result::Ok) return result;
    deviceFactory_->SetFlags(D3D12_DEVICE_FACTORY_FLAG_DISALLOW_STORING_NEW_DEVICE_AS_SINGLETON);
    if (desc.nativeValidation) {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(deviceFactory_->GetConfigurationInterface(CLSID_D3D12Debug,
                                                                IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
        } else {
            log(LogLevel::Warning,
                "D3D12 debug layer not found, check the D3D12 folder by the exe");
        }
    }
    result = check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)), "CreateDXGIFactory2");
    if (result != Result::Ok) return result;
    BOOL tearing = FALSE;
    hasTearing_ = SUCCEEDED(factory_->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                          &tearing, sizeof(tearing))) &&
                  tearing;
    return Result::Ok;
}

Result D3D12Device::pickAdapter(const DeviceDesc& desc) {
    const char* wanted = desc.adapterName ? desc.adapterName : "";
    ComPtr<IDXGIAdapter4> adapter;
    for (UINT i = 0; SUCCEEDED(factory_->EnumAdapterByGpuPreference(
             i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
         ++i) {
        DXGI_ADAPTER_DESC3 info = {};
        adapter->GetDesc3(&info);
        char name[sizeof(caps_.adapterName)] = {};
        adapterName(info, name, sizeof(name));
        const bool software = (info.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0;
        if (!std::strstr(name, wanted) || (software && !*wanted)) continue;
        ComPtr<ID3D12Device10> candidate;
        if (FAILED(deviceFactory_->CreateDevice(adapter.Get(), kFeatureLevel,
                                                IID_PPV_ARGS(&candidate)))) {
            continue;
        }
        if (!hasRequiredFeatures(candidate.Get())) continue;

        device = candidate;
        if (desc.nativeValidation) listenForMessages();
        fillCaps(info);
        LARGE_INTEGER version = {};
        if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) {
            const auto bits = static_cast<uint64_t>(version.QuadPart);
            std::snprintf(
                caps_.driver, sizeof(caps_.driver), "%u.%u.%u.%u",
                static_cast<unsigned>(bits >> 48), static_cast<unsigned>(bits >> 32 & 0xffff),
                static_cast<unsigned>(bits >> 16 & 0xffff), static_cast<unsigned>(bits & 0xffff));
        }
        const uint32_t missing =
            static_cast<uint32_t>(desc.required) & ~static_cast<uint32_t>(caps_.features);
        if (missing != 0) {
            log(LogLevel::Error, "%s lacks required features 0x%x", caps_.adapterName, missing);
            return Result::Unsupported;
        }
        D3D12MA::ALLOCATOR_DESC allocator = {};
        allocator.Flags =
            static_cast<D3D12MA::ALLOCATOR_FLAGS>(D3D12MA_RECOMMENDED_ALLOCATOR_FLAGS);
        allocator.pDevice = device.Get();
        allocator.pAdapter = adapter.Get();
        return check(D3D12MA::CreateAllocator(&allocator, &allocator_), "CreateAllocator");
    }
    log(LogLevel::Error,
        "no GPU matches \"%s\" and supports D3D12 with shader model 6.6 and enhanced barriers",
        wanted);
    return Result::Unsupported;
}

void D3D12Device::listenForMessages() {
    if (FAILED(device.As(&infoQueue_))) return;
    // any clear colour is allowed, it's only slower
    D3D12_MESSAGE_ID ignored[] = {D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
                                  D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE};
    D3D12_INFO_QUEUE_FILTER filter = {};
    filter.DenyList.NumIDs = ARRAYSIZE(ignored);
    filter.DenyList.pIDList = ignored;
    infoQueue_->AddStorageFilterEntries(&filter);
    check(infoQueue_->RegisterMessageCallback(onDebugMessage, D3D12_MESSAGE_CALLBACK_FLAG_NONE,
                                              this, &messageCookie_),
          "RegisterMessageCallback");
}

Result D3D12Device::createQueue() {
    D3D12_COMMAND_QUEUE_DESC desc = {};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Result result =
        check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue_)), "CreateCommandQueue");
    if (result != Result::Ok) return result;
    queue_->GetTimestampFrequency(&timestampFrequency_);
    result =
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
    if (result != Result::Ok) return result;

    ID3D12Device* base = device.Get();
    HRESULT heaps = resourceHeap.init(base, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                      kResourceDescriptors, true, kBindlessResources);
    if (SUCCEEDED(heaps)) {
        heaps = samplerHeap.init(base, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSamplerDescriptors,
                                 true, kBindlessSamplers);
    }
    if (SUCCEEDED(heaps)) {
        heaps = rtvHeap.init(base, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kTargetDescriptors, false);
    }
    if (SUCCEEDED(heaps)) {
        heaps = dsvHeap.init(base, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, kTargetDescriptors, false);
    }
    return check(heaps, "CreateDescriptorHeap");
}

Result D3D12Device::createSignatures() {
    D3D12_INDIRECT_ARGUMENT_DESC argument = {};
    D3D12_COMMAND_SIGNATURE_DESC desc = {};
    desc.NumArgumentDescs = 1;
    desc.pArgumentDescs = &argument;

    argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
    desc.ByteStride = sizeof(DispatchArgs);
    Result result =
        check(device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&dispatchSignature)),
              "CreateCommandSignature");
    if (result != Result::Ok) return result;
    argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
    desc.ByteStride = sizeof(DrawIndexedArgs);
    result =
        check(device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&drawIndexedSignature)),
              "CreateCommandSignature");
    if (result != Result::Ok || !hasAny(caps_.features, Feature::MeshShader)) return result;
    argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH;
    desc.ByteStride = sizeof(DispatchArgs);
    return check(device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&drawMeshSignature)),
                 "CreateCommandSignature");
}

void D3D12Device::fillCaps(const DXGI_ADAPTER_DESC3& adapter) {
    caps_.backend = Backend::D3D12;
    adapterName(adapter, caps_.adapterName, sizeof(caps_.adapterName));
    // the largest sizes that every D3D12 GPU has to accept
    caps_.maxBufferSize = uint64_t{D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM} << 20;
    caps_.maxStorageBindingSize = uint64_t{4} << D3D12_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP;
    caps_.maxTextureSize2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    caps_.maxWorkgroupsPerDimension = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
    caps_.features = Feature::BlockingWait | Feature::Timestamps | Feature::DrawIndirectCount;

    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves = {};
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 rays = {};
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 meshes = {};
    D3D12_FEATURE_DATA_D3D12_OPTIONS11 atomics = {};
    readFeature(device.Get(), D3D12_FEATURE_D3D12_OPTIONS, &options);
    readFeature(device.Get(), D3D12_FEATURE_D3D12_OPTIONS1, &waves);
    readFeature(device.Get(), D3D12_FEATURE_D3D12_OPTIONS5, &rays);
    readFeature(device.Get(), D3D12_FEATURE_D3D12_OPTIONS7, &meshes);
    readFeature(device.Get(), D3D12_FEATURE_D3D12_OPTIONS11, &atomics);
    const bool wholeHeap = options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3;
    caps_.maxStorageBuffersPerStage =
        wholeHeap ? kResourceDescriptors - kBindlessResources : D3D12_UAV_SLOT_COUNT;
    // shader model 6.6 is already required
    if (wholeHeap) caps_.features = caps_.features | Feature::Bindless;
    if (waves.WaveOps) {
        caps_.features = caps_.features | Feature::WaveOps;
        caps_.minWaveSize = waves.WaveLaneCountMin;
        caps_.maxWaveSize = waves.WaveLaneCountMax;
    }
    if (waves.Int64ShaderOps && atomics.AtomicInt64OnDescriptorHeapResourceSupported) {
        caps_.features = caps_.features | Feature::Atomic64MinMax;
    }
    if (rays.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1) {
        caps_.features = caps_.features | Feature::RayQuery;
    }
    if (meshes.MeshShaderTier >= D3D12_MESH_SHADER_TIER_1) {
        caps_.features = caps_.features | Feature::MeshShader;
    }
}

void D3D12Device::shutdown() {
    if (fence_) {
        waitIdle();
        surfaces.forEach([this](D3D12Surface& surface) { destroySurface(surface); });

        D3D12Garbage rest;
        size_t leaks = 0;
        buffers.forEach([&](D3D12Buffer& item) {
            rest.add(item.resource);
            rest.add(item.allocation);
            ++leaks;
        });
        if (transientBuffer_) --leaks;
        textures.forEach([&](D3D12Texture& item) {
            rest.add(item.resource);
            rest.add(item.allocation);
            ++leaks;
        });
        views.forEach([&](D3D12TextureView&) { ++leaks; });
        samplers.forEach([&](D3D12Sampler&) { ++leaks; });
        layouts.forEach([&](D3D12BindGroupLayout&) { ++leaks; });
        pipelines.forEach([&](D3D12Pipeline& item) {
            rest.add(item.state);
            rest.add(item.root);
            ++leaks;
        });
        timestampHeaps.forEach([&](D3D12TimestampHeap& item) {
            rest.add(item.queries);
            rest.add(item.results);
            rest.add(item.allocation);
            ++leaks;
        });
        accelStructs.forEach([&](D3D12AccelStruct& item) {
            rest.add(item.resource);
            rest.add(item.allocation);
            ++leaks;
        });
        if (leaks > 0) log(LogLevel::Warning, "%zu resources were never destroyed", leaks);

        for (Frame& frame : frames_) {
            collect(frame.garbage);
            frame.lists.clear();
        }
        collect(rest);
    }
    if (messageCookie_ != 0) infoQueue_->UnregisterMessageCallback(messageCookie_);
}

void D3D12Device::collect(D3D12Garbage& garbage) {
    for (IUnknown* object : garbage.objects) object->Release();
    for (const D3D12Garbage::Descriptors& item : garbage.descriptors) {
        item.heap->release(item.first, item.count);
    }
    garbage = {};
}

Result D3D12Device::beginFrame() {
    if (inFrame_) {
        log(LogLevel::Error, "beginFrame() called twice without endFrame()");
        return Result::InvalidArgument;
    }
    const uint32_t next = (frameSlot_ + 1) % kFramesInFlight;
    const Result result = waitFor(frames_[next].submitValue);
    if (result != Result::Ok) return result;
    {
        const std::lock_guard<std::mutex> lock(garbageMutex_);
        frameSlot_ = next;
        collect(frames_[next].garbage);
    }
    frames_[next].usedLists = 0;
    transientUsed_ = 0;
    inFrame_ = true;
    poll();
    return Result::Ok;
}

void D3D12Device::endFrame() {
    if (!inFrame_) log(LogLevel::Error, "endFrame() called without beginFrame()");
    inFrame_ = false;
}

CommandList* D3D12Device::beginCommands(const char* name) {
    if (!inFrame_) {
        log(LogLevel::Error, "beginCommands() called outside a frame");
        return nullptr;
    }
    Frame& frame = frames_[frameSlot_];
    if (frame.usedLists == frame.lists.size()) {
        auto list = std::make_unique<D3D12CommandList>(*this);
        if (list->init() != Result::Ok) return nullptr;
        frame.lists.push_back(std::move(list));
    }
    D3D12CommandList* list = frame.lists[frame.usedLists].get();
    if (list->begin(name) != Result::Ok) return nullptr;
    ++frame.usedLists;
    return list;
}

Result D3D12Device::signal() {
    const Result result = check(queue_->Signal(fence_.Get(), lastSubmit_ + 1), "Signal");
    if (result != Result::Ok) return result;
    ++lastSubmit_;
    frames_[frameSlot_].submitValue = lastSubmit_;
    return Result::Ok;
}

Result D3D12Device::submit(Span<CommandList* const> lists, SubmitId* out) {
    if (!inFrame_) {
        log(LogLevel::Error, "submit() called outside a frame");
        return Result::InvalidArgument;
    }
    submitScratch_.clear();
    Result result = Result::Ok;
    for (CommandList* item : lists) {
        auto* list = static_cast<D3D12CommandList*>(item);
        const Result finished = list ? list->finish() : Result::InvalidArgument;
        if (finished != Result::Ok) result = finished;
        if (list) submitScratch_.push_back(list->native());
    }
    if (result != Result::Ok) return result;
    if (!submitScratch_.empty()) {
        queue_->ExecuteCommandLists(static_cast<UINT>(submitScratch_.size()),
                                    submitScratch_.data());
    }
    result = signal();
    if (result != Result::Ok) return result;
    surfaces.forEach([](D3D12Surface& surface) { surface.drawn = surface.acquired; });
    if (out) *out = lastSubmit_;
    return Result::Ok;
}

bool D3D12Device::isComplete(SubmitId id) { return fence_->GetCompletedValue() >= id; }

Result D3D12Device::waitFor(SubmitId id) {
    if (id > lastSubmit_) return Result::InvalidArgument;
    if (!isComplete(id)) {
        const Result result =
            check(fence_->SetEventOnCompletion(id, nullptr), "SetEventOnCompletion");
        if (result != Result::Ok) return result;
    }
    // a lost device completes every fence with this value
    if (fence_->GetCompletedValue() != UINT64_MAX) return Result::Ok;
    return check(device->GetDeviceRemovedReason(), "waiting for the GPU");
}

Result D3D12Device::waitIdle() {
    Result result = signal();
    if (result == Result::Ok) result = waitFor(lastSubmit_);
    poll();
    return result;
}

Result D3D12Device::readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                               void* user) {
    const D3D12Buffer* source = buffers.get(buffer);
    if (!source || source->memory != Memory::Readback || offset + size > source->size || !fn) {
        log(LogLevel::Error, "readBuffer() needs a readback buffer and a range inside it");
        return Result::InvalidArgument;
    }
    PendingRead read;
    read.submitValue = lastSubmit_;
    read.buffer = buffer;
    read.offset = offset;
    read.size = size;
    read.fn = fn;
    read.user = user;
    reads_.push_back(read);
    return Result::Ok;
}

Result D3D12Device::readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count,
                                   ReadFn fn, void* user) {
    const D3D12TimestampHeap* source = timestampHeaps.get(heap);
    if (!source || first + count > source->count || !fn) {
        log(LogLevel::Error, "readTimestamps() needs a heap and a range inside it");
        return Result::InvalidArgument;
    }
    PendingRead read;
    read.submitValue = lastSubmit_;
    read.heap = heap;
    read.offset = first;
    read.size = count;
    read.fn = fn;
    read.user = user;
    reads_.push_back(read);
    return Result::Ok;
}

void D3D12Device::finishRead(const PendingRead& read, Result result) {
    if (read.heap) {
        const D3D12TimestampHeap* heap = timestampHeaps.get(read.heap);
        if (!heap) result = Result::InvalidArgument;
        if (result != Result::Ok) {
            read.fn(result, nullptr, 0, read.user);
            return;
        }
        std::vector<uint64_t> times(heap->mapped + read.offset,
                                    heap->mapped + read.offset + read.size);
        const double nanoseconds = 1e9 / static_cast<double>(timestampFrequency_);
        for (uint64_t& time : times) {
            time = static_cast<uint64_t>(static_cast<double>(time) * nanoseconds);
        }
        read.fn(Result::Ok, times.data(), read.size * sizeof(uint64_t), read.user);
        return;
    }
    const D3D12Buffer* buffer = buffers.get(read.buffer);
    if (!buffer) result = Result::InvalidArgument;
    if (result != Result::Ok) {
        read.fn(result, nullptr, 0, read.user);
        return;
    }
    read.fn(Result::Ok, static_cast<const char*>(buffer->mapped) + read.offset, read.size,
            read.user);
}

void D3D12Device::poll() {
    if (reads_.empty()) return;
    // callbacks can queue more reads, so take the finished ones out first
    std::vector<PendingRead> ready;
    const auto pending = std::stable_partition(
        reads_.begin(), reads_.end(),
        [this](const PendingRead& read) { return !isComplete(read.submitValue); });
    ready.assign(pending, reads_.end());
    reads_.erase(pending, reads_.end());
    for (const PendingRead& read : ready) finishRead(read, Result::Ok);
}

TransientAlloc D3D12Device::allocTransient(uint64_t size, uint32_t alignment) {
    uint64_t start = 0;
    uint64_t used = transientUsed_.load(std::memory_order_relaxed);
    do {
        start = (used + alignment - 1) / alignment * alignment;
        if (start + size > transientPerFrame_) return {};
    } while (!transientUsed_.compare_exchange_weak(used, start + size, std::memory_order_relaxed));
    TransientAlloc result;
    result.offset = frameSlot_ * transientPerFrame_ + start;
    result.cpu = transientMapped_ + result.offset;
    result.buffer = transientBuffer_;
    return result;
}

void createD3D12Device(const DeviceDesc& desc, DeviceFn fn, void* user) {
    auto* created = new D3D12Device();
    const Result result = created->init(desc);
    if (result != Result::Ok) {
        created->shutdown();
        delete created;
        created = nullptr;
    }
    fn(result, created, user);
}

void destroyD3D12Device(Device* device) {
    auto* d3d12 = static_cast<D3D12Device*>(device);
    d3d12->shutdown();
    delete d3d12;
}

}
