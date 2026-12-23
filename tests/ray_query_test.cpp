#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "backend.h"
#include "gpu_sort/sort_harness.h"
#include "gpu_upload.h"
#include "program_layout.h"
#include "shader/shader_compiler.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr float kMiss = -1.0f;
constexpr uint32_t kMaxInstances = 8;

// these match rhi_ray_query.slang
enum Cull : uint32_t { CullNone, CullBack, CullFront };

struct Ray {
    float origin[3] = {};
    uint32_t mask = 0xff;
    float direction[3] = {};
    uint32_t cull = CullNone;
};

struct Hit {
    float distance = kMiss;
    uint32_t instance = 0;
    uint32_t triangle = 0;
    uint32_t front = 0;
    float barycentrics[2] = {};
    uint32_t skipped = 0;
    uint32_t padding = 0;
};
static_assert(sizeof(Ray) == 32 && sizeof(Hit) == 32);

struct Case {
    const char* name;
    Ray ray;
    Hit hit;
};

// the position isn't at the start, to check that offsets work
struct Vertex {
    float padding[2] = {};
    float position[3] = {};
};

struct Log {
    int errors = 0;
    bool expected = false;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    auto* log = static_cast<Log*>(user);
    if (level == sf::LogLevel::Error) ++log->errors;
    std::fprintf(stderr, "%s%s\n", log->expected ? "expected: " : "", message);
}

bool check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what);
    return ok;
}

// true if the call fails and says why
template <typename Fn>
bool reportsError(Log& log, Fn fails) {
    const int before = log.errors;
    log.expected = true;
    const bool failed = fails();
    log.expected = false;
    const bool reported = failed && log.errors > before;
    log.errors = before;
    return reported;
}

Ray down(float x, float y, uint32_t cull = CullNone, uint32_t mask = 0xff) {
    return {{x, y, 5.0f}, mask, {0.0f, 0.0f, -1.0f}, cull};
}

Ray up(float x, float y, uint32_t cull = CullNone) {
    return {{x, y, -5.0f}, 0xff, {0.0f, 0.0f, 1.0f}, cull};
}

// squares from 0 to 1 facing +Z, spread along X, with the last one full of holes
const Case kCases[] = {
    {"first triangle", down(0.75f, 0.25f), {5.0f, 7, 0, 1, {0.5f, 0.25f}}},
    {"second triangle", down(0.25f, 0.75f), {5.0f, 7, 1, 1, {0.25f, 0.5f}}},
    {"beside it", down(1.5f, 0.5f), {}},
    {"nearest from below", up(0.75f, 0.25f), {2.0f, 8, 0, 0, {0.5f, 0.25f}}},
    {"front face kept", down(0.75f, 0.25f, CullBack), {5.0f, 7, 0, 1, {0.5f, 0.25f}}},
    {"front face skipped", down(0.75f, 0.25f, CullFront), {}},
    {"back face skipped", up(0.75f, 0.25f, CullBack), {}},
    {"back face kept", up(0.75f, 0.25f, CullFront), {2.0f, 8, 0, 0, {0.5f, 0.25f}}},
    {"mirrored front", down(9.25f, 0.25f, CullBack), {5.0f, 9, 0, 1, {0.5f, 0.25f}}},
    {"mirrored back", up(9.25f, 0.25f, CullBack), {}},
    {"double sided", up(30.75f, 0.25f, CullBack), {5.0f, 0xabcdef, 0, 0, {0.5f, 0.25f}}},
    {"scaled", down(41.5f, 0.5f), {4.0f, 10, 0, 1, {0.5f, 0.25f}}},
    {"masked out", down(20.25f, 0.5f, CullNone, 1), {}},
    {"solid part", down(20.5f, 0.25f, CullNone, 2), {5.0f, 11, 0, 1, {0.25f, 0.25f}}},
    {"through a hole", down(20.875f, 0.125f, CullNone, 2), {kMiss, 0, 0, 0, {}, 1}},
};
constexpr uint32_t kCaseCount = static_cast<uint32_t>(std::size(kCases));

bool matches(const Hit& a, const Hit& b) {
    const auto close = [](float x, float y) { return std::abs(x - y) < 1e-4f; };
    return close(a.distance, b.distance) && a.instance == b.instance && a.triangle == b.triangle &&
           a.front == b.front && close(a.barycentrics[0], b.barycentrics[0]) &&
           close(a.barycentrics[1], b.barycentrics[1]) && a.skipped == b.skipped;
}

sf::AccelInstance place(sf::AccelStructHandle bottomLevel, uint32_t id, float x, float z,
                        float scaleX = 1.0f, float scale = 1.0f) {
    sf::AccelInstance instance;
    instance.bottomLevel = bottomLevel;
    instance.id = id;
    instance.worldFromLocal[0] = scaleX * scale;
    instance.worldFromLocal[3] = x;
    instance.worldFromLocal[5] = scale;
    instance.worldFromLocal[10] = scale;
    instance.worldFromLocal[11] = z;
    return instance;
}

class RayQueryTest {
public:
    RayQueryTest(sf::Device& device, Log& log) : device_(device), log_(log) {}

    bool run(const sf::ShaderProgram& program) {
        bool ok = createBuffers() && createAccelStructs() && createPipeline(program);
        ok = ok && testHits() && testRebuild();
        ok = ok && testMistakes();
        shutdown();
        return ok;
    }

private:
    bool createBuffer(const char* name, uint64_t size, sf::BufferUsage usage,
                      sf::BufferHandle* out) {
        sf::BufferDesc desc;
        desc.name = name;
        desc.size = size;
        desc.usage = usage | sf::BufferUsage::CopyDst | sf::BufferUsage::CopySrc;
        return check(device_.createBuffer(desc, out) == sf::Result::Ok, name);
    }

    bool createBuffers() {
        const Vertex vertices[] = {{{}, {0.0f, 0.0f, 0.0f}},
                                   {{}, {1.0f, 0.0f, 0.0f}},
                                   {{}, {1.0f, 1.0f, 0.0f}},
                                   {{}, {0.0f, 1.0f, 0.0f}}};
        const uint32_t wide[] = {0, 1, 2, 0, 2, 3};
        const uint16_t narrow[] = {9, 9, 0, 1, 2, 9};
        std::vector<Ray> rays;
        for (const Case& item : kCases) rays.push_back(item.ray);
        constexpr sf::BufferUsage kInput = sf::BufferUsage::AccelInput;
        constexpr sf::BufferUsage kStorage = sf::BufferUsage::Storage;
        if (!createBuffer("ray vertices", sizeof(vertices), kInput, &vertices_) ||
            !createBuffer("ray indices", sizeof(wide), kInput, &indices_) ||
            !createBuffer("ray short indices", sizeof(narrow), kInput, &shortIndices_) ||
            !createBuffer("rays", sizeof(Ray) * kCaseCount, kStorage, &rays_) ||
            !createBuffer("ray hits", sizeof(Hit) * kCaseCount, kStorage, &hits_)) {
            return false;
        }
        GpuUpload upload(device_);
        upload.buffer(vertices_, vertices, sizeof(vertices), sf::Access::AccelInput);
        upload.buffer(indices_, wide, sizeof(wide), sf::Access::AccelInput);
        upload.buffer(shortIndices_, narrow, sizeof(narrow), sf::Access::AccelInput);
        upload.buffer(rays_, rays.data(), sizeof(Ray) * kCaseCount, sf::Access::ComputeRead);
        return check(upload.finish() == sf::Result::Ok, "upload");
    }

    bool createAccelStructs() {
        sf::AccelGeometry geometry[1];
        geometry[0].vertices = vertices_;
        geometry[0].vertexOffset = offsetof(Vertex, position);
        geometry[0].vertexStride = sizeof(Vertex);
        geometry[0].vertexCount = 4;
        geometry[0].indices = indices_;
        geometry[0].indexCount = 6;
        sf::AccelStructDesc desc;
        desc.name = "square";
        desc.geometry = geometry;
        bool ok = device_.createAccelStruct(desc, &square_) == sf::Result::Ok;
        geometry[0].indices = shortIndices_;
        geometry[0].indexOffset = 4;
        geometry[0].indexCount = 3;
        geometry[0].indexType = sf::IndexType::Uint16;
        geometry[0].opaque = false;
        desc.name = "holes";
        ok = ok && device_.createAccelStruct(desc, &holes_) == sf::Result::Ok;
        sf::AccelStructDesc top;
        top.name = "world";
        top.maxInstances = kMaxInstances;
        ok = ok && device_.createAccelStruct(top, &world_) == sf::Result::Ok;
        if (!check(ok, "createAccelStruct")) return false;

        uint64_t bytes = 0;
        for (const sf::AccelStructHandle handle : {square_, holes_, world_}) {
            offsets_.push_back(bytes);
            const uint64_t size = device_.accelScratchBytes(handle);
            if (!check(size > 0, "scratch size")) return false;
            bytes += (size + sf::kAccelScratchAlignment - 1) / sf::kAccelScratchAlignment *
                     sf::kAccelScratchAlignment;
        }
        return createBuffer("ray scratch", bytes, sf::BufferUsage::Storage, &scratch_);
    }

    bool createPipeline(const sf::ShaderProgram& program) {
        sf::BindGroupEntry entries[3];
        for (uint32_t i = 0; i < 3; ++i) entries[i].slot = i;
        entries[0].accelStruct = world_;
        entries[1].buffer = rays_;
        entries[2].buffer = hits_;
        if (!check(layout_.init(device_, program) == sf::Result::Ok, "layout")) return false;
        sf::BindGroupDesc group;
        group.name = "rays";
        group.layout = layout_.group(0);
        group.entries = entries;
        sf::ComputePipelineDesc desc;
        desc.name = "rays";
        desc.shader = shaderCode(program, sf::ShaderStage::Compute);
        desc.layout = layout_.pipelineLayout();
        return check(device_.createBindGroup(group, &group_) == sf::Result::Ok, "bind group") &&
               check(device_.createComputePipeline(desc, &pipeline_) == sf::Result::Ok, "pipeline");
    }

    sf::AccelBuild build(sf::AccelStructHandle target, size_t slot) const {
        sf::AccelBuild item;
        item.target = target;
        item.scratch = scratch_;
        item.scratchOffset = offsets_[slot];
        return item;
    }

    void trace(sf::CommandList& cmd) const {
        sf::ComputePassDesc pass;
        pass.name = "rays";
        cmd.beginComputePass(pass);
        cmd.setPipeline(pipeline_);
        cmd.setBindGroup(0, group_);
        cmd.dispatch(kCaseCount, 1, 1);
        cmd.endComputePass();
    }

    // builds and traces in one list, so it also checks the waiting between them
    template <typename Fn>
    bool render(Fn record, std::vector<Hit>* hits) {
        if (!check(device_.beginFrame() == sf::Result::Ok, "beginFrame")) return false;
        sf::CommandList* cmd = device_.beginCommands("rays");
        record(*cmd);
        trace(*cmd);
        sf::CommandList* const lists[] = {cmd};
        const sf::Result result = device_.submit(lists);
        device_.endFrame();
        std::vector<uint32_t> words;
        constexpr size_t kWords = sizeof(Hit) * kCaseCount / sizeof(uint32_t);
        if (!check(result == sf::Result::Ok && download(device_, hits_, sf::Access::ComputeWrite,
                                                        kWords, &words) == sf::Result::Ok,
                   "trace")) {
            return false;
        }
        hits->resize(kCaseCount);
        std::memcpy(static_cast<void*>(hits->data()), words.data(), sizeof(Hit) * kCaseCount);
        return true;
    }

    bool testHits() {
        sf::AccelInstance instances[] = {
            place(square_, 7, 0.0f, 0.0f),
            place(square_, 8, 0.0f, -3.0f),
            place(square_, 9, 10.0f, 0.0f, -1.0f),
            place(square_, 0xabcdef, 30.0f, 0.0f),
            place(square_, 10, 40.0f, 1.0f, 1.0f, 2.0f),
            place(holes_, 11, 20.0f, 0.0f),
        };
        instances[3].doubleSided = true;
        instances[5].mask = 2;
        std::vector<Hit> hits;
        const auto record = [&](sf::CommandList& cmd) {
            const sf::AccelBuild bottom[] = {build(square_, 0), build(holes_, 1)};
            cmd.buildAccelStructs(bottom);
            sf::AccelBuild top[] = {build(world_, 2)};
            top[0].instances = instances;
            cmd.buildAccelStructs(top);
        };
        if (!render(record, &hits)) return false;
        bool ok = true;
        for (size_t i = 0; i < kCaseCount; ++i) {
            const Hit& hit = hits[i];
            if (matches(hit, kCases[i].hit)) continue;
            ok = check(false, kCases[i].name);
            std::fprintf(
                stderr, "  distance %g, instance %u, triangle %u, front %u, at %g %g, %u skipped\n",
                static_cast<double>(hit.distance), hit.instance, hit.triangle, hit.front,
                static_cast<double>(hit.barycentrics[0]), static_cast<double>(hit.barycentrics[1]),
                hit.skipped);
        }
        return ok;
    }

    // with fewer instances, then with none
    bool testRebuild() {
        const sf::AccelInstance moved[] = {place(square_, 20, 0.0f, 2.0f)};
        for (const size_t count : {size_t{1}, size_t{0}}) {
            std::vector<Hit> hits;
            const auto record = [&](sf::CommandList& cmd) {
                sf::AccelBuild top[] = {build(world_, 2)};
                top[0].instances = {moved, count};
                cmd.buildAccelStructs(top);
            };
            if (!render(record, &hits)) return false;
            const float expected = count == 1 ? 3.0f : kMiss;
            if (!check(
                    std::abs(hits[0].distance - expected) < 1e-4f && hits[0].instance == count * 20,
                    "rebuild")) {
                return false;
            }
        }
        return true;
    }

    bool submitFails(const sf::AccelBuild& item) {
        if (device_.beginFrame() != sf::Result::Ok) return false;
        sf::CommandList* cmd = device_.beginCommands("mistake");
        cmd->buildAccelStructs({&item, 1});
        sf::CommandList* const lists[] = {cmd};
        const bool failed = device_.submit(lists) != sf::Result::Ok;
        device_.endFrame();
        return failed;
    }

    bool testMistakes() {
        sf::AccelStructHandle handle;
        bool ok = check(reportsError(log_,
                                     [&] {
                                         return device_.createAccelStruct({}, &handle) ==
                                                sf::Result::InvalidArgument;
                                     }),
                        "a structure needs geometry or instances");
        sf::AccelBuild item = build(square_, 0);
        item.scratchOffset = 4;
        ok =
            check(reportsError(log_, [&] { return submitFails(item); }), "badly aligned scratch") &&
            ok;
        item = build(world_, 2);
        const std::vector<sf::AccelInstance> tooMany(kMaxInstances + 1,
                                                     place(square_, 0, 0.0f, 0.0f));
        item.instances = {tooMany.data(), tooMany.size()};
        ok = check(reportsError(log_, [&] { return submitFails(item); }), "too many instances") &&
             ok;
        item.instances = {tooMany.data(), 1};
        sf::AccelInstance wrong = place(world_, 0, 0.0f, 0.0f);
        item.instances = {&wrong, 1};
        ok = check(reportsError(log_, [&] { return submitFails(item); }),
                   "a top level inside another") &&
             ok;

        // the upload says it's for drawing, but the build reads it
        ok = check(reportsError(log_,
                                [&] {
                                    const uint32_t wide[] = {0, 1, 2, 0, 2, 3};
                                    GpuUpload upload(device_);
                                    upload.buffer(indices_, wide, sizeof(wide),
                                                  sf::Access::IndexRead);
                                    upload.finish();
                                    return !submitFails(build(square_, 0));
                                }),
                   "a missing barrier") &&
             ok;
        return ok;
    }

    void shutdown() {
        device_.waitIdle();
        device_.destroy(pipeline_);
        device_.destroy(group_);
        layout_.shutdown(device_);
        for (const sf::AccelStructHandle handle : {world_, holes_, square_})
            device_.destroy(handle);
        for (const sf::BufferHandle buffer :
             {vertices_, indices_, shortIndices_, rays_, hits_, scratch_}) {
            device_.destroy(buffer);
        }
    }

    sf::Device& device_;
    Log& log_;
    sf::BufferHandle vertices_;
    sf::BufferHandle indices_;
    sf::BufferHandle shortIndices_;
    sf::BufferHandle rays_;
    sf::BufferHandle hits_;
    sf::BufferHandle scratch_;
    std::vector<uint64_t> offsets_;
    sf::AccelStructHandle square_;
    sf::AccelStructHandle holes_;
    sf::AccelStructHandle world_;
    ProgramLayout layout_;
    sf::PipelineHandle pipeline_;
    sf::BindGroupHandle group_;
};

bool testWithout(sf::Device& device, Log& log) {
    sf::AccelStructDesc desc;
    desc.maxInstances = 1;
    sf::AccelStructHandle handle;
    return check(
        reportsError(
            log,
            [&] { return device.createAccelStruct(desc, &handle) == sf::Result::Unsupported; }),
        "no structures without Feature::RayQuery");
}

}

int main(int argc, char** argv) {
    sf::DeviceDesc desc;
    if (argc != 3 || !parseBackend(argv[2], &desc.backend)) return 2;
    Log log;
    desc.log = onLog;
    desc.adapterName = testAdapter();
    desc.logUser = &log;
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = createDeviceNow(desc, &result);
    if (result == sf::Result::Unsupported) return kSkipped;
    if (!device) return 1;
    const char* name = backendName(desc.backend);
    bool ok = true;
    if (sf::hasAny(device->caps().features, sf::Feature::RayQuery)) {
        std::printf("%s has ray queries\n", name);
        sf::ShaderCompiler compiler(argv[1]);
        sf::ShaderProgram program;
        std::string messages;
        ok = compiler.compile(desc.backend, "rhi_ray_query", &program, &messages);
        std::fprintf(stderr, "%s", messages.c_str());
        ok = check(ok && messages.empty(), "compiles without warnings") &&
             RayQueryTest(*device, log).run(program);
    } else {
        std::printf("%s has no ray queries\n", name);
        ok = testWithout(*device, log);
    }
    sf::destroyDevice(device);
    return ok && log.errors == 0 ? 0 : 1;
}
