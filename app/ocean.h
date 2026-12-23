#pragma once

#include <cstdint>
#include <vector>

#include "demo.h"
#include "ocean_waves.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// a deep sea made of 49,000 waves, with foam, under a sky lit by the sun
class Ocean : public Demo {
public:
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

    const OceanWaves& waves() const { return waves_; }

private:
    struct Texture {
        sameframe::TextureHandle texture;
        sameframe::TextureViewHandle view;
    };
    struct Pipelines {
        ProgramLayout skyLayout;
        ProgramLayout drawLayout;
        sameframe::BindGroupHandle skyGroup;
        sameframe::BindGroupHandle drawGroup;
        sameframe::PipelineHandle drawSky;
        sameframe::PipelineHandle measureLight;
        sameframe::PipelineHandle water;
        sameframe::PipelineHandle background;
        uint32_t sunTurnOffset = 0;  // in the params
        uint32_t sunHeightOffset = 0;
        bool encodeSrgb = false;
    };

    static sameframe::Result createTexture(sameframe::Device& device,
                                           const sameframe::TextureDesc& desc, Texture* out);
    static void destroy(sameframe::Device& device, Texture& texture);
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    sameframe::Result createNoise(sameframe::Device& device);
    sameframe::Result createFan(sameframe::Device& device);
    sameframe::Result createSky(sameframe::Device& device, const sameframe::ShaderProgram& program,
                                Pipelines* out) const;
    sameframe::Result createDrawing(sameframe::Device& device,
                                    const sameframe::ShaderProgram& program,
                                    sameframe::Format format, Pipelines* out) const;
    // only when the sun or the haze changes
    void updateSky(sameframe::CommandList& cmd, const DemoTarget& target);

    OceanWaves waves_;
    Texture noise_;
    Texture sky_;
    Texture color_;  // several samples a pixel, for smooth edges
    Texture depth_;
    sameframe::Format format_ = sameframe::Format::Unknown;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    sameframe::BufferHandle light_;
    sameframe::BufferHandle indices_;
    sameframe::SamplerHandle wrapped_;
    sameframe::SamplerHandle clamped_;
    Pipelines pipelines_;
    std::vector<uint8_t> skyParams_;  // empty makes the next frame draw it again
};
