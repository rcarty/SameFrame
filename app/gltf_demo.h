#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "demo.h"
#include "environment.h"
#include "gltf_scene.h"
#include "pipeline_batch.h"
#include "program_layout.h"
#include "ray_scene.h"
#include "sameframe/rhi.h"
#include "shadow_cascades.h"

// draws a glTF file with metal and roughness materials, one light with shadows, and a sky
class GltfDemo : public Demo {
public:
    // an empty path loads the scene that comes with the app
    explicit GltfDemo(const std::string& path);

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

    std::string error() const override { return error_; }

private:
    // blended, double sided and mirrored, one bit each
    static constexpr size_t kVariants = 8;

    struct Texture {
        sameframe::TextureHandle texture;
        sameframe::TextureViewHandle view;
    };
    enum class DrawKind { Shadow, Depth, Mapped, Traced };
    // one shader file, with a bind group for each material
    struct Pipelines {
        ProgramLayout layout;
        sameframe::BindGroupHandle shared;
        std::vector<sameframe::BindGroupHandle> materials;
        std::array<sameframe::PipelineHandle, kVariants> variants;
        // these trace their shadows, and are empty on GPUs that can't
        std::array<sameframe::PipelineHandle, kVariants> rayVariants;
        std::array<sameframe::PipelineHandle, kVariants> depthVariants;
        sameframe::BindGroupHandle rays;
    };
    struct Programs {
        Pipelines main;
        Pipelines shadow;
        sameframe::PipelineHandle sky;
        bool encodeSrgb = false;
        uint32_t lightTurnOffset = 0;  // in the params
        uint32_t lightHeightOffset = 0;
        uint32_t rayShadowsOffset = 0;
    };
    struct Draw {
        SceneMesh mesh;
        size_t variant = 0;
        size_t shadowVariant = 0;
        float rows[12] = {};
        sameframe::Vec3 center;
    };

    void prepareDraws();
    bool startInside(sameframe::OrbitController& orbit, sameframe::Camera& camera) const;
    sameframe::Result createTexture(sameframe::Device& device, const char* name, uint32_t width,
                                    uint32_t height, uint32_t mipCount, bool srgb, Texture* out);
    sameframe::Result createShadowMap(sameframe::Device& device);
    sameframe::Result uploadMeshes(sameframe::Device& device);
    sameframe::Result uploadMaterials(sameframe::Device& device);
    sameframe::Result initRays(sameframe::Device& device);
    sameframe::Result createMain(sameframe::Device& device, const sameframe::ShaderProgram& program,
                                 sameframe::Format format, Programs* out,
                                 PipelineBatch* batch) const;
    sameframe::Result createShadow(sameframe::Device& device,
                                   const sameframe::ShaderProgram& program, Pipelines* out,
                                   PipelineBatch* batch) const;
    sameframe::Result createMaterialGroups(sameframe::Device& device, bool forShadow,
                                           Pipelines* out) const;
    static void destroy(sameframe::Device& device, Programs& programs);
    void destroyDepth(sameframe::Device& device);
    void recordShadows(sameframe::CommandList& cmd, const std::array<Cascade, kCascades>& cascades,
                       GpuTimer& timer);
    void recordDepth(sameframe::CommandList& cmd, GpuTimer& timer,
                     sameframe::Span<const uint32_t> offsets) const;
    void recordDraws(sameframe::CommandList& cmd, const Pipelines& pipelines, DrawKind kind,
                     size_t first, size_t last, sameframe::Span<const uint32_t> offsets) const;

    std::string error_;                   // why it didn't load
    std::shared_ptr<const Scene> scene_;  // null if it didn't load
    std::vector<Draw> draws_;             // opaque ones first
    size_t opaqueCount_ = 0;
    sameframe::BufferHandle vertices_;
    sameframe::BufferHandle indices_;
    sameframe::BufferHandle materials_;
    std::vector<Texture> textures_;  // the last is plain white
    std::vector<sameframe::SamplerHandle> samplers_;
    Programs programs_;
    bool hasRays_ = false;
    RayScene rayScene_;
    Environment environment_;
    Texture shadows_;
    std::array<sameframe::TextureViewHandle, kCascades> shadowLayers_;
    sameframe::SamplerHandle shadowSampler_;
    bool shadowsDrawn_ = false;
    SceneSphere sphere_;
    Texture depth_;
};
