#include "mini_nanite.h"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "backend.h"
#include "headless.h"
#include "image/compare.h"
#include "shader_params.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

// odd sizes, so the depth pyramid has to round up
constexpr uint32_t kWidth = 333;
constexpr uint32_t kHeight = 187;
constexpr uint32_t kInstances = 900;
constexpr uint32_t kDetail = 64;
constexpr uint64_t kFrames = 6;
constexpr int kSkipped = 77;

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

struct Setting {
    const char* name = "";
    const char* value = "";
};

struct Run {
    std::vector<sf::Image> images;
    std::vector<MiniNanite::Stats> stats;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

// moves in and turns, so things keep coming out from behind others
sf::Camera cameraAt(uint64_t number) {
    sf::Camera camera;
    const float t = static_cast<float>(number);
    camera.position = sf::vec3(3.0f - t * 0.6f, 3.5f - t * 0.2f, 9.0f - t * 1.1f);
    sf::lookAt(camera, sf::vec3(t * 0.8f, 0.5f, -6.0f));
    return camera;
}

bool runFrames(sf::Device& device, sf::ShaderCompiler& compiler, const Setting& setting, Run* out) {
    MiniNanite demo(kInstances, kDetail);
    ShaderParams params;
    params.set(setting.name, setting.value);
    HeadlessDemo headless;
    sf::Result result = headless.init(device, demo, compiler, kWidth, kHeight);
    params.reset(headless.programs());
    out->images.resize(kFrames);
    for (uint64_t i = 0; i < kFrames && result == sf::Result::Ok; ++i) {
        // rocks turn further between frames this way
        result = headless.drawImage(device, {i * 20, cameraAt(i)}, params, &out->images[i]);
        // the numbers for the frame before
        if (i > 0) out->stats.push_back(demo.stats());
    }
    headless.shutdown(device);
    return result == sf::Result::Ok;
}

uint64_t trianglesIn(const Run& run) {
    uint64_t total = 0;
    for (const MiniNanite::Stats& stats : run.stats) {
        total += uint64_t{stats.hardwareTriangles} + stats.computeTriangles;
    }
    return total;
}

uint64_t computeTrianglesIn(const Run& run) {
    uint64_t total = 0;
    for (const MiniNanite::Stats& stats : run.stats) total += stats.computeTriangles;
    return total;
}

bool sameImages(const Run& a, const Run& b, const std::string& what) {
    sf::CompareOptions options;
    // GPUs may round an edge differently between APIs, or to our own rasteriser
    options.allowedOver = size_t{kWidth} * kHeight / 500;
    bool ok = true;
    for (size_t i = 0; i < kFrames; ++i) {
        const sf::CompareResult result = compareImages(a.images[i], b.images[i], options);
        std::printf("%s, frame %u: %u pixels are different\n", what.c_str(),
                    static_cast<unsigned>(i), static_cast<unsigned>(result.pixelsOver));
        ok = result.passed && ok;
    }
    return ok;
}

bool check(bool ok, const std::string& what) {
    if (!ok) std::fprintf(stderr, "failed: %s\n", what.c_str());
    return ok;
}

bool testDevice(sf::Device& device, sf::ShaderCompiler& compiler, Run* first) {
    const std::string name = backendName(device.caps().backend);
    Run usual;
    Run everything;
    Run hardware;
    if (!runFrames(device, compiler, {}, &usual) ||
        !runFrames(device, compiler, {"occlusion", "0"}, &everything) ||
        !runFrames(device, compiler, {"computeRaster", "0"}, &hardware)) {
        return check(false, name + " can run the demo");
    }
    bool ok = sameImages(usual, everything, name + " with and without occlusion");
    ok = sameImages(usual, hardware, name + " with and without the compute rasteriser") && ok;
    ok = check(trianglesIn(usual) < trianglesIn(everything), "occlusion draws less") && ok;
    ok = check(trianglesIn(usual) == trianglesIn(hardware), "both rasterisers draw as much") && ok;
    ok = check(computeTrianglesIn(usual) > 0, "some are drawn in compute") && ok;
    ok = check(computeTrianglesIn(usual) < trianglesIn(usual), "some aren't") && ok;
    ok = check(computeTrianglesIn(hardware) == 0, "none are in compute when it's off") && ok;
    std::printf("%s drew %u triangles, and %u without occlusion culling\n", name.c_str(),
                static_cast<unsigned>(trianglesIn(usual)),
                static_cast<unsigned>(trianglesIn(everything)));
    if (sf::hasAny(device.caps().features, sf::Feature::MeshShader)) {
        Run vertices;
        ok = check(runFrames(device, compiler, {"meshShaders", "0"}, &vertices), "it runs") && ok;
        ok = sameImages(usual, vertices, name + " with and without mesh shaders") && ok;
    }
    if (first->images.empty()) {
        *first = std::move(usual);
        return ok;
    }
    return sameImages(*first, usual, name + " and the first API") && ok;
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    int errors = 0;
    bool ok = true;
    int tested = 0;
    Run first;
    sf::ShaderCompiler compiler(argv[1]);
    for (const sf::Backend backend : sf::compiledBackends()) {
        const int errorsBefore = errors;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &errors;
        Created created;
        sf::createDevice(desc, onDevice, &created);
        if (created.device) {
            ok = testDevice(*created.device, compiler, &first) && ok;
            sf::destroyDevice(created.device);
            ++tested;
        } else if (created.result == sf::Result::Unsupported) {
            errors = errorsBefore;
        } else {
            ok = false;
        }
    }
    if (ok && tested == 0) return kSkipped;
    return ok && errors == 0 ? 0 : 1;
}
