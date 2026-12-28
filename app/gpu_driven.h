#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "demo.h"
#include "gpu_driven_scene.h"
#include "gpu_texture.h"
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

    explicit GpuDriven(uint32_t objectCount = 1000000) : objectCount_(objectCount) {}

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

    struct Pipelines {
        ProgramLayout cullLayout;
        ProgramLayout pyramidLayout;
        ProgramLayout drawLayout;
        ProgramLayout tasksLayout;
        ProgramLayout meshLayout;
        sameframe::PipelineHandle reset;
        sameframe::PipelineHandle cull;
        sameframe::PipelineHandle draws;
        sameframe::PipelineHandle firstLevel;
        sameframe::PipelineHandle nextLevel;
        sameframe::PipelineHandle objects;
        sameframe::PipelineHandle sky;
        sameframe::PipelineHandle tasks;
        sameframe::PipelineHandle meshObjects;
        sameframe::BindGroupHandle drawGroup;
        sameframe::BindGroupHandle tasksGroup;
        sameframe::BindGroupHandle meshDrawGroup;
        uint32_t cullParamsBytes = 0;
        uint32_t occlusionOffset = 0;
        uint32_t freezeOffset = 0;
        uint32_t meshShadersOffset = 0;
        uint32_t showMeshletsOffset = 0;
        bool encodeSrgb = false;
    };

    // these hold the depth and pyramid, so they change with the size too
    struct SizedGroups {
        sameframe::BindGroupHandle cull;
        sameframe::BindGroupHandle pyramid;
        sameframe::BindGroupHandle meshlets;
    };

    // where this frame's constants are
    struct FrameOffsets {
        uint32_t cull[2] = {};
        uint32_t draw[2] = {};
        uint32_t tasks = 0;
        uint32_t culledFrame = 0;
    };

    // matches Push in gpu_driven_mesh.slang
    struct MeshPush {
        uint32_t pass = 0;
        uint32_t occlusion = 0;
        uint32_t showMeshlets = 0;
        uint32_t padding = 0;
    };

    // a copy of the counts, on its way to stats_
    struct Readback {
        enum class State : uint8_t { Free, Copied, Reading };
        GpuDriven* demo = nullptr;
        sameframe::BufferHandle buffer;
        State state = State::Free;
        bool usedMeshes = false;
    };

    sameframe::Result uploadScene(sameframe::Device& device);
    sameframe::Result uploadMeshlets(sameframe::Device& device);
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
    sameframe::Result createDrawGroup(sameframe::Device& device,
                                      const sameframe::ShaderProgram& program,
                                      const ProgramLayout& layout, size_t index,
                                      sameframe::BindGroupHandle* out) const;
    sameframe::Result createTasks(sameframe::Device& device,
                                  const sameframe::ShaderProgram& program, Pipelines* out) const;
    sameframe::Result createMeshDrawing(sameframe::Device& device,
                                        const sameframe::ShaderProgram& program,
                                        sameframe::Format format, Pipelines* out) const;
    sameframe::Result createSizedGroups(sameframe::Device& device, const Pipelines& pipelines,
                                        SizedGroups* out) const;
    static void destroy(sameframe::Device& device, const SizedGroups& groups);
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroySized(sameframe::Device& device);

    void waitForWrites(sameframe::CommandList& cmd) const;
    void cull(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const;
    void listTasks(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const;
    void buildPyramid(sameframe::CommandList& cmd) const;
    void drawIndexed(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const;
    void drawMeshlets(sameframe::CommandList& cmd, const MeshPush& push,
                      const FrameOffsets& offsets) const;
    // null draws with the vertex shader
    void draw(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets,
              const MeshPush* mesh, const DemoTarget& target) const;
    void readStats();
    void copyStats(sameframe::CommandList& cmd, bool usedMeshes);
    static void onRead(sameframe::Result result, const void* data, uint64_t size, void* user);

    uint32_t objectCount_ = 0;
    std::shared_ptr<const RingScene> scene_;
    sameframe::Device* device_ = nullptr;
    Stats stats_;
    bool culled_ = false;
    bool hasMeshes_ = false;
    // from the last frame that wasn't frozen
    std::vector<uint8_t> culledFrame_;
    uint32_t culledOcclusion_ = 0;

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
    // only with mesh shaders
    sameframe::BufferHandle meshlets_;
    sameframe::BufferHandle meshletsOf_;
    sameframe::BufferHandle meshletVertices_;
    sameframe::BufferHandle meshletTriangles_;
    sameframe::BufferHandle ranges_;
    sameframe::BufferHandle meshDraws_;
    sameframe::BufferHandle drawnTriangles_;
    std::vector<Readback> readbacks_;
    // one for each material, or one array without bindless
    std::vector<GpuTexture> textures_;
    sameframe::SamplerHandle sampler_;
    Pipelines pipelines_;

    Level depthSize_;
    std::vector<Level> levels_;
    GpuTexture depth_;
    sameframe::BufferHandle pyramid_;
    SizedGroups sizedGroups_;
};
