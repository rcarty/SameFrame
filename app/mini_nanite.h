#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "demo.h"
#include "gpu_texture.h"
#include "mini_nanite_scene.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// billions of triangles, where the GPU picks a level of detail for each small piece of each object
// after Brian Karis's talk on Nanite, https://advances.realtimerendering.com/s2021/
class MiniNanite : public Demo {
public:
    // from a few frames ago
    struct Stats {
        uint32_t instances = 0;
        uint32_t clusters = 0;
        uint32_t hardwareTriangles = 0;
        uint32_t computeTriangles = 0;
        bool ranOut = false;  // of room for everything it wanted to draw
    };

    explicit MiniNanite(uint32_t instanceCount = 10000, uint32_t detail = 224)
        : instanceCount_(instanceCount), detail_(detail) {}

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

    // these match mini_nanite_common.slang
    struct View {
        sameframe::Mat4 clipFromWorld;
        sameframe::Vec4 rows[3];
        sameframe::Vec4 eye;
        float sides[4] = {};
        float projection[4] = {};
    };
    static constexpr uint32_t kPixelLevels = 16;
    struct FrameConstants {
        View now;
        View before;
        sameframe::Vec4 right;
        sameframe::Vec4 up;
        sameframe::Vec4 forward;
        uint32_t screen[4] = {};
        Level levels[kPixelLevels];
        uint32_t options[4] = {};
    };

    struct Pipelines {
        ProgramLayout cullLayout;
        ProgramLayout argsLayout;
        ProgramLayout pyramidLayout;
        ProgramLayout drawLayout;
        ProgramLayout rasterLayout;
        ProgramLayout shadeLayout;
        ProgramLayout meshLayout;
        sameframe::PipelineHandle reset;
        sameframe::PipelineHandle instances;
        sameframe::PipelineHandle clusters;
        sameframe::PipelineHandle args;
        sameframe::PipelineHandle firstLevel;
        sameframe::PipelineHandle nextLevel;
        sameframe::PipelineHandle draw;
        sameframe::PipelineHandle clear;
        sameframe::PipelineHandle raster;
        sameframe::PipelineHandle shade;
        sameframe::PipelineHandle mesh;
        sameframe::BindGroupHandle argsGroup;
        // one for each program that reads the geometry, as their layouts have different stages
        sameframe::BindGroupHandle drawGeometry;
        sameframe::BindGroupHandle rasterGeometry;
        sameframe::BindGroupHandle shadeGeometry;
        sameframe::BindGroupHandle meshGeometry;
        sameframe::BindGroupHandle meshSettings;
        uint32_t cullParamsBytes = 0;
        uint32_t shadeParamsBytes = 0;
        uint32_t occlusionOffset = 0;
        uint32_t freezeOffset = 0;
        uint32_t computeRasterOffset = 0;
        uint32_t meshShadersOffset = 0;
        bool encodeSrgb = false;
    };

    // these change with the size
    struct SizedGroups {
        sameframe::BindGroupHandle cull;
        sameframe::BindGroupHandle pyramid;
        sameframe::BindGroupHandle raster;
        sameframe::BindGroupHandle shade;
    };

    struct FrameOffsets {
        uint32_t cull[2] = {};
        uint32_t shade = 0;
        uint32_t mesh = 0;
    };

    // a copy of the counts, on its way to stats_
    struct Readback {
        enum class State : uint8_t { Free, Copied, Reading };
        MiniNanite* demo = nullptr;
        sameframe::BufferHandle buffer;
        State state = State::Free;
    };

    sameframe::Result uploadScene(sameframe::Device& device);
    sameframe::Result createWorkBuffers(sameframe::Device& device);
    static sameframe::Result createCulling(sameframe::Device& device,
                                           const sameframe::ShaderProgram& program, Pipelines* out);
    sameframe::Result createArgs(sameframe::Device& device, const sameframe::ShaderProgram& program,
                                 Pipelines* out) const;
    static sameframe::Result createPyramid(sameframe::Device& device,
                                           const sameframe::ShaderProgram& program, Pipelines* out);
    sameframe::Result createDrawing(sameframe::Device& device,
                                    const sameframe::ShaderProgram& program, Pipelines* out) const;
    sameframe::Result createRaster(sameframe::Device& device,
                                   const sameframe::ShaderProgram& program, Pipelines* out) const;
    sameframe::Result createShading(sameframe::Device& device,
                                    const sameframe::ShaderProgram& program,
                                    sameframe::Format format, Pipelines* out) const;
    sameframe::Result createMeshDrawing(sameframe::Device& device,
                                        const sameframe::ShaderProgram& program,
                                        Pipelines* out) const;
    sameframe::Result createGeometry(sameframe::Device& device,
                                     const sameframe::ShaderProgram& program,
                                     const ProgramLayout& layout, size_t index,
                                     sameframe::BindGroupHandle* out) const;
    sameframe::Result createSizedGroups(sameframe::Device& device, const Pipelines& pipelines,
                                        SizedGroups* out) const;
    static void destroy(sameframe::Device& device, const SizedGroups& groups);
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroySized(sameframe::Device& device);

    bool copyConstants(sameframe::CommandList& cmd, const DemoFrame& frame,
                       const DemoTarget& target, bool culling, FrameOffsets* out);
    void cull(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const;
    void raster(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets) const;
    void buildPyramid(sameframe::CommandList& cmd) const;
    void draw(sameframe::CommandList& cmd, uint32_t pass, const FrameOffsets& offsets,
              bool usesMeshes, const DemoTarget& target) const;
    void shade(sameframe::CommandList& cmd, const FrameOffsets& offsets,
               const DemoTarget& target) const;
    void readStats();
    void copyStats(sameframe::CommandList& cmd);
    static void onRead(sameframe::Result result, const void* data, uint64_t size, void* user);

    uint32_t instanceCount_ = 0;
    uint32_t detail_ = 0;
    std::shared_ptr<const NaniteScene> scene_;
    sameframe::Device* device_ = nullptr;
    Stats stats_;
    bool hasMeshes_ = false;
    bool hasAtomic64_ = false;
    bool frozen_ = false;
    bool hasPyramid_ = false;
    View before_;

    sameframe::BufferHandle instances_;
    sameframe::BufferHandle sculptures_;
    sameframe::BufferHandle clusters_;
    sameframe::BufferHandle vertices_;
    sameframe::BufferHandle triangles_;
    sameframe::BufferHandle corners_;  // 0, 1, 2 and so on, as indices for one cluster
    sameframe::BufferHandle numbers_;  // the same for each visible cluster
    sameframe::BufferHandle batches_;
    sameframe::BufferHandle later_;
    sameframe::BufferHandle visible_;
    sameframe::BufferHandle counts_;
    sameframe::BufferHandle args_;
    std::vector<Readback> readbacks_;
    Pipelines pipelines_;

    Level size_;
    std::vector<Level> levels_;
    GpuTexture depth_;
    GpuTexture ids_;
    sameframe::BufferHandle pyramid_;
    sameframe::BufferHandle pixels_;
    SizedGroups sizedGroups_;
};
