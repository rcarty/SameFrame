#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "demo.h"
#include "gpu_driven_scene.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// a planet with a ring of a million rocks, where the GPU picks what to draw
class GpuDriven : public Demo {
public:
    // from a few frames ago
    struct Stats {
        uint32_t objects = 0;
        uint64_t triangles = 0;
    };

    explicit GpuDriven(uint32_t objectCount = 1000000, uint32_t maxAnisotropy = 8)
        : objectCount_(objectCount), maxAnisotropy_(maxAnisotropy) {}

    sameframe::Span<const char* const> shaders() const override;
    void startCamera(sameframe::OrbitController& orbit, sameframe::Camera& camera) const override;
    sameframe::Result init(sameframe::Device& device) override;
    sameframe::Result setShaders(sameframe::Device& device,
                                 sameframe::Span<const sameframe::ShaderProgram> programs,
                                 sameframe::Format format) override;
    sameframe::Result resize(sameframe::Device& device, uint32_t width, uint32_t height) override;
    void shutdown(sameframe::Device& device) override;
    void record(sameframe::CommandList& cmd, const DemoFrame& frame,
                const DemoTarget& target) override;

    std::string status() const override;
    Stats stats() const { return stats_; }

private:
    struct Level {
        uint32_t start = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t padding = 0;
    };

    struct Texture {
        sameframe::TextureHandle texture;
        sameframe::TextureViewHandle view;
    };

    struct Pipelines {
        ProgramLayout cullLayout;
        ProgramLayout pyramidLayout;
        ProgramLayout drawLayout;
        sameframe::PipelineHandle reset;
        sameframe::PipelineHandle cull;
        sameframe::PipelineHandle draws;
        sameframe::PipelineHandle firstLevel;
        sameframe::PipelineHandle nextLevel;
        sameframe::PipelineHandle objects;
        sameframe::PipelineHandle sky;
        sameframe::BindGroupHandle drawGroup;
        uint32_t cullParamsBytes = 0;
        uint32_t freezeOffset = 0;
        bool encodeSrgb = false;
    };

    // a copy of the counts, on its way to stats_
    struct Readback {
        enum class State : uint8_t { Free, Copied, Reading };
        GpuDriven* demo = nullptr;
        sameframe::BufferHandle buffer;
        State state = State::Free;
    };

    sameframe::Result uploadScene(sameframe::Device& device);
    sameframe::Result createWorkBuffers(sameframe::Device& device);
    sameframe::Result createTextures(sameframe::Device& device);
    sameframe::Result createMaterials(sameframe::Device& device);

    static sameframe::Result createCulling(sameframe::Device& device,
                                           const sameframe::ShaderProgram& program, Pipelines* out);
    static sameframe::Result createPyramid(sameframe::Device& device,
                                           const sameframe::ShaderProgram& program, Pipelines* out);
    sameframe::Result createDrawing(sameframe::Device& device,
                                    const sameframe::ShaderProgram& program,
                                    sameframe::Format format, Pipelines* out) const;
    // these hold the depth and pyramid, so they change with the size too
    sameframe::Result createSizedGroups(sameframe::Device& device, const Pipelines& pipelines,
                                        sameframe::BindGroupHandle* cull,
                                        sameframe::BindGroupHandle* pyramid) const;
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroySized(sameframe::Device& device);

    void waitForWrites(sameframe::CommandList& cmd) const;
    void cull(sameframe::CommandList& cmd, uint32_t pass, const uint32_t* offsets) const;
    void buildPyramid(sameframe::CommandList& cmd) const;
    void draw(sameframe::CommandList& cmd, uint32_t pass, const uint32_t* offsets,
              const DemoTarget& target) const;
    void readStats();
    void copyStats(sameframe::CommandList& cmd);
    static void onRead(sameframe::Result result, const void* data, uint64_t size, void* user);

    uint32_t objectCount_ = 0;
    uint32_t maxAnisotropy_ = 1;
    std::shared_ptr<const RingScene> scene_;
    sameframe::Device* device_ = nullptr;
    Stats stats_;
    bool culled_ = false;

    sameframe::BufferHandle vertices_;
    sameframe::BufferHandle indices_;
    sameframe::BufferHandle objects_;
    sameframe::BufferHandle meshes_;
    sameframe::BufferHandle materials_;
    sameframe::BufferHandle seen_;
    sameframe::BufferHandle counts_;
    sameframe::BufferHandle instances_;
    sameframe::BufferHandle draws_;
    sameframe::BufferHandle drawCounts_;
    std::vector<Readback> readbacks_;
    // one for each material, or one array without bindless
    std::vector<Texture> textures_;
    sameframe::SamplerHandle sampler_;
    Pipelines pipelines_;

    Level depthSize_;
    std::vector<Level> levels_;
    Texture depth_;
    sameframe::BufferHandle pyramid_;
    sameframe::BindGroupHandle cullGroup_;
    sameframe::BindGroupHandle pyramidGroup_;
};
