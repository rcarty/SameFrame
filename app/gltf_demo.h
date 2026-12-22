#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "demo.h"
#include "gltf_scene.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// draws a glTF file with metal and roughness materials and one directional light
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

private:
    // blended, double sided and mirrored, one bit each
    static constexpr size_t kVariants = 8;

    struct Texture {
        sameframe::TextureHandle texture;
        sameframe::TextureViewHandle view;
    };
    struct Pipelines {
        ProgramLayout layout;
        sameframe::BindGroupHandle scene;
        std::vector<sameframe::BindGroupHandle> materials;
        std::array<sameframe::PipelineHandle, kVariants> variants;
        bool encodeSrgb = false;
    };
    struct Draw {
        SceneMesh mesh;
        size_t variant = 0;
        float rows[12] = {};
        sameframe::Vec3 center;
    };

    void prepareDraws();
    sameframe::Result createTexture(sameframe::Device& device, const char* name, uint32_t width,
                                    uint32_t height, uint32_t mipCount, bool srgb, Texture* out);
    sameframe::Result uploadMeshes(sameframe::Device& device);
    sameframe::Result uploadMaterials(sameframe::Device& device);
    sameframe::Result create(sameframe::Device& device, const sameframe::ShaderProgram& program,
                             sameframe::Format format, Pipelines* out) const;
    sameframe::Result createMaterialGroups(sameframe::Device& device, Pipelines* out) const;
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroyDepth(sameframe::Device& device);
    void recordDraws(sameframe::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target);

    std::shared_ptr<const Scene> scene_;  // null if it didn't load
    std::vector<Draw> draws_;             // opaque ones first
    size_t opaqueCount_ = 0;
    sameframe::BufferHandle vertices_;
    sameframe::BufferHandle indices_;
    sameframe::BufferHandle materials_;
    std::vector<Texture> textures_;  // the last is plain white
    std::vector<sameframe::SamplerHandle> samplers_;
    Pipelines pipelines_;
    Texture depth_;
};
