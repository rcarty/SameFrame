#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "format.h"
#include "webgpu/webgpu_backend.h"
#include "webgpu/webgpu_internal.h"

namespace sameframe {

namespace {

struct FeatureInfo {
    WGPUFeatureName native;
    Feature feature;
};

// asked for when the GPU has them
constexpr FeatureInfo kFeatures[] = {
    {WGPUFeatureName_TimestampQuery, Feature::Timestamps},
    {WGPUFeatureName_Subgroups, Feature::WaveOps},
    {WGPUFeatureName_AtomicVec2uMinMax, Feature::Atomic64MinMax},
    {WGPUFeatureName_IndirectFirstInstance, Feature::None},
    {WGPUFeatureName_RG11B10UfloatRenderable, Feature::None},
    {WGPUFeatureName_BGRA8UnormStorage, Feature::None},
    {WGPUFeatureName_Float32Filterable, Feature::None},
    {WGPUFeatureName_Float32Blendable, Feature::None},
#ifndef __EMSCRIPTEN__
    {WGPUFeatureName_MultiDrawIndirect, Feature::DrawIndirectCount},
    {WGPUFeatureName_ImplicitDeviceSynchronization, Feature::None},
#endif
};

const char* backendLabel(WGPUBackendType type) {
    switch (type) {
        case WGPUBackendType_D3D11:
            return " (D3D11)";
        case WGPUBackendType_D3D12:
            return " (D3D12)";
        case WGPUBackendType_Metal:
            return " (Metal)";
        case WGPUBackendType_Vulkan:
            return " (Vulkan)";
        case WGPUBackendType_OpenGL:
        case WGPUBackendType_OpenGLES:
            return " (OpenGL)";
        default:
            return "";
    }
}

std::string adapterName(const WGPUAdapterInfo& info) {
    std::string name = toString(info.device);
    if (name.empty()) name = toString(info.description);
    // browsers only say what family of GPU it is
    if (name.empty()) name = toString(info.vendor) + " " + toString(info.architecture);
    return name;
}

}

struct WebgpuDevice::Startup {
    WebgpuDevice* self = nullptr;
    std::string adapterName;
    Feature required = Feature::None;
    bool nativeValidation = true;
    uint32_t transientBytesPerFrame = 0;
    DeviceFn fn = nullptr;
    void* user = nullptr;
    uint32_t attempt = 0;
    WGPUFuture next = {};
    Result result = Result::NotReady;
    bool done = false;
};

struct WebgpuDevice::PendingRead {
    WebgpuDevice* self = nullptr;
    WGPUBuffer staging = nullptr;
    uint64_t copySize = 0;
    uint64_t skip = 0;
    uint64_t size = 0;
    ReadFn fn = nullptr;
    void* user = nullptr;
    WGPUFuture future = {};
};

WebgpuDevice::WebgpuDevice()
    : buffers(16384),
      textures(16384),
      views(16384),
      samplers(1024),
      layouts(4096),
      groups(16384),
      pipelines(4096),
      timestampHeaps(256),
      surfaces(16) {}

void WebgpuDevice::log(LogLevel level, const char* format, ...) {
    if (!log_) return;
    va_list args;
    va_start(args, format);
    const std::string message = formatMessage(format, args);
    va_end(args);
    log_(level, message.c_str(), logUser_);
}

WGPUCallbackMode WebgpuDevice::callbackMode() const {
    return canBlock_ ? WGPUCallbackMode_WaitAnyOnly : WGPUCallbackMode_AllowSpontaneous;
}

bool WebgpuDevice::wait(WGPUFuture future, uint64_t timeout) {
    WGPUFutureWaitInfo info = WGPU_FUTURE_WAIT_INFO_INIT;
    info.future = future;
    if (!canBlock_) timeout = 0;
    return wgpuInstanceWaitAny(instance_, 1, &info, timeout) == WGPUWaitStatus_Success;
}

Result WebgpuDevice::createInstance() {
    constexpr WGPUInstanceFeatureName kTimedWait = WGPUInstanceFeatureName_TimedWaitAny;
    canBlock_ = wgpuHasInstanceFeature(kTimedWait) != WGPU_FALSE;
    WGPUInstanceDescriptor info = WGPU_INSTANCE_DESCRIPTOR_INIT;
    info.requiredFeatureCount = canBlock_ ? 1 : 0;
    info.requiredFeatures = &kTimedWait;
#ifndef __EMSCRIPTEN__
    // this Dawn still counts push constants as experimental
    constexpr const char* kExperimental = "allow_unsafe_apis";
    WGPUDawnTogglesDescriptor toggles = WGPU_DAWN_TOGGLES_DESCRIPTOR_INIT;
    toggles.enabledToggleCount = 1;
    toggles.enabledToggles = &kExperimental;
    info.nextInChain = &toggles.chain;
#endif
    instance_ = wgpuCreateInstance(&info);
    if (instance_) return Result::Ok;
    log(LogLevel::Error, "WebGPU isn't available");
    return Result::Unsupported;
}

void WebgpuDevice::start(const DeviceDesc& desc, DeviceFn fn, void* user) {
    log_ = desc.log;
    logUser_ = desc.logUser;
    auto* startup = new Startup();
    startup->self = this;
    startup->adapterName = desc.adapterName ? desc.adapterName : "";
    startup->required = desc.required;
    startup->nativeValidation = desc.nativeValidation;
    startup->transientBytesPerFrame = desc.transientBytesPerFrame;
    startup->fn = fn;
    startup->user = user;

    const Result result = createInstance();
    if (result != Result::Ok) {
        startup->result = result;
        completeStartup(startup);
        return;
    }
    requestAdapter(startup);
    if (!canBlock_) return;
    // each callback queues the next step
    while (!startup->done) {
        if (!wait(startup->next, UINT64_MAX)) finishStartup(startup, Result::DeviceLost);
    }
    completeStartup(startup);
}

void WebgpuDevice::requestAdapter(Startup* startup) {
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference =
        startup->attempt == 0 ? WGPUPowerPreference_HighPerformance : WGPUPowerPreference_LowPower;
    options.forceFallbackAdapter = startup->attempt == 2 ? WGPU_TRUE : WGPU_FALSE;
    WGPURequestAdapterCallbackInfo callback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    callback.mode = callbackMode();
    callback.userdata1 = startup;
    callback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter,
                           WGPUStringView /*message*/, void* user, void* /*unused*/) {
        if (status == WGPURequestAdapterStatus_CallbackCancelled) return;
        auto* state = static_cast<Startup*>(user);
        WebgpuDevice* self = state->self;
        if (status == WGPURequestAdapterStatus_Success && self->acceptAdapter(adapter, *state)) {
            self->requestDevice(state);
            return;
        }
        if (adapter) wgpuAdapterRelease(adapter);
        if (++state->attempt < 3) {
            self->requestAdapter(state);
            return;
        }
        self->log(LogLevel::Error, "no WebGPU adapter matches \"%s\"", state->adapterName.c_str());
        self->finishStartup(state, Result::Unsupported);
    };
    startup->next = wgpuInstanceRequestAdapter(instance_, &options, callback);
}

bool WebgpuDevice::acceptAdapter(WGPUAdapter adapter, const Startup& startup) {
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return false;
    // Dawn's null adapter draws nothing, and turns up when there's no driver
    const bool matches = info.backendType != WGPUBackendType_Null &&
                         adapterName(info).find(startup.adapterName) != std::string::npos;
    if (matches) {
        adapter_ = adapter;
        fillCaps(info);
    }
    wgpuAdapterInfoFreeMembers(info);
    return matches;
}

void WebgpuDevice::fillCaps(const WGPUAdapterInfo& info) {
    WGPULimits limits = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter_, &limits);
    caps_.backend = Backend::WebGPU;
    std::snprintf(caps_.adapterName, sizeof(caps_.adapterName), "%s%s", adapterName(info).c_str(),
                  backendLabel(info.backendType));
    std::snprintf(caps_.driver, sizeof(caps_.driver), "%s", toString(info.description).c_str());
    caps_.maxBufferSize = limits.maxBufferSize;
    caps_.maxStorageBindingSize = limits.maxStorageBufferBindingSize;
    caps_.maxStorageBuffersPerStage = limits.maxStorageBuffersPerShaderStage;
    caps_.maxTextureSize2D = limits.maxTextureDimension2D;
    caps_.maxWorkgroupsPerDimension = limits.maxComputeWorkgroupsPerDimension;
    caps_.features = canBlock_ ? Feature::BlockingWait : Feature::None;
    for (const FeatureInfo& item : kFeatures) {
        if (wgpuAdapterHasFeature(adapter_, item.native)) {
            caps_.features = caps_.features | item.feature;
        }
    }
    if (hasAny(caps_.features, Feature::WaveOps)) {
        caps_.minWaveSize = info.subgroupMinSize;
        caps_.maxWaveSize = info.subgroupMaxSize;
    }
}

void WebgpuDevice::requestDevice(Startup* startup) {
    const uint32_t missing =
        static_cast<uint32_t>(startup->required) & ~static_cast<uint32_t>(caps_.features);
    if (missing != 0) {
        log(LogLevel::Error, "%s lacks required features 0x%x", caps_.adapterName, missing);
        finishStartup(startup, Result::Unsupported);
        return;
    }
    std::vector<WGPUFeatureName> features;
    for (const FeatureInfo& item : kFeatures) {
        if (wgpuAdapterHasFeature(adapter_, item.native)) features.push_back(item.native);
    }
    WGPULimits limits = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter_, &limits);

    WGPUDeviceDescriptor info = WGPU_DEVICE_DESCRIPTOR_INIT;
    info.label = toWebgpu("sameframe");
    info.requiredFeatureCount = features.size();
    info.requiredFeatures = features.data();
    info.requiredLimits = &limits;
#ifndef __EMSCRIPTEN__
    constexpr const char* kSkipValidation = "skip_validation";
    // rounds times to 100 microseconds
    constexpr const char* kQuantise = "timestamp_quantization";
    WGPUDawnTogglesDescriptor toggles = WGPU_DAWN_TOGGLES_DESCRIPTOR_INIT;
    toggles.enabledToggleCount = startup->nativeValidation ? 0 : 1;
    toggles.enabledToggles = &kSkipValidation;
    toggles.disabledToggleCount = 1;
    toggles.disabledToggles = &kQuantise;
    WGPUDawnCacheDeviceDescriptor cache = WGPU_DAWN_CACHE_DEVICE_DESCRIPTOR_INIT;
    cache.loadDataFunction = loadCached;
    cache.storeDataFunction = storeCached;
    cache.functionUserdata = this;
    toggles.chain.next = &cache.chain;
    info.nextInChain = &toggles.chain;
#endif
    info.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    info.deviceLostCallbackInfo.userdata1 = this;
    info.deviceLostCallbackInfo.callback = [](WGPUDevice const* /*device*/,
                                              WGPUDeviceLostReason reason, WGPUStringView message,
                                              void* user, void* /*unused*/) {
        // the rest are normal shutdown, or reported by the request below
        if (reason != WGPUDeviceLostReason_Unknown) return;
        auto* self = static_cast<WebgpuDevice*>(user);
        self->lost_ = true;
        self->log(LogLevel::Error, "WebGPU device lost: %s", toString(message).c_str());
    };
    info.uncapturedErrorCallbackInfo.userdata1 = this;
    info.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const* /*device*/,
                                                   WGPUErrorType /*type*/, WGPUStringView message,
                                                   void* user, void* /*unused*/) {
        static_cast<WebgpuDevice*>(user)->log(LogLevel::Error, "%s", toString(message).c_str());
    };

    WGPURequestDeviceCallbackInfo callback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    callback.mode = callbackMode();
    callback.userdata1 = startup;
    callback.callback = [](WGPURequestDeviceStatus status, WGPUDevice created,
                           WGPUStringView message, void* user, void* /*unused*/) {
        if (status == WGPURequestDeviceStatus_CallbackCancelled) return;
        auto* state = static_cast<Startup*>(user);
        WebgpuDevice* self = state->self;
        if (status != WGPURequestDeviceStatus_Success) {
            self->log(LogLevel::Error, "can't create a WebGPU device: %s",
                      toString(message).c_str());
            self->finishStartup(state, Result::Unsupported);
            return;
        }
        self->device = created;
        self->queue_ = wgpuDeviceGetQueue(created);
        self->finishStartup(state, self->createTransientBuffer(state->transientBytesPerFrame));
    };
    startup->next = wgpuAdapterRequestDevice(adapter_, &info, callback);
}

// Dawn asks for the size first, and 0 means it isn't there
size_t WebgpuDevice::loadCached(const void* key, size_t keySize, void* value, size_t valueSize,
                                void* user) {
    auto* self = static_cast<WebgpuDevice*>(user);
    const std::lock_guard<std::mutex> lock(self->cacheMutex_);
    const auto found = self->cache_.find(std::string(static_cast<const char*>(key), keySize));
    if (found == self->cache_.end()) return 0;
    const std::string& data = found->second;
    if (value && valueSize >= data.size()) std::memcpy(value, data.data(), data.size());
    return data.size();
}

void WebgpuDevice::storeCached(const void* key, size_t keySize, const void* value, size_t valueSize,
                               void* user) {
    auto* self = static_cast<WebgpuDevice*>(user);
    const std::lock_guard<std::mutex> lock(self->cacheMutex_);
    self->cache_[std::string(static_cast<const char*>(key), keySize)] =
        std::string(static_cast<const char*>(value), valueSize);
}

void WebgpuDevice::finishStartup(Startup* startup, Result result) {
    startup->result = result;
    startup->done = true;
    if (!canBlock_) completeStartup(startup);
}

void WebgpuDevice::completeStartup(Startup* startup) {
    const std::unique_ptr<Startup> owned(startup);
    if (startup->result != Result::Ok) {
        startup->self->shutdown();
        delete startup->self;
        startup->self = nullptr;
    }
    startup->fn(startup->result, startup->self, startup->user);
}

Result WebgpuDevice::createTransientBuffer(uint32_t bytesPerFrame) {
    constexpr uint64_t kPage = 65536;
    transientSize_ = (bytesPerFrame + kPage - 1) / kPage * kPage;
    transientMemory_ = std::make_unique<char[]>(transientSize_);
    BufferDesc desc;
    desc.name = "transient";
    desc.size = transientSize_;
    desc.usage = BufferUsage::CopySrc | BufferUsage::CopyDst | BufferUsage::Uniform |
                 BufferUsage::Vertex | BufferUsage::Index | BufferUsage::Storage |
                 BufferUsage::Indirect;
    return createBuffer(desc, &transientBuffer_);
}

void WebgpuDevice::shutdown() {
    if (device) {
        waitIdle();
        lists_.clear();
        surfaces.forEach([this](WebgpuSurface& surface) {
            releaseImage(surface);
            wgpuSurfaceUnconfigure(surface.surface);
            wgpuSurfaceRelease(surface.surface);
        });
        size_t leaks = 0;
        buffers.forEach([&](WebgpuBuffer& item) {
            oldBuffers_.push_back(item.buffer);
            ++leaks;
        });
        if (transientBuffer_) --leaks;
        textures.forEach([&](WebgpuTexture& item) {
            oldTextures_.push_back(item.texture);
            ++leaks;
        });
        views.forEach([&](WebgpuTextureView& item) {
            wgpuTextureViewRelease(item.view);
            ++leaks;
        });
        samplers.forEach([&](WebgpuSampler& item) {
            wgpuSamplerRelease(item.sampler);
            ++leaks;
        });
        layouts.forEach([&](WebgpuBindGroupLayout& item) {
            wgpuBindGroupLayoutRelease(item.layout);
            ++leaks;
        });
        groups.forEach([&](WebgpuBindGroup& item) {
            wgpuBindGroupRelease(item.group);
            ++leaks;
        });
        pipelines.forEach([&](WebgpuPipeline& item) {
            if (item.render) wgpuRenderPipelineRelease(item.render);
            if (item.compute) wgpuComputePipelineRelease(item.compute);
            ++leaks;
        });
        timestampHeaps.forEach([&](WebgpuTimestampHeap& item) {
            wgpuQuerySetRelease(item.set);
            wgpuBufferRelease(item.resolve);
            ++leaks;
        });
        if (leaks > 0) log(LogLevel::Warning, "%zu resources were never destroyed", leaks);
        collect();
        wgpuQueueRelease(queue_);
        wgpuDeviceDestroy(device);
        wgpuDeviceRelease(device);
    }
    if (adapter_) wgpuAdapterRelease(adapter_);
    if (instance_) wgpuInstanceRelease(instance_);
}

void WebgpuDevice::collect() {
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    for (WGPUBuffer buffer : oldBuffers_) {
        wgpuBufferDestroy(buffer);
        wgpuBufferRelease(buffer);
    }
    for (WGPUTexture texture : oldTextures_) {
        wgpuTextureDestroy(texture);
        wgpuTextureRelease(texture);
    }
    oldBuffers_.clear();
    oldTextures_.clear();
}

Result WebgpuDevice::beginFrame() {
    if (inFrame_) {
        log(LogLevel::Error, "beginFrame() called twice without endFrame()");
        return Result::InvalidArgument;
    }
    const uint32_t next = (frameSlot_ + 1) % kFramesInFlight;
    const Result result = waitFor(frameSubmits_[next]);
    if (result != Result::Ok) return result;
    frameSlot_ = next;
    collect();
    usedLists_ = 0;
    transientUsed_ = 0;
    inFrame_ = true;
    poll();
    return Result::Ok;
}

void WebgpuDevice::endFrame() {
    if (!inFrame_) log(LogLevel::Error, "endFrame() called without beginFrame()");
    inFrame_ = false;
}

CommandList* WebgpuDevice::beginCommands(const char* name) {
    if (!inFrame_) {
        log(LogLevel::Error, "beginCommands() called outside a frame");
        return nullptr;
    }
    if (usedLists_ == lists_.size()) lists_.push_back(std::make_unique<WebgpuCommandList>(*this));
    WebgpuCommandList* list = lists_[usedLists_].get();
    if (list->begin(name) != Result::Ok) return nullptr;
    ++usedLists_;
    return list;
}

Result WebgpuDevice::submit(Span<CommandList* const> lists, SubmitId* out) {
    if (!inFrame_) {
        log(LogLevel::Error, "submit() called outside a frame");
        return Result::InvalidArgument;
    }
    std::vector<WGPUCommandBuffer> commands;
    Result result = lost_ ? Result::DeviceLost : Result::Ok;
    for (CommandList* item : lists) {
        auto* list = static_cast<WebgpuCommandList*>(item);
        WGPUCommandBuffer command = nullptr;
        const Result finished = list ? list->finish(&command) : Result::InvalidArgument;
        if (finished != Result::Ok) result = finished;
        if (command) commands.push_back(command);
    }
    if (result == Result::Ok) {
        WGPUBuffer transient = buffers.get(transientBuffer_)->buffer;
        for (CommandList* item : lists) {
            for (const TransientRange& range :
                 static_cast<WebgpuCommandList*>(item)->transientRanges()) {
                wgpuQueueWriteBuffer(queue_, transient, range.begin,
                                     transientMemory_.get() + range.begin,
                                     static_cast<size_t>(range.end - range.begin));
            }
        }
        wgpuQueueSubmit(queue_, commands.size(), commands.data());
        ++lastSubmit_;
        frameSubmits_[frameSlot_] = lastSubmit_;

        PendingSubmit pending;
        pending.id = lastSubmit_;
        WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_AllowProcessEvents;
        callback.userdata1 = this;
        callback.callback = [](WGPUQueueWorkDoneStatus status, WGPUStringView /*message*/,
                               void* user, void* /*unused*/) {
            if (status == WGPUQueueWorkDoneStatus_CallbackCancelled) return;
            static_cast<WebgpuDevice*>(user)->submitDone();
        };
        pending.future = wgpuQueueOnSubmittedWorkDone(queue_, callback);
        submits_.push_back(pending);
        if (out) *out = lastSubmit_;
    }
    for (WGPUCommandBuffer command : commands) wgpuCommandBufferRelease(command);
    return result;
}

void WebgpuDevice::submitDone() {
    // these finish in the order they were submitted
    if (!submits_.empty()) submits_.erase(submits_.begin());
}

bool WebgpuDevice::isComplete(SubmitId id) {
    while (!submits_.empty() && submits_.front().id <= id) {
        if (!wait(submits_.front().future, 0)) return false;
    }
    return true;
}

void WebgpuDevice::poll() { wgpuInstanceProcessEvents(instance_); }

Result WebgpuDevice::waitFor(SubmitId id) {
    if (id > lastSubmit_) return Result::InvalidArgument;
    while (!submits_.empty() && submits_.front().id <= id) {
        if (wait(submits_.front().future, UINT64_MAX)) continue;
        return canBlock_ ? Result::DeviceLost : Result::NotReady;
    }
    return lost_ ? Result::DeviceLost : Result::Ok;
}

Result WebgpuDevice::waitIdle() {
    const Result result = waitFor(lastSubmit_);
    // callbacks can queue more reads, so only wait for the ones here now
    std::vector<WGPUFuture> futures;
    futures.reserve(reads_.size());
    for (const auto& read : reads_) futures.push_back(read->future);
    bool finished = true;
    for (const WGPUFuture future : futures) {
        finished = wait(future, UINT64_MAX) && finished;
    };
    poll();
    if (result != Result::Ok || finished) return result;
    return canBlock_ ? Result::DeviceLost : Result::NotReady;
}

Result WebgpuDevice::readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                                void* user) {
    const WebgpuBuffer* source = buffers.get(buffer);
    if (!source || source->memory != Memory::Readback || size == 0 || size > source->size ||
        offset > source->size - size || !fn) {
        log(LogLevel::Error, "readBuffer() needs a readback buffer and a range inside it");
        return Result::InvalidArgument;
    }
    return startRead(wgpuDeviceCreateCommandEncoder(device, nullptr), source->buffer, offset, size,
                     fn, user);
}

Result WebgpuDevice::readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count,
                                    ReadFn fn, void* user) {
    const WebgpuTimestampHeap* source = timestampHeaps.get(heap);
    if (!source || count == 0 || count > source->count || first > source->count - count || !fn) {
        log(LogLevel::Error, "readTimestamps() needs a heap and a range inside it");
        return Result::InvalidArgument;
    }
    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    wgpuCommandEncoderResolveQuerySet(encoder, source->set, first, count, source->resolve, 0);
    return startRead(encoder, source->resolve, 0, count * sizeof(uint64_t), fn, user);
}

// a buffer can't be mapped and used by the GPU at once, so read from a copy
Result WebgpuDevice::startRead(WGPUCommandEncoder encoder, WGPUBuffer source, uint64_t offset,
                               uint64_t size, ReadFn fn, void* user) {
    auto read = std::make_unique<PendingRead>();
    read->self = this;
    read->skip = offset % 4;
    read->size = size;
    read->fn = fn;
    read->user = user;
    read->copySize = (read->skip + size + 3) / 4 * 4;
    read->staging = createNativeBuffer("readback copy", read->copySize,
                                       WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (!read->staging) {
        wgpuCommandEncoderRelease(encoder);
        return Result::OutOfMemory;
    }
    wgpuCommandEncoderCopyBufferToBuffer(encoder, source, offset - read->skip, read->staging, 0,
                                         read->copySize);
    WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(queue_, 1, &commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);

    WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.userdata1 = read.get();
    callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView /*message*/, void* pending,
                           void* /*unused*/) {
        if (status == WGPUMapAsyncStatus_CallbackCancelled) return;
        auto* finished = static_cast<PendingRead*>(pending);
        finished->self->finishRead(finished, status);
    };
    read->future = wgpuBufferMapAsync(read->staging, WGPUMapMode_Read, 0,
                                      static_cast<size_t>(read->copySize), callback);
    reads_.push_back(std::move(read));
    return Result::Ok;
}

void WebgpuDevice::finishRead(PendingRead* read, WGPUMapAsyncStatus status) {
    const auto found = std::find_if(reads_.begin(), reads_.end(),
                                    [&](const auto& item) { return item.get() == read; });
    const std::unique_ptr<PendingRead> owned = std::move(*found);
    reads_.erase(found);
    const void* data = nullptr;
    if (status == WGPUMapAsyncStatus_Success) {
        data = wgpuBufferGetConstMappedRange(read->staging, 0, static_cast<size_t>(read->copySize));
    }
    if (data) {
        read->fn(Result::Ok, static_cast<const char*>(data) + read->skip, read->size, read->user);
    } else {
        read->fn(lost_ ? Result::DeviceLost : Result::OutOfMemory, nullptr, 0, read->user);
    }
    wgpuBufferDestroy(read->staging);
    wgpuBufferRelease(read->staging);
}

TransientAlloc WebgpuDevice::allocTransient(uint64_t size, uint32_t alignment,
                                            uint64_t* previousEnd) {
    uint64_t start = 0;
    uint64_t used = transientUsed_.load(std::memory_order_relaxed);
    do {
        start = (used + alignment - 1) / alignment * alignment;
        if (start + size > transientSize_) return {};
    } while (!transientUsed_.compare_exchange_weak(used, start + size, std::memory_order_relaxed));
    *previousEnd = used;
    TransientAlloc result;
    result.offset = start;
    result.cpu = transientMemory_.get() + start;
    result.buffer = transientBuffer_;
    return result;
}

void createWebgpuDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    (new WebgpuDevice())->start(desc, fn, user);
}

void destroyWebgpuDevice(Device* device) {
    auto* webgpu = static_cast<WebgpuDevice*>(device);
    webgpu->shutdown();
    delete webgpu;
}

}
