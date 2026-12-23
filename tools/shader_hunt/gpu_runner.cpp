#include "gpu_runner.h"

#include <cstdio>
#include <cstring>
#include <vector>

#include "backend.h"
#include "gpu_upload.h"
#include "program_layout.h"

namespace sf = sameframe;

namespace hunt {

namespace {

constexpr uint64_t kInputBytes = uint64_t{kThreads} * kInputs * sizeof(uint32_t);
constexpr uint64_t kOutputBytes = uint64_t{kThreads} * kOutputs * sizeof(uint32_t);
// padding can make a struct up to four times bigger
constexpr uint64_t kScratchBytes = uint64_t{kThreads} * kMaxWords * 4 * sizeof(uint32_t);
constexpr const char* kEntry = "hunt";

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    auto* first = static_cast<std::string*>(user);
    if (level == sf::LogLevel::Error && first->empty()) *first = message;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

void onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    if (result != sf::Result::Ok) return;
    auto* out = static_cast<Words*>(user);
    out->resize(size / sizeof(uint32_t));
    std::memcpy(out->data(), data, size);
}

}

struct GpuRunner::Job {
    ProgramLayout layout;
    sf::PipelineHandle pipeline;
    sf::BindGroupHandle group;
};

const char* stageName(Stage stage) {
    const char* const names[] = {"compile", "pipeline", "run", "finished"};
    return names[static_cast<size_t>(stage)];
}

std::unique_ptr<GpuRunner> GpuRunner::create(sf::Backend backend, const char* adapter,
                                             bool validate) {
    std::unique_ptr<GpuRunner> runner(new GpuRunner());
    Created created;
    sf::DeviceDesc desc;
    desc.backend = backend;
    desc.adapterName = adapter;
    desc.nativeValidation = validate;
    desc.log = onLog;
    desc.logUser = &runner->error_;
    sf::createDevice(desc, onDevice, &created);
    runner->device_ = created.device;
    if (created.device && runner->makeBuffers()) return runner;
    if (created.result != sf::Result::Unsupported) {
        std::fprintf(stderr, "%s: %s\n", backendName(backend), runner->error_.c_str());
    }
    return nullptr;
}

GpuRunner::~GpuRunner() {
    if (!device_) return;
    for (const sf::BufferHandle buffer : {input_, output_, scratch_, readback_}) {
        device_->destroy(buffer);
    }
    sf::destroyDevice(device_);
}

bool GpuRunner::makeBuffers() {
    using Usage = sf::BufferUsage;
    const auto make = [this](const char* name, uint64_t bytes, Usage usage, sf::Memory memory,
                             sf::BufferHandle* out) {
        sf::BufferDesc desc;
        desc.name = name;
        desc.size = bytes;
        desc.usage = usage;
        desc.memory = memory;
        return device_->createBuffer(desc, out) == sf::Result::Ok;
    };
    const Usage storage = Usage::Storage | Usage::CopySrc | Usage::CopyDst;
    return make("input", kInputBytes, storage, sf::Memory::Device, &input_) &&
           make("output", kOutputBytes, storage, sf::Memory::Device, &output_) &&
           make("scratch", kScratchBytes, storage, sf::Memory::Device, &scratch_) &&
           make("readback", kOutputBytes, Usage::CopyDst, sf::Memory::Readback, &readback_);
}

bool GpuRunner::upload(const Words& input) {
    const Words zeros(kScratchBytes / sizeof(uint32_t));
    GpuUpload upload(*device_);
    using Access = sf::Access;
    return upload.buffer(input_, input.data(), kInputBytes, Access::ComputeRead) ==
               sf::Result::Ok &&
           upload.buffer(output_, zeros.data(), kOutputBytes, Access::ComputeWrite) ==
               sf::Result::Ok &&
           upload.buffer(scratch_, zeros.data(), kScratchBytes, Access::ComputeWrite) ==
               sf::Result::Ok &&
           upload.finish() == sf::Result::Ok;
}

bool GpuRunner::dispatch(const Job& job, Words* output) {
    if (device_->beginFrame() != sf::Result::Ok) return false;
    sf::CommandList* cmd = device_->beginCommands(kEntry);
    cmd->beginComputePass({});
    cmd->setPipeline(job.pipeline);
    cmd->setBindGroup(0, job.group);
    cmd->dispatch(kGroups, 1, 1);
    cmd->endComputePass();
    sf::BufferBarrier barrier[1];
    barrier[0].buffer = output_;
    barrier[0].before = sf::Access::ComputeWrite;
    barrier[0].after = sf::Access::CopyRead;
    cmd->barrier(barrier, {});
    cmd->copyBuffer(readback_, 0, output_, 0, kOutputBytes);
    sf::CommandList* const lists[] = {cmd};
    bool ok = device_->submit(lists) == sf::Result::Ok &&
              device_->readBuffer(readback_, 0, kOutputBytes, onRead, output) == sf::Result::Ok;
    device_->endFrame();
    ok = device_->waitIdle() == sf::Result::Ok && ok;
    return ok && output->size() * sizeof(uint32_t) == kOutputBytes;
}

RunResult GpuRunner::run(sf::ShaderCompiler& compiler, const std::string& file, const Words& input,
                         StageFn onStage, void* user) {
    RunResult result;
    const auto start = [&](Stage stage) {
        result.stage = stage;
        onStage(stage, user);
    };
    error_.clear();
    start(Stage::Compile);
    sf::ShaderProgram program;
    std::string messages;
    if (!compiler.compile(caps().backend, file.c_str(), &program, &messages)) {
        result.message = messages.empty() ? "Slang gave no reason" : messages;
        return result;
    }

    start(Stage::Pipeline);
    Job job;
    std::vector<sf::BindGroupEntry> entries;
    bool ok = job.layout.init(*device_, program) == sf::Result::Ok;
    for (size_t i = 0; ok && i < program.groups[0].entries.size(); ++i) {
        const sf::BindGroupLayoutEntry& wanted = program.groups[0].entries[i];
        const sf::BufferHandle buffers[] = {input_, output_, scratch_};
        sf::BindGroupEntry& entry = entries.emplace_back();
        entry.buffer = buffers[i];
        if (buffers[i] == scratch_ && wanted.structStride != 0) {
            entry.size = uint64_t{wanted.structStride} * kThreads;
        }
    }
    ok = ok && createKernel(*device_, program, job.layout, kEntry, &job.pipeline) == sf::Result::Ok;
    ok = ok && createGroup(*device_, program, job.layout, {entries.data(), entries.size()},
                           &job.group) == sf::Result::Ok;
    if (ok && error_.empty()) {
        start(Stage::Run);
        if (upload(input) && dispatch(job, &result.output) && error_.empty()) {
            result.stage = Stage::Finished;
        }
    }
    if (result.stage != Stage::Finished) {
        result.message = error_.empty() ? "no error message" : error_;
    }
    device_->destroy(job.group);
    device_->destroy(job.pipeline);
    job.layout.shutdown(*device_);
    return result;
}

}
