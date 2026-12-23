#pragma once

#include <memory>
#include <string>

#include "case_files.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"

namespace hunt {

// how far a shader got
enum class Stage : uint8_t { Compile, Pipeline, Run, Finished };
const char* stageName(Stage stage);

struct RunResult {
    Stage stage = Stage::Compile;
    std::string message;  // why it stopped there
    Words output;
};

// one graphics API
class GpuRunner {
public:
    // null if this machine can't run it, and says why unless it's just missing
    static std::unique_ptr<GpuRunner> create(sameframe::Backend backend, const char* adapter,
                                             bool validate);
    ~GpuRunner();
    GpuRunner(const GpuRunner&) = delete;
    GpuRunner& operator=(const GpuRunner&) = delete;

    const sameframe::Caps& caps() const { return device_->caps(); }

    using StageFn = void (*)(Stage stage, void* user);
    // file is where the source came from, and onStage is called before each stage
    RunResult run(sameframe::ShaderCompiler& compiler, const std::string& file, const Words& input,
                  StageFn onStage, void* user);

private:
    struct Job;

    GpuRunner() = default;
    bool makeBuffers();
    bool upload(const Words& input);
    bool dispatch(const Job& job, Words* output);

    sameframe::Device* device_ = nullptr;
    std::string error_;  // the first since it was cleared
    sameframe::BufferHandle input_;
    sameframe::BufferHandle output_;
    sameframe::BufferHandle scratch_;
    sameframe::BufferHandle readback_;
};

}
