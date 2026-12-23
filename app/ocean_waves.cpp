#include "ocean_waves.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <random>
#include <utility>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kTexels = kOceanSize * kOceanSize;
constexpr uint32_t kFieldBytes = 16;
constexpr uint32_t kGroupSize = 8;
// these match ocean_common.slang
constexpr uint32_t kFoamSteps = 64;
constexpr uint32_t kFoamStepFrames = 4;
constexpr uint32_t kFoamCascades = 2;
constexpr uint32_t kFoamStepsAtOnce = kOceanBatches / kFoamCascades;
constexpr double kFramesPerSecond = 60.0;

constexpr sf::Access kRead = sf::Access::ComputeRead;
constexpr sf::Access kWrite = sf::Access::ComputeWrite;

// std::normal_distribution gives different numbers with each compiler
void nextNormals(std::mt19937& random, float* out) {
    constexpr double kRange = 4294967296.0;
    const double size = std::sqrt(-2.0 * std::log((static_cast<double>(random()) + 1.0) / kRange));
    const double angle = static_cast<double>(random()) / kRange * 2.0 * double{sf::kPi};
    out[0] = static_cast<float>(size * std::cos(angle));
    out[1] = static_cast<float>(size * std::sin(angle));
}

uint32_t groupsFor(uint32_t size) { return (size + kGroupSize - 1) / kGroupSize; }

bool copyParams(sf::CommandList& cmd, const std::vector<uint8_t>& values, uint32_t* offset) {
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    if (params.cpu) std::memcpy(params.cpu, values.data(), values.size());
    *offset = static_cast<uint32_t>(params.offset);
    return params.cpu != nullptr;
}

}

std::vector<OceanWave> makeOceanWaves() {
    constexpr double kGravity = 9.81;
    constexpr double kTension = 7.4e-5;
    constexpr double kTau = 6.28318530717958648;
    std::vector<OceanWave> waves(size_t{kTexels} * kOceanCascades);
    std::mt19937 random;
    for (uint32_t i = 0; i < waves.size(); ++i) {
        const auto signedIndex = [](uint32_t n) {
            const auto whole = static_cast<double>(n);
            return n < kOceanSize / 2 ? whole : whole - double{kOceanSize};
        };
        const double x = signedIndex(i % kOceanSize);
        const double z = signedIndex(i / kOceanSize % kOceanSize);
        const double k = std::sqrt(x * x + z * z) * kTau / double{kOceanLengths[i / kTexels]};
        const double speed = std::sqrt(k * (kGravity + kTension * k * k));
        nextNormals(random, waves[i].random);
        waves[i].turns = static_cast<uint32_t>(
            std::lround(speed * double{kOceanTurn} / kFramesPerSecond / kTau));
    }
    return waves;
}

sf::Result OceanWaves::init(sf::Device& device) {
    const sf::Result result = createBuffers(device);
    return result == sf::Result::Ok ? createMaps(device) : result;
}

sf::Result OceanWaves::createBuffers(sf::Device& device) {
    const std::vector<OceanWave> waves = makeOceanWaves();
    std::vector<float> circle(size_t{kOceanTurn} * 2);
    for (uint32_t i = 0; i < kOceanTurn; ++i) {
        const double angle = 6.28318530717958648 * i / kOceanTurn;
        circle[size_t{i} * 2] = static_cast<float>(std::cos(angle));
        circle[size_t{i} * 2 + 1] = static_cast<float>(std::sin(angle));
    }
    const struct {
        const char* name;
        uint64_t size;
        sf::BufferUsage usage;
        sf::BufferHandle* out;
    } buffers[] = {
        {"ocean waves", waves.size() * sizeof(OceanWave), sf::BufferUsage::CopyDst, &waves_},
        {"ocean circle", circle.size() * sizeof(float), sf::BufferUsage::CopyDst, &circle_},
        {"ocean spectrum", uint64_t{kTexels} * kOceanCascades * kFieldBytes,
         sf::BufferUsage::CopySrc, &spectrum_},
        {"ocean fields", uint64_t{kTexels} * kOceanBatches * kFieldBytes, sf::BufferUsage::CopySrc,
         &fields_},
        {"ocean foam", uint64_t{kTexels} * kFoamCascades * sizeof(float), sf::BufferUsage::None,
         &foam_},
    };
    for (const auto& buffer : buffers) {
        sf::BufferDesc desc;
        desc.name = buffer.name;
        desc.size = buffer.size;
        desc.usage = sf::BufferUsage::Storage | buffer.usage;
        const sf::Result result = device.createBuffer(desc, buffer.out);
        if (result != sf::Result::Ok) return result;
    }
    GpuUpload upload(device);
    sf::Result result =
        upload.buffer(waves_, waves.data(), waves.size() * sizeof(OceanWave), kRead);
    if (result != sf::Result::Ok) return result;
    result = upload.buffer(circle_, circle.data(), circle.size() * sizeof(float), kRead);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result OceanWaves::createMaps(sf::Device& device) {
    constexpr const char* kNames[kMaps] = {"ocean position", "ocean slope", "ocean detail"};
    for (uint32_t i = 0; i < kMaps; ++i) {
        sf::TextureDesc desc;
        desc.name = kNames[i];
        desc.kind = sf::TextureKind::Tex2DArray;
        desc.format = sf::Format::RGBA16Float;
        desc.size = {kOceanSize, kOceanSize, kOceanCascades};
        desc.mipCount = kMips;
        desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::Storage;
        sf::Result result = device.createTexture(desc, &maps_[i]);
        if (result != sf::Result::Ok) return result;
        sf::TextureViewDesc view;
        view.texture = maps_[i];
        view.kind = desc.kind;
        result = device.createTextureView(view, &mapViews_[i]);
        view.mipCount = 1;
        for (uint32_t mip = 0; mip < kMips && result == sf::Result::Ok; ++mip) {
            view.baseMip = mip;
            result = device.createTextureView(view, &mipViews_[size_t{mip} * kMaps + i]);
        }
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

sf::Result OceanWaves::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs) {
    // same order as Kernel
    constexpr struct {
        const char* name;
        Shader shader;
    } kKernels[] = {{"makeSpectrum", Waves}, {"moveWaves", Waves}, {"transform", Waves},
                    {"addFoam", Waves},      {"clearFoam", Waves}, {"writeMaps", Maps},
                    {"shrinkMaps", Mips}};
    static_assert(std::size(kKernels) == KernelCount);
    Pipelines next;
    sf::Result result = sf::Result::Ok;
    for (uint32_t i = 0; i < ShaderCount && result == sf::Result::Ok; ++i) {
        result = next.layouts[i].init(device, programs[i]);
    }
    for (uint32_t i = 0; i < KernelCount && result == sf::Result::Ok; ++i) {
        const Shader shader = kKernels[i].shader;
        result = createKernel(device, programs[shader], next.layouts[shader], kKernels[i].name,
                              &next.kernels[i]);
    }
    if (result == sf::Result::Ok) result = createGroups(device, programs, &next);
    destroy(device, result == sf::Result::Ok ? pipelines_ : next);
    if (result != sf::Result::Ok) return result;
    pipelines_ = std::move(next);
    lastParams_.clear();
    return result;
}

sf::Result OceanWaves::createGroups(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                    Pipelines* out) const {
    sf::BindGroupEntry waves[6];
    waves[0].buffer = device.transientBuffer();
    waves[0].size = programs[Waves].paramsBytes;
    waves[1].buffer = waves_;
    waves[2].buffer = circle_;
    waves[3].buffer = spectrum_;
    waves[4].buffer = fields_;
    waves[5].buffer = foam_;
    sf::Result result =
        createGroup(device, programs[Waves], out->layouts[Waves], waves, &out->waves);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry maps[6];
    maps[0].buffer = device.transientBuffer();
    maps[0].size = programs[Maps].paramsBytes;
    maps[1].buffer = fields_;
    maps[2].buffer = foam_;
    for (size_t i = 0; i < kMaps; ++i) maps[3 + i].texture = mipViews_[i];
    result = createGroup(device, programs[Maps], out->layouts[Maps], maps, &out->maps);
    for (size_t mip = 0; mip < out->mips.size() && result == sf::Result::Ok; ++mip) {
        sf::BindGroupEntry mips[6];
        for (size_t i = 0; i < 6; ++i) mips[i].texture = mipViews_[mip * kMaps + i];
        result = createGroup(device, programs[Mips], out->layouts[Mips], mips, &out->mips[mip]);
    }
    return result;
}

void OceanWaves::destroy(sf::Device& device, Pipelines& pipelines) {
    for (const sf::PipelineHandle kernel : pipelines.kernels) device.destroy(kernel);
    for (const sf::BindGroupHandle group : pipelines.mips) device.destroy(group);
    device.destroy(pipelines.maps);
    device.destroy(pipelines.waves);
    for (ProgramLayout& layout : pipelines.layouts) layout.shutdown(device);
}

void OceanWaves::shutdown(sf::Device& device) {
    destroy(device, pipelines_);
    for (const sf::TextureViewHandle view : mipViews_) device.destroy(view);
    for (const sf::TextureViewHandle view : mapViews_) device.destroy(view);
    for (const sf::TextureHandle map : maps_) device.destroy(map);
    for (const sf::BufferHandle buffer : {waves_, circle_, spectrum_, fields_, foam_}) {
        device.destroy(buffer);
    }
    *this = {};
}

void OceanWaves::dispatch(sf::CommandList& cmd, Kernel kernel, const Step& step) const {
    // every kernel binds all three as writable
    const sf::BufferBarrier barriers[] = {
        {spectrum_, kWrite, kWrite}, {fields_, kWrite, kWrite}, {foam_, kWrite, kWrite}};
    cmd.barrier(barriers, {});
    cmd.setPipeline(pipelines_.kernels[kernel]);
    cmd.setBindGroup(0, pipelines_.waves, {&step.paramsOffset, 1});
    cmd.setPushConstants(&step.push, sizeof(step.push));
    if (kernel == Transform) {
        cmd.dispatch(kOceanSize, step.push.batches, 1);
    } else {
        cmd.dispatch(groupsFor(kOceanSize), groupsFor(kOceanSize), step.layers);
    }
}

void OceanWaves::transform(sf::CommandList& cmd, Step step) const {
    step.layers = step.push.batches;
    dispatch(cmd, MoveWaves, step);
    dispatch(cmd, Transform, step);
    step.push.isColumn = 1;
    dispatch(cmd, Transform, step);
}

void OceanWaves::updateFoam(sf::CommandList& cmd, uint64_t number, uint32_t paramsOffset,
                            bool restart) {
    Step step;
    step.paramsOffset = paramsOffset;
    step.layers = kFoamCascades;
    step.push.isFoam = 1;
    // the sea loops, so there's always something before the first frame
    number += kOceanTurn / kFoamStepFrames;
    if (restart || number < foamStep_ || number - foamStep_ > kFoamSteps) {
        dispatch(cmd, ClearFoam, step);
        foamStep_ = number - kFoamSteps;
    }
    while (foamStep_ < number) {
        const uint64_t count = std::min(number - foamStep_, uint64_t{kFoamStepsAtOnce});
        step.push.frame = static_cast<uint32_t>((foamStep_ + 1) * kFoamStepFrames % kOceanTurn);
        step.push.batches = static_cast<uint32_t>(count) * kFoamCascades;
        transform(cmd, step);
        dispatch(cmd, AddFoam, step);
        foamStep_ += count;
    }
}

void OceanWaves::writeMaps(sf::CommandList& cmd, uint32_t sinceFoam, uint32_t paramsOffset) const {
    cmd.setPipeline(pipelines_.kernels[WriteMaps]);
    cmd.setBindGroup(0, pipelines_.maps, {&paramsOffset, 1});
    cmd.setPushConstants(&sinceFoam, sizeof(sinceFoam));
    cmd.dispatch(groupsFor(kOceanSize), groupsFor(kOceanSize), kOceanCascades);
    sf::TextureBarrier barriers[kMaps];
    for (uint32_t i = 0; i < kMaps; ++i) {
        barriers[i].texture = maps_[i];
        barriers[i].before = kWrite;
        barriers[i].after = kRead;
        barriers[i].mipCount = 1;
    }
    for (uint32_t mip = 1; mip < kMips; ++mip) {
        for (sf::TextureBarrier& barrier : barriers) barrier.baseMip = mip - 1;
        cmd.barrier({}, barriers);
        const uint32_t size = kOceanSize >> mip;
        cmd.setPipeline(pipelines_.kernels[ShrinkMaps]);
        cmd.setBindGroup(0, pipelines_.mips[mip - 1]);
        cmd.setPushConstants(&size, sizeof(size));
        cmd.dispatch(groupsFor(size), groupsFor(size), kOceanCascades);
    }
}

void OceanWaves::record(sf::CommandList& cmd, uint64_t frame,
                        sf::Span<const std::vector<uint8_t>> params, GpuTimer& timer) {
    uint32_t wavesOffset = 0;
    uint32_t mapsOffset = 0;
    if (!copyParams(cmd, params[Waves], &wavesOffset) ||
        !copyParams(cmd, params[Maps], &mapsOffset)) {
        return;
    }
    const bool restart = lastParams_ != params[Waves];
    const sf::Access before = lastParams_.empty() ? sf::Access::None : kRead;
    const sf::BufferBarrier toWrite[] = {
        {spectrum_, before, kWrite}, {fields_, before, kWrite}, {foam_, before, kWrite}};
    sf::TextureBarrier mapBarriers[kMaps * 2];
    for (uint32_t i = 0; i < kMaps; ++i) {
        mapBarriers[i].texture = maps_[i];
        mapBarriers[i].after = kWrite;
    }
    cmd.barrier(toWrite, {mapBarriers, kMaps});
    lastParams_ = params[Waves];

    sf::ComputePassDesc pass;
    pass.name = "ocean waves";
    pass.timestamps = timer.pass(pass.name);
    cmd.beginComputePass(pass);
    Step step;
    step.paramsOffset = wavesOffset;
    step.layers = kOceanCascades;
    if (restart) dispatch(cmd, MakeSpectrum, step);
    updateFoam(cmd, frame / kFoamStepFrames, wavesOffset, restart);
    step.push.frame = static_cast<uint32_t>(frame % kOceanTurn);
    step.push.batches = kOceanBatches;
    transform(cmd, step);
    const sf::BufferBarrier toRead[] = {
        {spectrum_, kWrite, kRead}, {fields_, kWrite, kRead}, {foam_, kWrite, kRead}};
    cmd.barrier(toRead, {});
    writeMaps(cmd, static_cast<uint32_t>(frame % kFoamStepFrames), mapsOffset);
    cmd.endComputePass();

    for (uint32_t i = 0; i < kMaps * 2; ++i) {
        const bool last = i >= kMaps;
        mapBarriers[i].texture = maps_[i % kMaps];
        mapBarriers[i].before = last ? kWrite : kRead;
        mapBarriers[i].after = sf::Access::GraphicsRead;
        mapBarriers[i].baseMip = last ? kMips - 1 : 0;
        mapBarriers[i].mipCount = last ? 1 : kMips - 1;
    }
    cmd.barrier({}, mapBarriers);
}
