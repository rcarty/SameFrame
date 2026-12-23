#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "backend.h"
#include "camera_controllers.h"
#include "demo.h"
#include "files.h"
#include "gltf_scene.h"
#include "image/compare.h"
#include "scene_files.h"
#include "shadow_cascades.h"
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

bool testSceneMenu(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path folder = "gltf_test_scenes";
    const std::string inside = (folder / "house" / "House.GLB").string();
    fs::remove_all(folder, error);
    bool ok = check(findScenes(folder.string()).size() == 1, "no scenes folder");
    fs::create_directories(folder / "house" / "deeper", error);
    fs::copy_file(path, inside, error);
    fs::copy_file(path, folder / "Boat.glb", error);
    fs::copy_file(path, folder / "house" / "deeper" / "Hidden.glb", error);
    fs::copy_file(path, folder / "notes.txt", error);
    const std::vector<SceneFile> scenes = findScenes(folder.string());
    ok = check(scenes.size() == 3 && scenes[0].path.empty() && scenes[1].name == "Boat" &&
                   scenes[2].name == "House",
               "the scene menu") &&
         ok;
    ok = check(isSameScene(inside, fs::absolute(inside, error).string()) &&
                   !isSameScene(inside, scenes[1].path) && !isSameScene("", inside),
               "the same scene") &&
         ok;
    DemoOptions options;
    options.name = "gltf";
    ok = check(options.label() == "gltf", "label") && ok;
    options.scene = inside;
    ok = check(options.label() == "gltf-House", "label with a scene") && ok;
    fs::remove_all(folder, error);
    for (const DemoInfo& demo : demoInfos()) {
        ok = check(std::string(demoTitle(demo.name)) == demo.title, "demo title") && ok;
    }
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

// two spots on one grey square of the floor, and a cube shades the first
bool hasShadow(const sf::Image& image) {
    const auto brightness = [&](uint32_t x, uint32_t y) {
        const uint8_t* pixel = image.rgba.data() + (size_t{y} * kWidth + x) * 4;
        return pixel[0] + pixel[1] + pixel[2];
    };
    return brightness(311, 246) * 4 < brightness(307, 253) * 3;
}

bool testCascades() {
    const SceneSphere scene{sf::vec3(3.0f, 2.0f, -1.0f), 20.0f};
    const sf::Vec3 light = sf::normalize(sf::vec3(0.4f, 0.8f, 0.3f));
    sf::Camera camera;
    camera.position = sf::vec3(-6.0f, 3.0f, 8.0f);
    constexpr float kAspect = 16.0f / 9.0f;
    const auto cascades = fitCascades(camera, kAspect, light, scene);
    bool ok = check(cascades[0].texel < cascades[1].texel && cascades[1].texel < cascades[2].texel,
                    "near shadows are sharpest");

    const auto project = [](const Cascade& cascade, sf::Vec3 point) {
        return HMM_MulM4V4(cascade.clipFromWorld, sf::vec4(point, 1.0f));
    };
    const float up = std::tan(camera.fovY * 0.5f);
    for (int i = 0; i < 21 * 21 * 40; ++i) {
        const float x = static_cast<float>(i % 21) / 10.0f - 1.0f;
        const int row = i / 21 % 21;
        const int depth = i / 441 + 1;
        const float y = static_cast<float>(row) / 10.0f - 1.0f;
        const sf::Vec3 ray =
            camera.forward() + camera.right() * (x * up * kAspect) + camera.up() * (y * up);
        const sf::Vec3 point = camera.position + ray * static_cast<float>(depth);
        if (sf::length(point - scene.center) > scene.radius) continue;
        const sf::Vec4 clip = project(cascades[2], point);
        if (!check(std::abs(clip.X) < 1.0f && std::abs(clip.Y) < 1.0f && clip.Z > -0.001f &&
                       clip.Z < 1.001f,
                   "the last cascade covers all that's visible")) {
            return false;
        }
    }
    const float behind = project(cascades[0], scene.center).Z;
    ok = check(project(cascades[0], scene.center + light).Z > behind, "nearer the light is more") &&
         ok;

    camera.position = camera.position + sf::vec3(0.013f, 0.007f, -0.011f);
    const auto moved = fitCascades(camera, kAspect, light, scene);
    for (size_t i = 0; i < kCascades; ++i) {
        const float step =
            (project(moved[i], scene.center).X - project(cascades[i], scene.center).X) *
            static_cast<float>(kShadowSize) * 0.5f;
        ok = check(std::abs(step - std::round(step)) < 0.05f, "moves by whole texels") && ok;
    }
    return ok;
}

// a demo with rayShadows ticked
class WithRays : public Demo {
public:
    explicit WithRays(std::unique_ptr<Demo> demo) : demo_(std::move(demo)) {}

    sf::Span<const char* const> shaders() const override { return demo_->shaders(); }
    sf::Result init(sf::Device& device) override { return demo_->init(device); }
    sf::Result setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                          sf::Format format) override {
        for (const sf::ShaderParam& param : programs[0].params) {
            if (param.name == "rayShadows") offset_ = param.offset;
        }
        return demo_->setShaders(device, programs, format);
    }
    sf::Result resize(sf::Device& device, uint32_t width, uint32_t height) override {
        return demo_->resize(device, width, height);
    }
    void shutdown(sf::Device& device) override { demo_->shutdown(device); }
    void record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) override {
        std::vector<std::vector<uint8_t>> params(target.params.begin(), target.params.end());
        const uint32_t on = 1;
        std::memcpy(&params[0][offset_], &on, sizeof(on));
        DemoTarget changed = target;
        changed.params = {params.data(), params.size()};
        demo_->record(cmd, frame, changed);
    }

private:
    std::unique_ptr<Demo> demo_;
    uint32_t offset_ = 0;
};

// only the edges of shadows may differ between the two ways to make them
bool testRays(sf::Device& device, sf::ShaderCompiler& compiler, const DemoOptions& options,
              const DemoFrame& frame, const sf::Image& mapped) {
    WithRays demo(makeDemo(options));
    sf::Image traced;
    if (!check(renderDemoImage(device, demo, compiler, frame, kWidth, kHeight, &traced) ==
                       sf::Result::Ok &&
                   hasShadow(traced),
               "ray-traced shadows")) {
        return false;
    }
    sf::CompareOptions compare;
    compare.tolerance = 24;
    const sf::CompareResult difference = compareImages(mapped, traced, compare);
    std::printf("  rays: %u pixels different, %u by a lot\n",
                static_cast<unsigned>(difference.pixelsDifferent),
                static_cast<unsigned>(difference.pixelsOver));
    return check(difference.pixelsDifferent > 0, "rays change the picture") &&
           check(difference.pixelsOver < kWidth * kHeight / 50, "rays match the shadow maps");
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
        const bool rays = sf::hasAny(created.device->caps().features, sf::Feature::RayQuery) &&
                          sf::hasAny(created.device->caps().features, sf::Feature::Bindless);
        if (result == sf::Result::Ok && rays) {
            ok = testRays(*created.device, compiler, options, frame, image) && ok;
        }
        sf::destroyDevice(created.device);
        const char* name = backendName(backend);
        if (!check(result == sf::Result::Ok && errors == 0 && hasShadow(image), name)) {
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
    ok = testSceneMenu(argv[2]) && ok;
    ok = testCascades() && ok;
    ok = testDrawing(argv[1], argv[2]) && ok;
    return ok ? 0 : 1;
}
