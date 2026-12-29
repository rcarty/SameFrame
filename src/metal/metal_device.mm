#include <algorithm>
#include <cstdio>
#include <cstring>

#include "format.h"
#include "metal/metal_backend.h"
#include "metal/metal_internal.h"

namespace sameframe {

MetalDevice::MetalDevice()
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

void MetalDevice::log(LogLevel level, const char* format, ...) {
    if (!log_) return;
    va_list args;
    va_start(args, format);
    const std::string message = formatMessage(format, args);
    va_end(args);
    log_(level, message.c_str(), logUser_);
}

Result MetalDevice::init(const DeviceDesc& desc) {
    log_ = desc.log;
    logUser_ = desc.logUser;
    const Result picked = pickAdapter(desc);
    if (picked != Result::Ok) return picked;
    fillCaps();
    if ((static_cast<uint32_t>(desc.required) & ~static_cast<uint32_t>(caps_.features)) != 0) {
        log(LogLevel::Error, "%s doesn't have every feature that was asked for", caps_.adapterName);
        return Result::Unsupported;
    }

    NSError* error = nil;
    queue_ = [device newMTL4CommandQueue];
    compiler_ = [device newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&error];
    timeline_ = [device newSharedEvent];
    MTLResidencySetDescriptor* residency = [MTLResidencySetDescriptor new];
    residency.label = @"everything";
    if (!error) residency_ = [device newResidencySetWithDescriptor:residency error:&error];
    if (!queue_ || !compiler_ || !timeline_ || !residency_) {
        log(LogLevel::Error, "can't start Metal: %s", errorText(error));
        return Result::Unsupported;
    }
    [queue_ addResidencySet:residency_];

    constexpr uint64_t kPage = 65536;
    transientPerFrame_ = (desc.transientBytesPerFrame + kPage - 1) / kPage * kPage;
    BufferDesc transient;
    transient.name = "transient";
    transient.size = transientPerFrame_ * kFramesInFlight;
    transient.usage = BufferUsage::CopySrc;
    const Result result = allocateBuffer(transient, true, &transientBuffer_);
    if (result != Result::Ok) return result;
    transientMapped_ = static_cast<char*>(buffers.get(transientBuffer_)->buffer.contents);
    return Result::Ok;
}

Result MetalDevice::pickAdapter(const DeviceDesc& desc) {
    const char* wanted = desc.adapterName ? desc.adapterName : "";
    for (id<MTLDevice> item in MTLCopyAllDevices()) {
        if (!std::strstr(item.name.UTF8String, wanted)) continue;
        if ([item supportsFamily:MTLGPUFamilyMetal4]) device = item;
    }
    if (device) return Result::Ok;
    log(LogLevel::Error, "no GPU matches \"%s\" and supports Metal 4", wanted);
    return Result::Unsupported;
}

void MetalDevice::fillCaps() {
    caps_.backend = Backend::Metal;
    std::snprintf(caps_.adapterName, sizeof(caps_.adapterName), "%s", device.name.UTF8String);
    std::snprintf(caps_.driver, sizeof(caps_.driver), "macOS %s",
                  NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String);
    caps_.maxBufferSize = device.maxBufferLength;
    caps_.maxStorageBindingSize = device.maxBufferLength;
    // from Apple's feature set tables, as there's nothing to ask
    constexpr uint32_t kSimdWidth = 32;
    caps_.maxStorageBuffersPerStage = 500000;
    caps_.maxTextureSize2D = [device supportsFamily:MTLGPUFamilyApple10] ? 32768 : 16384;
    caps_.maxWorkgroupsPerDimension = 65535;
    caps_.minWaveSize = kSimdWidth;
    caps_.maxWaveSize = kSimdWidth;
    caps_.features =
        Feature::BlockingWait | Feature::Bindless | Feature::WaveOps | Feature::Timestamps;
    if (device.supportsRaytracing) caps_.features = caps_.features | Feature::RayQuery;
    if ([device supportsFamily:MTLGPUFamilyApple7]) {
        caps_.features = caps_.features | Feature::MeshShader;
    }
    if ([device supportsFamily:MTLGPUFamilyApple9]) {
        caps_.features = caps_.features | Feature::Atomic64MinMax;
    }
}

void MetalDevice::shutdown() {
    if (!queue_) return;
    waitIdle();
    size_t leaks = 0;
    const auto count = [&leaks](auto& pool) { pool.forEach([&leaks](auto&) { ++leaks; }); };
    surfaces.forEach([this](MetalSurface& surface) {
        releaseDrawable(surface);
        [queue_ removeResidencySet:surface.layer.residencySet];
    });
    count(buffers);
    count(textures);
    count(views);
    count(samplers);
    count(layouts);
    count(pipelines);
    count(timestampHeaps);
    count(accelStructs);
    if (transientBuffer_) --leaks;
    if (leaks > 0) log(LogLevel::Warning, "%zu resources were never destroyed", leaks);
    [queue_ removeResidencySet:residency_];
}

void MetalDevice::makeResident(id<MTLAllocation> allocation) {
    const std::lock_guard<std::mutex> lock(residencyMutex_);
    [residency_ addAllocation:allocation];
    residencyChanged_ = true;
}

void MetalDevice::commitResidency() {
    const std::lock_guard<std::mutex> lock(residencyMutex_);
    if (residencyChanged_) [residency_ commit];
    residencyChanged_ = false;
}

void MetalDevice::collect(MetalGarbage& garbage) {
    if (!garbage.allocations.empty()) {
        const std::lock_guard<std::mutex> lock(residencyMutex_);
        [residency_ removeAllocations:garbage.allocations.data() count:garbage.allocations.size()];
        residencyChanged_ = true;
    }
    garbage = {};
}

Result MetalDevice::checkErrors() {
    if (!errors_->any) return Result::Ok;
    std::vector<std::string> messages;
    {
        const std::lock_guard<std::mutex> lock(errors_->mutex);
        messages.swap(errors_->messages);
    }
    for (const std::string& message : messages) {
        log(LogLevel::Error, "the GPU stopped early: %s", message.c_str());
    }
    return Result::DeviceLost;
}

Result MetalDevice::beginFrame() {
    if (inFrame_) {
        log(LogLevel::Error, "beginFrame() called twice without endFrame()");
        return Result::InvalidArgument;
    }
    const uint32_t next = (frameSlot_ + 1) % kFramesInFlight;
    const Result result = waitFor(frames_[next].submitValue);
    if (result != Result::Ok) return result;
    @autoreleasepool {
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

void MetalDevice::endFrame() {
    if (!inFrame_) log(LogLevel::Error, "endFrame() called without beginFrame()");
    inFrame_ = false;
}

CommandList* MetalDevice::beginCommands(const char* name) {
    if (!inFrame_) {
        log(LogLevel::Error, "beginCommands() called outside a frame");
        return nullptr;
    }
    Frame& frame = frames_[frameSlot_];
    if (frame.usedLists == frame.lists.size()) {
        auto list = std::make_unique<MetalCommandList>(*this);
        if (list->init() != Result::Ok) return nullptr;
        frame.lists.push_back(std::move(list));
    }
    MetalCommandList* list = frame.lists[frame.usedLists].get();
    if (list->begin(name) != Result::Ok) return nullptr;
    ++frame.usedLists;
    return list;
}

Result MetalDevice::submit(Span<CommandList* const> lists, SubmitId* out) {
    if (!inFrame_) {
        log(LogLevel::Error, "submit() called outside a frame");
        return Result::InvalidArgument;
    }
    @autoreleasepool {
        std::vector<id<MTL4CommandBuffer>> commands;
        Result result = checkErrors();
        for (CommandList* item : lists) {
            auto* list = static_cast<MetalCommandList*>(item);
            const Result finished = list ? list->finish() : Result::InvalidArgument;
            if (finished != Result::Ok) result = finished;
            if (list) commands.push_back(list->commandBuffer());
        }
        if (result != Result::Ok) return result;

        surfaces.forEach([this](MetalSurface& surface) {
            if (surface.needsWait) [queue_ waitForDrawable:surface.drawable];
            surface.needsWait = false;
        });
        commitResidency();
        if (!commands.empty()) {
            // a copy, as this can run after the device has gone
            const std::shared_ptr<GpuErrors> errors = errors_;
            MTL4CommitOptions* options = [MTL4CommitOptions new];
            [options addFeedbackHandler:^(id<MTL4CommitFeedback> feedback) {
                if (!feedback.error) return;
                const std::lock_guard<std::mutex> lock(errors->mutex);
                errors->messages.emplace_back(errorText(feedback.error));
                errors->any = true;
            }];
            [queue_ commit:commands.data() count:commands.size() options:options];
        }
        ++lastSubmit_;
        [queue_ signalEvent:timeline_ value:lastSubmit_];
    }
    frames_[frameSlot_].submitValue = lastSubmit_;
    if (out) *out = lastSubmit_;
    return Result::Ok;
}

bool MetalDevice::isComplete(SubmitId id) { return timeline_.signaledValue >= id; }

Result MetalDevice::waitFor(SubmitId id) {
    if (id > lastSubmit_) return Result::InvalidArgument;
    constexpr uint64_t kCheckEvery = 1000;  // milliseconds
    while (!isComplete(id) && !errors_->any) {
        [timeline_ waitUntilSignaledValue:id timeoutMS:kCheckEvery];
    }
    return checkErrors();
}

Result MetalDevice::waitIdle() {
    const Result result = waitFor(lastSubmit_);
    poll();
    return result;
}

Result MetalDevice::readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                               void* user) {
    const MetalBuffer* source = buffers.get(buffer);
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

Result MetalDevice::readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count,
                                   ReadFn fn, void* user) {
    const MetalTimestampHeap* source = timestampHeaps.get(heap);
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

void MetalDevice::finishRead(const PendingRead& read) {
    if (read.heap) {
        const MetalTimestampHeap* heap = timestampHeaps.get(read.heap);
        NSData* data =
            heap ? [heap->heap resolveCounterRange:NSMakeRange(read.offset, read.size)] : nil;
        if (data.length < read.size * sizeof(MTL4TimestampHeapEntry)) {
            read.fn(Result::InvalidArgument, nullptr, 0, read.user);
            return;
        }
        const auto* entries = static_cast<const MTL4TimestampHeapEntry*>(data.bytes);
        const double period = 1e9 / static_cast<double>([device queryTimestampFrequency]);
        std::vector<uint64_t> times(read.size);
        for (size_t i = 0; i < times.size(); ++i) {
            times[i] = static_cast<uint64_t>(static_cast<double>(entries[i].timestamp) * period);
        }
        read.fn(Result::Ok, times.data(), times.size() * sizeof(uint64_t), read.user);
        return;
    }
    const MetalBuffer* buffer = buffers.get(read.buffer);
    if (!buffer) {
        read.fn(Result::InvalidArgument, nullptr, 0, read.user);
        return;
    }
    read.fn(Result::Ok, static_cast<const char*>(buffer->buffer.contents) + read.offset, read.size,
            read.user);
}

void MetalDevice::poll() {
    if (reads_.empty()) return;
    // callbacks can queue more reads, so take the finished ones out first
    std::vector<PendingRead> ready;
    const auto pending = std::stable_partition(
        reads_.begin(), reads_.end(),
        [this](const PendingRead& read) { return !isComplete(read.submitValue); });
    ready.assign(pending, reads_.end());
    reads_.erase(pending, reads_.end());
    @autoreleasepool {
        for (const PendingRead& read : ready) finishRead(read);
    }
}

TransientAlloc MetalDevice::allocTransient(uint64_t size, uint32_t alignment) {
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

void createMetalDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    auto* created = new MetalDevice();
    Result result = Result::Ok;
    @autoreleasepool {
        result = created->init(desc);
    }
    if (result != Result::Ok) {
        created->shutdown();
        delete created;
        created = nullptr;
    }
    fn(result, created, user);
}

void destroyMetalDevice(Device* device) {
    @autoreleasepool {
        auto* metal = static_cast<MetalDevice*>(device);
        metal->shutdown();
        delete metal;
    }
}

}
