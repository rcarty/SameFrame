#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "backend.h"
#include "camera_controllers.h"
#include "demo.h"
#include "files.h"
#include "gltf_scene.h"
#include "image/compare.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kWidth = 640;
constexpr uint32_t kHeight = 360;

bool check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "failed: %s\n", what);
    return ok;
}

bool writeFile(const char* path, const uint8_t* data, size_t size) {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return file.good();
}

bool testLoader(const std::string& path) {
    Scene scene;
    std::string messages;
    if (!check(loadGltf(path, &scene, &messages) && messages.empty(), "loads without warnings")) {
        std::fprintf(stderr, "%s", messages.c_str());
        return false;
    }
    bool ok = check(scene.draws.size() == 17 && scene.meshes.size() == 16, "draws and meshes");
    // one more than the file has, for the default
    ok = check(scene.materials.size() == 17 && scene.samplers.size() == 3, "materials") && ok;
    ok = check(scene.samplers[2].magFilter == sf::Filter::Nearest, "sampler filter") && ok;
    ok = check(scene.images.size() == 4 && scene.images[0].mipCount == 7, "images and mips") && ok;
    ok = check(scene.images[0].srgb && !scene.images[1].srgb, "only colours are sRGB") && ok;
    // half 200 and half 110, averaged as light and not as bytes
    const std::vector<uint8_t>& checker = scene.images[0].pixels;
    ok = check(std::abs(checker[checker.size() - 4] - 163) <= 1, "smallest mip") && ok;
    ok = check(std::abs(scene.boundsMin.X + 4.0f) < 0.001f, "bounds") && ok;
    for (const SceneVertex& vertex : scene.vertices) {
        const float* n = vertex.normal;
        const float length = sf::length(sf::vec3(n[0], n[1], n[2]));
        if (!check(std::abs(length - 1.0f) < 0.01f, "normals have length 1")) return false;
    }
    return ok;
}

bool testBrokenFiles(const std::string& path) {
    constexpr const char* kBroken = "gltf_test_broken.glb";
    Scene scene;
    std::string messages;
    bool ok = check(!loadGltf("missing.glb", &scene, &messages) && !messages.empty(),
                    "a missing file is reported");
    std::vector<uint8_t> file;
    if (!readFile(path, &file)) return false;
    for (const size_t size : {size_t{0}, size_t{10}, size_t{500}, file.size() / 2}) {
        ok = check(writeFile(kBroken, file.data(), size), "write a test file") && ok;
        ok = check(!loadGltf(kBroken, &scene, &messages) && !messages.empty(),
                   "a file that's cut short is reported") &&
             ok;
    }
    std::remove(kBroken);
    return ok;
}

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

// the background shows in the corner, and most of the middle row is covered
bool looksRight(const sf::Image& image) {
    const auto isBackground = [&](uint32_t x, uint32_t y) {
        const uint8_t* pixel = image.rgba.data() + (size_t{y} * kWidth + x) * 4;
        return pixel[0] == 13 && pixel[1] == 13 && pixel[2] == 20;
    };
    uint32_t covered = 0;
    for (uint32_t x = 0; x < kWidth; ++x) covered += isBackground(x, kHeight * 5 / 8) ? 0 : 1;
    return isBackground(0, 0) && covered > kWidth / 3;
}

bool testDrawing(const std::string& shaders, const std::string& path) {
    sf::ShaderCompiler compiler(shaders);
    sf::Image first;
    bool ok = true;
    for (const sf::Backend backend : sf::compiledBackends()) {
        int errors = 0;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.log = onLog;
        desc.adapterName = testAdapter();
        desc.logUser = &errors;
        Created created;
        sf::createDevice(desc, onDevice, &created);
        if (created.result == sf::Result::Unsupported) continue;
        if (!check(created.device != nullptr, "create a device")) return false;

        DemoOptions options;
        options.name = "gltf";
        options.scene = path;
        const std::unique_ptr<Demo> demo = makeDemo(options);
        sf::OrbitController orbit;
        DemoFrame frame;
        demo->startCamera(orbit, frame.camera);
        sf::Image image;
        const sf::Result result =
            renderDemoImage(*created.device, *demo, compiler, frame, kWidth, kHeight, &image);
        sf::destroyDevice(created.device);
        const char* name = backendName(backend);
        if (!check(result == sf::Result::Ok && errors == 0 && looksRight(image), name)) {
            ok = false;
            continue;
        }
        if (first.rgba.empty()) first = image;
        sf::CompareOptions compare;
        compare.allowedOver = kWidth * kHeight / 1000;
        const sf::CompareResult difference = compareImages(first, image, compare);
        std::printf("%s: %u pixels different, %u over the tolerance\n", name,
                    static_cast<unsigned>(difference.pixelsDifferent),
                    static_cast<unsigned>(difference.pixelsOver));
        ok = check(difference.passed, "same picture as the first backend") && ok;
    }
    return ok;
}

}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    bool ok = testLoader(argv[2]);
    ok = testBrokenFiles(argv[2]) && ok;
    ok = testDrawing(argv[1], argv[2]) && ok;
    return ok ? 0 : 1;
}
