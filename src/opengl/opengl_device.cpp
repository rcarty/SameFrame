#include <algorithm>
#include <cstdarg>
#include <cstdio>

#include "format.h"
#include "opengl/opengl_backend.h"
#include "opengl/opengl_internal.h"

namespace sameframe {

namespace {

const char* text(GLenum name) {
    const GLubyte* found = glGetString(name);
    return found ? reinterpret_cast<const char*>(found) : "";
}

bool hasExtension(const char* name) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLuint i = 0; i < static_cast<GLuint>(count); ++i) {
        const GLubyte* found = glGetStringi(GL_EXTENSIONS, i);
        if (found && std::strcmp(reinterpret_cast<const char*>(found), name) == 0) return true;
    }
    return false;
}

uint32_t limit(GLenum name) {
    GLint value = 0;
    glGetIntegerv(name, &value);
    return static_cast<uint32_t>(std::max(value, 0));
}

void GLAD_API_PTR onMessage(GLenum source, GLenum type, GLuint /*id*/, GLenum severity,
                            GLsizei /*length*/, const GLchar* message, const void* user) {
    const bool wrong = type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR;
    // drivers chat about speed, storage and the GLSL we generate
    if (!wrong && (severity != GL_DEBUG_SEVERITY_HIGH || type == GL_DEBUG_TYPE_PERFORMANCE ||
                   source == GL_DEBUG_SOURCE_SHADER_COMPILER)) {
        return;
    }
    auto* device = const_cast<OpenglDevice*>(static_cast<const OpenglDevice*>(user));
    device->log(wrong ? LogLevel::Error : LogLevel::Warning, "%s", message);
}

}

OpenglDevice::OpenglDevice()
    : buffers(16384),
      textures(16384),
      views(16384),
      samplers(1024),
      layouts(4096),
      groups(16384),
      pipelines(4096),
      timestampHeaps(256),
      surfaces(16) {}

void OpenglDevice::log(LogLevel level, const char* format, ...) {
    if (!log_) return;
    va_list args;
    va_start(args, format);
    const std::string message = formatMessage(format, args);
    va_end(args);
    log_(level, message.c_str(), logUser_);
}

void OpenglDevice::runThread() {
    std::unique_lock<std::mutex> lock(jobMutex_);
    while (true) {
        jobAdded_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
        if (jobs_.empty()) return;
        Job* job = jobs_.front();
        jobs_.pop_front();
        lock.unlock();
        job->run(job->fn);
        lock.lock();
        job->done = true;
        jobDone_.notify_all();
    }
}

void OpenglDevice::runJob(void (*run)(void* fn), void* fn) const {
    Job job;
    job.run = run;
    job.fn = fn;
    std::unique_lock<std::mutex> lock(jobMutex_);
    jobs_.push_back(&job);
    jobAdded_.notify_one();
    jobDone_.wait(lock, [&] { return job.done; });
}

Result OpenglDevice::init(const DeviceDesc& desc) {
    log_ = desc.log;
    logUser_ = desc.logUser;
    thread_ = std::thread([this] { runThread(); });
    Result result = Result::Ok;
    onThread([&] { result = start(desc); });
    if (result != Result::Ok) return result;

    constexpr uint64_t kPage = 65536;
    transientPerFrame_ = (desc.transientBytesPerFrame + kPage - 1) / kPage * kPage;
    BufferDesc transient;
    transient.name = "transient";
    transient.size = transientPerFrame_ * kFramesInFlight;
    transient.usage = BufferUsage::CopySrc | BufferUsage::Uniform | BufferUsage::Vertex |
                      BufferUsage::Index | BufferUsage::Storage | BufferUsage::Indirect;
    result = createMappedBuffer(transient, GL_MAP_WRITE_BIT, &transientBuffer_);
    if (result == Result::Ok) transientMemory_ = buffers.get(transientBuffer_)->mapped;
    return result;
}

Result OpenglDevice::start(const DeviceDesc& desc) {
    std::string error;
    context_ = std::make_unique<OpenglContext>();
    if (!context_->create(desc.nativeValidation, &error)) {
        log(LogLevel::Error, "%s", error.c_str());
        return Result::Unsupported;
    }
    fillCaps();
    if (!std::strstr(caps_.adapterName, desc.adapterName ? desc.adapterName : "")) {
        log(LogLevel::Error, "OpenGL runs on %s, which doesn't match \"%s\"", caps_.adapterName,
            desc.adapterName);
        return Result::Unsupported;
    }
    const bool complete =
        GLAD_GL_VERSION_4_6 ||
        (GLAD_GL_VERSION_4_5 && GLAD_GL_ARB_indirect_parameters &&
         GLAD_GL_ARB_shader_draw_parameters && GLAD_GL_ARB_texture_filter_anisotropic);
    if (!complete) {
        log(LogLevel::Error, "%s has no OpenGL 4.6", caps_.adapterName);
        return Result::Unsupported;
    }
    const uint32_t missing =
        static_cast<uint32_t>(desc.required) & ~static_cast<uint32_t>(caps_.features);
    if (missing != 0) {
        log(LogLevel::Error, "%s lacks required features 0x%x", caps_.adapterName, missing);
        return Result::Unsupported;
    }
    validates_ = desc.nativeValidation;
    glslOptions_.isNvidia = std::strstr(text(GL_VENDOR), "NVIDIA") != nullptr;
    glslOptions_.hasShadowLod = hasExtension(kShadowLod);
    if (validates_) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(onMessage, this);
    }
    setFixedState();
    glCreateFramebuffers(1, &copyFramebuffer_);
    glCreateBuffers(1, &indexCopy_);
    glCreateSamplers(1, &noSampler_);
    glSamplerParameteri(noSampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glSamplerParameteri(noSampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return succeeded("starting OpenGL") ? Result::Ok : Result::Unsupported;
}

// makes OpenGL agree with the other APIs, and never changes
void OpenglDevice::setFixedState() {
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glProvokingVertex(GL_FIRST_VERTEX_CONVENTION);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    glEnable(GL_FRAMEBUFFER_SRGB);
    glEnable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);
}

void OpenglDevice::fillCaps() {
    caps_.backend = Backend::OpenGL;
    caps_.features = Feature::DrawIndirectCount | Feature::Timestamps | Feature::BlockingWait;
    std::snprintf(caps_.adapterName, sizeof(caps_.adapterName), "%s", text(GL_RENDERER));
    std::snprintf(caps_.driver, sizeof(caps_.driver), "%s", text(GL_VERSION));
    GLint64 storage = 0;
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &storage);
    caps_.maxStorageBindingSize = static_cast<uint64_t>(storage);
    // OpenGL doesn't say, but a buffer no shader can see isn't much use
    caps_.maxBufferSize = caps_.maxStorageBindingSize;
    caps_.maxStorageBuffersPerStage = std::min(limit(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS),
                                               limit(GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS));
    caps_.maxTextureSize2D = limit(GL_MAX_TEXTURE_SIZE);
    caps_.maxWorkgroupsPerDimension = UINT32_MAX;
    for (GLuint i = 0; i < 3; ++i) {
        GLint count = 0;
        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &count);
        caps_.maxWorkgroupsPerDimension =
            std::min(caps_.maxWorkgroupsPerDimension, static_cast<uint32_t>(count));
    }
}

bool OpenglDevice::succeeded(const char* call) {
    bool ok = true;
    for (GLenum error = glGetError(); error != GL_NO_ERROR; error = glGetError()) {
        // a debug context has already said more than this
        if (!validates_) log(LogLevel::Error, "%s failed with OpenGL error 0x%x", call, error);
        ok = false;
        if (error == GL_CONTEXT_LOST) break;
    }
    return ok;
}

void OpenglDevice::shutdown() {
    if (thread_.joinable()) {
        onThread([this] { stop(); });
        {
            const std::lock_guard<std::mutex> lock(jobMutex_);
            stopping_ = true;
        }
        jobAdded_.notify_one();
        thread_.join();
    }
}

void OpenglDevice::stop() {
    if (!transientMemory_) {
        context_ = nullptr;
        return;
    }
    glFinish();
    Garbage rest;
    size_t leaks = 0;
    buffers.forEach([&](OpenglBuffer& item) { rest.buffers.push_back(item.buffer); });
    textures.forEach([&](OpenglTexture& item) { rest.textures.push_back(item.texture); });
    views.forEach([&](OpenglTextureView& item) { rest.textures.push_back(item.texture); });
    samplers.forEach([&](OpenglSampler& item) { rest.samplers.push_back(item.sampler); });
    pipelines.forEach([&](auto& item) { rest.pipelines.push_back(item); });
    layouts.forEach([&](OpenglBindGroupLayout&) { ++leaks; });
    groups.forEach([&](auto&) { ++leaks; });
    timestampHeaps.forEach([&](OpenglTimestampHeap& item) {
        rest.queries.insert(rest.queries.end(), item.queries.begin(), item.queries.end());
        ++leaks;
    });
    leaks += rest.buffers.size() - 1 + rest.textures.size() + rest.samplers.size() +
             rest.pipelines.size();
    if (leaks > 0) log(LogLevel::Warning, "%zu resources were never destroyed", leaks);
    collect(rest);
    for (Garbage& garbage : garbage_) collect(garbage);
    for (const PendingSubmit& submit : submits_) glDeleteSync(submit.fence);
    submits_.clear();
    glDeleteFramebuffers(1, &copyFramebuffer_);
    glDeleteBuffers(1, &indexCopy_);
    glDeleteSamplers(1, &noSampler_);
    context_ = nullptr;
}

void OpenglDevice::collect(Garbage& garbage) {
    const auto count = [](const auto& items) { return static_cast<GLsizei>(items.size()); };
    glDeleteBuffers(count(garbage.buffers), garbage.buffers.data());
    framebuffers_.forget(garbage.textures);
    glDeleteTextures(count(garbage.textures), garbage.textures.data());
    glDeleteSamplers(count(garbage.samplers), garbage.samplers.data());
    glDeleteQueries(count(garbage.queries), garbage.queries.data());
    for (const auto& item : garbage.pipelines) {
        glDeleteProgram(item->program);
        glDeleteVertexArrays(1, &item->vertexArray);
    }
    garbage = {};
}

Result OpenglDevice::beginFrame() {
    if (inFrame_) {
        log(LogLevel::Error, "beginFrame() called twice without endFrame()");
        return Result::InvalidArgument;
    }
    const uint32_t next = (frameSlot_ + 1) % kFramesInFlight;
    const Result result = waitFor(frameSubmits_[next]);
    if (result != Result::Ok) return result;
    // reads can point at what's about to go
    poll();
    {
        const std::lock_guard<std::mutex> lock(garbageMutex_);
        frameSlot_ = next;
        onThread([&] { collect(garbage_[next]); });
    }
    usedLists_ = 0;
    transientUsed_ = 0;
    inFrame_ = true;
    return Result::Ok;
}

void OpenglDevice::endFrame() {
    if (!inFrame_) log(LogLevel::Error, "endFrame() called without beginFrame()");
    inFrame_ = false;
}

CommandList* OpenglDevice::beginCommands(const char* name) {
    if (!inFrame_) {
        log(LogLevel::Error, "beginCommands() called outside a frame");
        return nullptr;
    }
    if (usedLists_ == lists_.size()) lists_.push_back(std::make_unique<OpenglCommandList>(*this));
    OpenglCommandList* list = lists_[usedLists_++].get();
    list->begin(name);
    return list;
}

Result OpenglDevice::submit(Span<CommandList* const> lists, SubmitId* out) {
    if (!inFrame_) {
        log(LogLevel::Error, "submit() called outside a frame");
        return Result::InvalidArgument;
    }
    Result result = Result::Ok;
    for (CommandList* item : lists) {
        auto* list = static_cast<OpenglCommandList*>(item);
        const Result finished = list ? list->finish() : Result::InvalidArgument;
        if (finished != Result::Ok) result = finished;
    }
    if (result != Result::Ok) return result;
    PendingSubmit submit;
    submit.id = lastSubmit_ + 1;
    onThread([&] {
        OpenglState state;
        state.framebuffers = &framebuffers_;
        state.copyFramebuffer = copyFramebuffer_;
        state.noSampler = noSampler_;
        state.indexCopy = indexCopy_;
        for (CommandList* item : lists) static_cast<OpenglCommandList*>(item)->run(state);
        submit.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        glFlush();
        submits_.push_back(submit);
        if (glGetGraphicsResetStatus() != GL_NO_ERROR) result = Result::DeviceLost;
    });
    if (result != Result::Ok) {
        log(LogLevel::Error, "OpenGL device lost");
        return result;
    }
    lastSubmit_ = submit.id;
    frameSubmits_[frameSlot_] = submit.id;
    if (out) *out = submit.id;
    return Result::Ok;
}

bool OpenglDevice::wait(SubmitId id, uint64_t timeout) {
    if (lastComplete_ >= id) return true;
    onThread([&] {
        while (!submits_.empty() && submits_.front().id <= id) {
            const GLenum status =
                glClientWaitSync(submits_.front().fence, GL_SYNC_FLUSH_COMMANDS_BIT, timeout);
            if (status == GL_TIMEOUT_EXPIRED || status == GL_WAIT_FAILED) return;
            glDeleteSync(submits_.front().fence);
            lastComplete_ = submits_.front().id;
            submits_.pop_front();
        }
    });
    return lastComplete_ >= id;
}

bool OpenglDevice::isComplete(SubmitId id) { return wait(id, 0); }

Result OpenglDevice::waitFor(SubmitId id) {
    if (id > lastSubmit_) return Result::InvalidArgument;
    return wait(id, UINT64_MAX) ? Result::Ok : Result::DeviceLost;
}

Result OpenglDevice::waitIdle() {
    const Result result = waitFor(lastSubmit_);
    poll();
    return result;
}

Result OpenglDevice::readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                                void* user) {
    const OpenglBuffer* source = buffers.get(buffer);
    if (!source || !source->mapped || buffer == transientBuffer_ || size > source->size ||
        offset > source->size - size || !fn) {
        log(LogLevel::Error, "readBuffer() needs a readback buffer and a range inside it");
        return Result::InvalidArgument;
    }
    PendingRead read;
    read.after = lastSubmit_;
    read.data = source->mapped + offset;
    read.size = size;
    read.fn = fn;
    read.user = user;
    reads_.push_back(std::move(read));
    return Result::Ok;
}

Result OpenglDevice::readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count,
                                    ReadFn fn, void* user) {
    const OpenglTimestampHeap* source = timestampHeaps.get(heap);
    if (!source || count > source->queries.size() || first > source->queries.size() - count ||
        !fn) {
        log(LogLevel::Error, "readTimestamps() needs a heap and a range inside it");
        return Result::InvalidArgument;
    }
    PendingRead read;
    read.after = lastSubmit_;
    read.queries.assign(source->queries.begin() + first, source->queries.begin() + first + count);
    read.fn = fn;
    read.user = user;
    reads_.push_back(std::move(read));
    return Result::Ok;
}

void OpenglDevice::poll() {
    if (reads_.empty()) return;
    // callbacks can queue more reads, so take the finished ones out first
    const auto pending =
        std::stable_partition(reads_.begin(), reads_.end(),
                              [this](const PendingRead& read) { return !isComplete(read.after); });
    const std::vector<PendingRead> ready(std::make_move_iterator(pending),
                                         std::make_move_iterator(reads_.end()));
    reads_.erase(pending, reads_.end());
    for (const PendingRead& read : ready) {
        if (read.queries.empty()) {
            read.fn(Result::Ok, read.data, read.size, read.user);
            continue;
        }
        std::vector<GLuint64> times(read.queries.size());
        onThread([&] {
            for (size_t i = 0; i < times.size(); ++i) {
                glGetQueryObjectui64v(read.queries[i], GL_QUERY_RESULT, &times[i]);
            }
        });
        read.fn(Result::Ok, times.data(), times.size() * sizeof(uint64_t), read.user);
    }
}

TransientAlloc OpenglDevice::allocTransient(uint64_t size, uint32_t alignment) {
    uint64_t start = 0;
    uint64_t used = transientUsed_.load(std::memory_order_relaxed);
    do {
        start = (used + alignment - 1) / alignment * alignment;
        if (start + size > transientPerFrame_) return {};
    } while (!transientUsed_.compare_exchange_weak(used, start + size, std::memory_order_relaxed));
    TransientAlloc result;
    result.offset = frameSlot_ * transientPerFrame_ + start;
    result.cpu = transientMemory_ + result.offset;
    result.buffer = transientBuffer_;
    return result;
}

void createOpenglDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    auto* created = new OpenglDevice();
    const Result result = created->init(desc);
    if (result != Result::Ok) {
        created->shutdown();
        delete created;
        created = nullptr;
    }
    fn(result, created, user);
}

void destroyOpenglDevice(Device* device) {
    auto* opengl = static_cast<OpenglDevice*>(device);
    opengl->shutdown();
    delete opengl;
}

}
