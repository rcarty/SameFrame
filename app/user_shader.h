#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "demo.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// draws a Slang file from anywhere, with compute shaders, a fragment shader or both
class UserShader : public Demo {
public:
    // empty for the example
    explicit UserShader(const std::string& path);

    sameframe::Span<const char* const> shaders() const override { return names_; }
    sameframe::Result setShaders(sameframe::Device& device,
                                 sameframe::Span<const sameframe::ShaderProgram> programs,
                                 sameframe::Format format) override;
    sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) override;
    std::string error() const override { return error_; }

private:
    enum class Kind : uint8_t { Frame, Params, Output, Picture, Sampler, Data, Scratch };

    // what goes in one binding, and it owns whatever it has
    struct Resource {
        Kind kind = Kind::Frame;
        uint32_t slot = 0;
        uint32_t stride = 0;
        uint32_t count = 0;  // 0 for one per pixel
        uint64_t bytes = 0;
        sameframe::BufferHandle buffer;
        sameframe::TextureHandle texture;
        sameframe::TextureViewHandle view;
        sameframe::SamplerHandle sampler;
        sameframe::BindGroupHandle clearGroup;
    };

    struct Step {
        std::string name;
        sameframe::PipelineHandle pipeline;
        uint32_t workgroup[3] = {1, 1, 1};
        uint32_t threads[3] = {0, 0, 0};  // 0 for one per pixel
    };

    struct Pipelines {
        ProgramLayout layout;
        ProgramLayout showLayout;
        ProgramLayout clearLayout;
        std::vector<std::vector<Resource>> resources;  // for each binding of each group
        uint32_t paramsBytes = 0;
        bool showsOutput = false;
        std::vector<Step> steps;
        sameframe::PipelineHandle draw;
        sameframe::PipelineHandle clear;
        std::vector<sameframe::BindGroupHandle> groups;
        sameframe::BindGroupHandle showGroup;
    };

    static std::string checkProgram(const sameframe::ShaderProgram& program,
                                    const sameframe::Caps& caps, Pipelines* out);
    static std::string checkBinding(const sameframe::BindGroupLayoutEntry& entry,
                                    const sameframe::ShaderBinding& binding, Resource* out);
    sameframe::Result create(sameframe::Device& device,
                             sameframe::Span<const sameframe::ShaderProgram> programs,
                             sameframe::Format format, Pipelines* out);
    static sameframe::Result createSteps(sameframe::Device& device,
                                         const sameframe::ShaderProgram& program,
                                         const sameframe::ShaderProgram& clear, Pipelines* out);
    // the ones that stay the same whatever the size
    std::string loadResources(sameframe::Device& device, const sameframe::ShaderProgram& program,
                              Pipelines& pipelines);
    sameframe::Result createGroups(sameframe::Device& device, Pipelines& pipelines);
    sameframe::Result createScratch(sameframe::Device& device, const Pipelines& pipelines,
                                    Resource& item) const;
    static void destroyGroups(sameframe::Device& device, Pipelines& pipelines);
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroyOutput(sameframe::Device& device);
    bool setGroups(sameframe::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target);
    bool hasScratch() const;
    void clearScratch(sameframe::CommandList& cmd);
    void clearOutput(sameframe::CommandList& cmd);
    void scratchBarrier(sameframe::CommandList& cmd, sameframe::Access before,
                        sameframe::Access after);
    void recordSteps(sameframe::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target);

    std::string path_;
    const char* names_[3] = {};
    std::string error_;
    Pipelines pipelines_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    sameframe::TextureHandle output_;
    sameframe::TextureViewHandle outputView_;
};
