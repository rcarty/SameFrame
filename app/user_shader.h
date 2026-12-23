#pragma once

#include <string>
#include <vector>

#include "demo.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// draws a Slang file from anywhere, with a fragment or compute shader that covers the picture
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
    enum class Slot : uint8_t { Frame, Params, Output };

    struct Pipelines {
        ProgramLayout layout;
        ProgramLayout showLayout;
        std::vector<std::vector<Slot>> slots;  // for each binding of each group
        std::vector<sameframe::ShaderGroup> layouts;
        uint32_t paramsBytes = 0;
        uint32_t workgroup[2] = {1, 1};
        sameframe::PipelineHandle compute;
        sameframe::PipelineHandle draw;
        std::vector<sameframe::BindGroupHandle> groups;
        sameframe::BindGroupHandle showGroup;
    };

    std::string checkProgram(const sameframe::ShaderProgram& program, Pipelines* out) const;
    sameframe::Result create(sameframe::Device& device, const sameframe::ShaderProgram& program,
                             const sameframe::ShaderProgram& show, sameframe::Format format,
                             Pipelines* out);
    sameframe::Result createGroups(sameframe::Device& device, Pipelines& pipelines);
    static void destroyGroups(sameframe::Device& device, Pipelines& pipelines);
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroyOutput(sameframe::Device& device);
    bool setGroups(sameframe::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target);

    std::string path_;
    const char* names_[2] = {};
    std::string error_;
    Pipelines pipelines_;
    sameframe::TextureHandle output_;
    sameframe::TextureViewHandle outputView_;
};
