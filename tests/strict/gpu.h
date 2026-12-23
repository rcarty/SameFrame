#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"

using Words = std::vector<uint32_t>;

float asFloat(uint32_t bits);
uint32_t asUint(float value);
Words asWords(const std::vector<float>& values);

struct TestTexture {
    sameframe::Format format = sameframe::Format::RGBA8Unorm;
    uint32_t size = 0;  // width and height
    uint32_t mipCount = 1;
    uint32_t texelBytes = 4;
    std::vector<uint8_t> texels;  // one mip after another
};

// a barrier goes between each step and the next
struct Step {
    const char* entry = "";
    uint32_t groups = 1;
    bool indirect = false;  // group counts come from the first three counters
};

struct Compute {
    const char* file = "";
    std::vector<Step> steps;
    Words input = Words(1);
    Words uniform = Words(4);
    Words counters = Words(64);
    size_t outputWords = 0;
    TestTexture texture;
    sameframe::SamplerDesc sampler;
};

struct Draw {
    const char* vertex = "";
    const char* fragment = "";
    Words input = Words(1);
    sameframe::Format format = sameframe::Format::RGBA8Unorm;
    uint32_t texelBytes = 4;
    uint32_t size = 0;  // width and height
    sameframe::BlendMode blend = sameframe::BlendMode::Opaque;
    bool depth = false;
    float clear[4] = {};
    std::vector<sameframe::DrawArgs> draws;
};

// runs one small job at a time and waits for the answer
class Gpu {
public:
    // broken swaps in shaders that each have one mistake
    Gpu(sameframe::Device& device, const std::string& shaders, bool broken);
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    // all zero if anything went wrong, and problem() says what
    Words run(const Compute& job);
    Words run(const char* file, const char* entry, const Words& input, size_t outputWords,
              uint32_t groups = 1);
    Words draw(const Draw& job);  // rows are tightly packed

    const Words& counters() const { return counters_; }
    const std::string& problem() const { return problem_; }
    void clearProblem() { problem_.clear(); }
    const sameframe::Caps& caps() const { return device_.caps(); }

private:
    struct Job;

    const sameframe::ShaderProgram* program(const char* file);
    bool ok(sameframe::Result result, const char* what);
    bool makeBuffer(const char* name, uint64_t bytes, sameframe::BufferUsage usage,
                    sameframe::Memory memory, sameframe::BufferHandle* out);
    bool makeTexture(const TestTexture& texture, Job* job);
    bool makeGroup(const sameframe::ShaderProgram& program, Job* job);
    bool makeTargets(const Draw& draw, Job* job);
    void recordSteps(sameframe::CommandList& cmd, const Compute& compute, const Job& job);
    void recordDraw(sameframe::CommandList& cmd, const Draw& draw, const Job& job);
    Words finish(sameframe::CommandList* cmd, sameframe::BufferHandle readback, uint64_t bytes);
    void destroy(Job& job);

    sameframe::Device& device_;
    sameframe::ShaderCompiler compiler_;
    std::map<std::string, sameframe::ShaderProgram> programs_;
    Words counters_;
    std::string problem_;
};
