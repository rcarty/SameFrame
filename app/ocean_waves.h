#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "demo.h"
#include "program_layout.h"
#include "sameframe/rhi.h"

// these match ocean_common.slang
constexpr uint32_t kOceanSize = 256;
constexpr uint32_t kOceanCascades = 4;
constexpr float kOceanLengths[kOceanCascades] = {797.0f, 167.0f, 37.0f, 7.9f};
constexpr uint32_t kOceanTurn = 16384;
constexpr uint32_t kOceanBatches = kOceanCascades * 2;

// matches Wave in ocean_waves.slang
struct OceanWave {
    float random[2] = {};
    uint32_t turns = 0;
    uint32_t unused = 0;
};

std::vector<OceanWave> makeOceanWaves();

// the shape of the sea at any frame, worked out with FFTs on the GPU
class OceanWaves {
public:
    static constexpr uint32_t kMips = 9;
    static constexpr uint32_t kMaps = 3;
    enum Shader : uint32_t { Waves, Maps, Mips, ShaderCount };

    sameframe::Result init(sameframe::Device& device);
    // in the same order as Shader
    sameframe::Result setShaders(sameframe::Device& device,
                                 sameframe::Span<const sameframe::ShaderProgram> programs);
    void shutdown(sameframe::Device& device);

    // leaves the maps in GraphicsRead
    void record(sameframe::CommandList& cmd, uint64_t frame,
                sameframe::Span<const std::vector<uint8_t>> params, GpuTimer& timer);

    // position, slope and detail, with a layer for each cascade
    sameframe::TextureViewHandle map(size_t index) const { return mapViews_[index]; }
    // both left in ComputeRead, for tests
    sameframe::BufferHandle spectrum() const { return spectrum_; }
    sameframe::BufferHandle fields() const { return fields_; }

private:
    enum Kernel : uint32_t {
        MakeSpectrum,
        MoveWaves,
        Transform,
        AddFoam,
        ClearFoam,
        WriteMaps,
        ShrinkMaps,
        KernelCount
    };

    // this matches ocean_waves.slang
    struct PushConstants {
        uint32_t frame = 0;
        uint32_t batches = 0;
        uint32_t isFoam = 0;
        uint32_t isColumn = 0;
    };

    struct Step {
        PushConstants push;
        uint32_t paramsOffset = 0;
        uint32_t layers = 0;
    };

    struct Pipelines {
        std::array<ProgramLayout, ShaderCount> layouts;
        std::array<sameframe::PipelineHandle, KernelCount> kernels;
        sameframe::BindGroupHandle waves;
        sameframe::BindGroupHandle maps;
        std::array<sameframe::BindGroupHandle, kMips - 1> mips;
    };

    sameframe::Result createBuffers(sameframe::Device& device);
    sameframe::Result createMaps(sameframe::Device& device);
    sameframe::Result createGroups(sameframe::Device& device,
                                   sameframe::Span<const sameframe::ShaderProgram> programs,
                                   Pipelines* out) const;
    static void destroy(sameframe::Device& device, Pipelines& pipelines);

    void dispatch(sameframe::CommandList& cmd, Kernel kernel, const Step& step) const;
    // fills the fields for one frame, or for a few foam steps from there
    void transform(sameframe::CommandList& cmd, Step step) const;
    void updateFoam(sameframe::CommandList& cmd, uint64_t number, uint32_t paramsOffset,
                    bool restart);
    void writeMaps(sameframe::CommandList& cmd, uint32_t sinceFoam, uint32_t paramsOffset) const;

    sameframe::BufferHandle waves_;
    sameframe::BufferHandle circle_;
    sameframe::BufferHandle spectrum_;
    sameframe::BufferHandle fields_;
    sameframe::BufferHandle foam_;
    std::array<sameframe::TextureHandle, kMaps> maps_;
    std::array<sameframe::TextureViewHandle, kMaps> mapViews_;
    std::array<sameframe::TextureViewHandle, size_t{kMaps} * kMips> mipViews_;
    Pipelines pipelines_;
    std::vector<uint8_t> lastParams_;  // empty makes the next frame start again
    uint64_t foamStep_ = 0;
};
