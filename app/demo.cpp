#include "demo.h"

#include <filesystem>

#include "cube.h"
#include "gltf_demo.h"
#include "gpu_driven.h"
#include "headless.h"
#include "mini_nanite.h"
#include "mpm.h"
#include "ocean.h"
#include "scene_files.h"
#include "triangle.h"
#include "user_shader.h"

namespace sf = sameframe;

namespace {

constexpr DemoInfo kDemos[] = {{"triangle", "Triangle"},
                               {"cube", "Spinning cubes"},
                               {"gltf", "glTF scenes"},
                               {"gpu_driven", "Million rocks"},
                               {"mini_nanite", "Mini Nanite"},
                               {"mpm", "Jelly, sand and snow"},
                               {"ocean", "Ocean"},
                               {"shader", "Your own shader"}};

}

std::string DemoOptions::label() const {
    if (name == "gltf" && !scene.empty()) return name + "-" + sceneName(scene);
    if (name != "shader") return name;
    if (shader.empty()) return "example";
    return std::filesystem::path(shader).stem().string();
}

void Demo::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    sf::lookAt(camera, sf::vec3(0.0f, -0.4f, -1.0f));
    orbit.focus(camera, sf::vec3(0.0f, 0.0f, 0.0f), 8.0f);
}

sf::Result Demo::init(sf::Device& /*device*/) { return sf::Result::Ok; }

sf::Result Demo::resize(sf::Device& /*device*/, uint32_t /*width*/, uint32_t /*height*/) {
    return sf::Result::Ok;
}

sf::Span<const DemoInfo> demoInfos() { return kDemos; }

const char* demoTitle(const std::string& name) {
    for (const DemoInfo& demo : kDemos) {
        if (name == demo.name) return demo.title;
    }
    return "";
}

std::unique_ptr<Demo> makeDemo(const DemoOptions& options) {
    if (options.name == "cube") return std::make_unique<Cube>();
    if (options.name == "gpu_driven") return std::make_unique<GpuDriven>();
    if (options.name == "mini_nanite") return std::make_unique<MiniNanite>();
    if (options.name == "mpm") return std::make_unique<Mpm>();
    if (options.name == "ocean") return std::make_unique<Ocean>();
    if (options.name == "shader") return std::make_unique<UserShader>(options.shader);
    if (options.name == "triangle") return std::make_unique<Triangle>();
    if (options.name == "gltf") return std::make_unique<GltfDemo>(options.scene);
    return nullptr;
}

sf::Result renderDemoImage(sf::Device& device, Demo& demo, sf::ShaderCompiler& compiler,
                           const DemoFrame& frame, uint32_t width, uint32_t height,
                           sf::Image* out) {
    HeadlessDemo headless;
    sf::Result result = headless.init(device, demo, compiler, width, height);
    if (result == sf::Result::Ok) result = headless.drawImage(device, frame, {}, out);
    headless.shutdown(device);
    return result;
}
