#pragma once

#include <cstdint>
#include <vector>

#include "demo.h"
#include "gpu_sort.h"
#include "mpm_scene.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// jelly, sand, snow and liquid, simulated with MLS-MPM and drawn as Gaussian splats
class Mpm : public Demo {
public:
    explicit Mpm(uint32_t surfaceCount = 65000) : surfaceCount_(surfaceCount) {}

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

    // left in ComputeRead and GraphicsRead, laid out like Particle in mpm_common.slang
    sameframe::BufferHandle particles() const { return particles_; }
    uint32_t particleCount() const { return particleCount_; }

private:
    enum Kernel : uint32_t {
        ClearCells,
        ResetParticles,
        CountParticles,
        FindVolumes,
        Scatter,
        UpdateGrid,
        Gather,
        KernelCount,
    };

    struct Pipelines {
        ProgramLayout simLayout;
        ProgramLayout ballLayout;
        ProgramLayout projectLayout;
        ProgramLayout splatLayout;
        sameframe::BindGroupHandle simGroup;
        sameframe::BindGroupHandle ballGroup;
        sameframe::BindGroupHandle projectGroup;
        sameframe::BindGroupHandle splatGroup;
        sameframe::PipelineHandle kernels[KernelCount];
        sameframe::PipelineHandle balls;
        sameframe::PipelineHandle ballFloor;
        sameframe::PipelineHandle project;
        sameframe::PipelineHandle splats;
        sameframe::PipelineHandle splatFloor;
        uint32_t switchOffset = 0;  // of `splats` in the params
    };

    sameframe::Result createSort(sameframe::Device& device);
    sameframe::Result createBuffers(sameframe::Device& device);
    sameframe::Result uploadStart(sameframe::Device& device, const std::vector<MpmStart>& start);
    sameframe::Result createKernels(sameframe::Device& device,
                                    const sameframe::ShaderProgram& program, Pipelines* out) const;
    sameframe::Result createBalls(sameframe::Device& device,
                                  const sameframe::ShaderProgram& program, sameframe::Format format,
                                  Pipelines* out) const;
    sameframe::Result createProjection(sameframe::Device& device,
                                       const sameframe::ShaderProgram& program,
                                       Pipelines* out) const;
    sameframe::Result createSplats(sameframe::Device& device,
                                   const sameframe::ShaderProgram& program,
                                   sameframe::Format format, Pipelines* out) const;
    static void destroy(sameframe::Device& device, Pipelines& pipelines);
    void destroyDepth(sameframe::Device& device);

    void dispatch(sameframe::CommandList& cmd, Kernel kernel, uint32_t paramsOffset) const;
    void simulate(sameframe::CommandList& cmd, uint64_t number, const DemoTarget& target);
    bool showsSplats(const DemoTarget& target) const;
    // works out where each splat is on the screen, then sorts them back to front
    bool prepareSplats(sameframe::CommandList& cmd, uint32_t viewOffset,
                       const DemoTarget& target) const;
    void draw(sameframe::CommandList& cmd, uint32_t viewOffset, bool splats,
              const DemoTarget& target) const;

    uint32_t surfaceCount_ = 0;
    uint32_t particleCount_ = 0;
    uint64_t simulated_ = 0;  // the frame number the particles are at

    sameframe::BufferHandle start_;
    sameframe::BufferHandle particles_;
    sameframe::BufferHandle cells_;
    sameframe::BufferHandle velocities_;
    sameframe::BufferHandle splats_;
    SortBuffers sorted_;
    GpuSort sort_;
    SortJob sortJob_;
    Pipelines pipelines_;
    sameframe::TextureHandle depth_;
    sameframe::TextureViewHandle depthView_;
};
