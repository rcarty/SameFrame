#include "mpm.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

#include "backend.h"
#include "demo.h"
#include "gpu_sort/sort_harness.h"
#include "headless.h"
#include "image/compare.h"
#include "shader_params.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kSurfaceCount = 1000;
constexpr uint32_t kSize = 256;
constexpr const char* kMaterials[] = {"jelly", "sand", "snow", "liquid"};
constexpr float kFloor = 3.0f;

// matches Particle in mpm_common.slang
struct Particle {
    float position[3];
    float mass;
    float velocity[3];
    float volume;
    float rest[40];
};
static_assert(sizeof(Particle) == 192, "must match the shader");

using Particles = std::vector<Particle>;

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

// a demo with somewhere to draw, so each test can pick its frames and material
class Runner {
public:
    explicit Runner(sf::Device& device) : device_(device) {}
    ~Runner() {
        device_.waitIdle();
        demo_.shutdown(device_);
        device_.destroy(view_);
        device_.destroy(texture_);
    }
    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;

    bool init(sf::ShaderCompiler& compiler, int32_t material) {
        std::vector<sf::ShaderProgram> programs;
        for (const char* name : demo_.shaders()) {
            sf::ShaderProgram program;
            std::string messages;
            if (!compiler.compile(device_.caps().backend, name, &program, &messages)) {
                std::fprintf(stderr, "%s", messages.c_str());
                return false;
            }
            params_.push_back(ShaderParams().pack(program));
            for (const sf::ShaderParam& param : program.params) {
                if (param.name != "material") continue;
                std::memcpy(&params_.back()[param.offset], &material, sizeof(material));
            }
            programs.push_back(std::move(program));
        }
        sf::TextureDesc desc;
        desc.name = "mpm test target";
        desc.format = sf::Format::RGBA8Unorm;
        desc.size = {kSize, kSize, 1};
        desc.usage = sf::TextureUsage::RenderTarget;
        if (device_.createTexture(desc, &texture_) != sf::Result::Ok) return false;
        sf::TextureViewDesc viewDesc;
        viewDesc.texture = texture_;
        return device_.createTextureView(viewDesc, &view_) == sf::Result::Ok &&
               demo_.init(device_) == sf::Result::Ok &&
               demo_.setShaders(device_, {programs.data(), programs.size()}, desc.format) ==
                   sf::Result::Ok &&
               demo_.resize(device_, kSize, kSize) == sf::Result::Ok;
    }

    // empty if it failed
    Particles at(uint64_t number) {
        if (!draw(number)) return {};
        std::vector<uint32_t> words;
        Particles particles(demo_.particleCount());
        const size_t bytes = particles.size() * sizeof(Particle);
        if (download(device_, demo_.particles(), sf::Access::ComputeRead | sf::Access::GraphicsRead,
                     bytes / 4, &words) != sf::Result::Ok) {
            return {};
        }
        std::memcpy(particles.data(), words.data(), bytes);
        return particles;
    }

private:
    bool draw(uint64_t number) {
        if (device_.beginFrame() != sf::Result::Ok) return false;
        sf::Result result = sf::Result::OutOfMemory;
        if (sf::CommandList* cmd = device_.beginCommands("mpm test")) {
            GpuTimer noTimer;
            DemoFrame frame;
            frame.number = number;
            DemoTarget target;
            target.texture = texture_;
            target.view = view_;
            target.width = kSize;
            target.height = kSize;
            target.params = {params_.data(), params_.size()};
            target.timer = &noTimer;
            demo_.record(*cmd, frame, target);
            sf::CommandList* const lists[] = {cmd};
            result = device_.submit(lists);
        }
        device_.endFrame();
        return result == sf::Result::Ok;
    }

    sf::Device& device_;
    Mpm demo_{kSurfaceCount};
    std::vector<std::vector<uint8_t>> params_;
    sf::TextureHandle texture_;
    sf::TextureViewHandle view_;
};

float furthest(const Particles& a, const Particles& b) {
    float most = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        for (int k = 0; k < 3; ++k) {
            most = std::max(most, std::abs(a[i].position[k] - b[i].position[k]));
        }
    }
    return most;
}

struct Bounds {
    float low = 64.0f;
    float high = 0.0f;
    bool valid = true;
};

Bounds heightBounds(const Particles& particles) {
    Bounds bounds;
    for (const Particle& particle : particles) {
        for (const float value : particle.position) {
            bounds.valid = bounds.valid && value >= 1.0f && value <= 62.0f;
        }
        bounds.low = std::min(bounds.low, particle.position[1]);
        bounds.high = std::max(bounds.high, particle.position[1]);
    }
    return bounds;
}

bool check(bool passed, const char* backend, const char* material, const char* what) {
    if (!passed) std::fprintf(stderr, "%s, %s: %s\n", backend, material, what);
    return passed;
}

// drops one material, then compares it with the first backend just after it lands
bool testMaterial(sf::Device& device, sf::ShaderCompiler& compiler, int32_t material,
                  Particles* first) {
    const char* backend = backendName(device.caps().backend);
    const char* name = kMaterials[material];
    Runner runner(device);
    if (!check(runner.init(compiler, material), backend, name, "couldn't start")) return false;
    const Particles start = runner.at(0);
    const Particles falling = runner.at(10);
    const Particles landing = runner.at(45);
    const Particles landed = runner.at(70);
    runner.at(3);
    const Particles restarted = runner.at(10);
    if (!check(!start.empty() && !falling.empty() && !landing.empty() && !landed.empty() &&
                   !restarted.empty(),
               backend, name, "couldn't run")) {
        return false;
    }
    if (first->empty()) *first = landing;

    const Bounds before = heightBounds(start);
    const Bounds after = heightBounds(landed);
    const float difference = furthest(landing, *first);
    std::printf("%s, %s: top %.2f to %.2f, bottom %.2f to %.2f, %.6f cells from the first\n",
                backend, name, before.high, after.high, before.low, after.low, difference);
    bool ok = check(before.valid && after.valid, backend, name, "particles left the grid");
    ok = check(furthest(falling, restarted) < 0.001f, backend, name, "restarting changed it") && ok;
    ok = check(difference < 0.05f, backend, name, "differs from the first backend") && ok;
    ok = check(before.low > kFloor + 5.0f && after.low < kFloor + 1.0f, backend, name,
               "didn't land on the floor") &&
         ok;
    return ok;
}

// the background is dark and the marble is pale
bool showsKnot(const sf::Image& image) {
    size_t pale = 0;
    for (size_t i = 0; i < image.rgba.size(); i += 4) pale += image.rgba[i] > 100 ? 1 : 0;
    return pale > size_t{kSize} * kSize / 50;
}

bool comparePicture(const sf::Image& first, const sf::Image& image, const char* backend,
                    uint64_t number, bool splats) {
    // balls have a lot of edges
    sf::CompareOptions options;
    options.allowedOver = kSize * kSize / 200;
    const sf::CompareResult compared = compareImages(first, image, options);
    std::printf("frame %u, %s, %s: %u pixels different, %u over the tolerance\n",
                static_cast<unsigned>(number), splats ? "splats" : "balls", backend,
                static_cast<unsigned>(compared.pixelsDifferent),
                static_cast<unsigned>(compared.pixelsOver));
    return compared.passed;
}

// draws a few frames of one run, and compares them with the first backend's
bool testPictures(sf::Device& device, sf::ShaderCompiler& compiler, std::vector<sf::Image>* first) {
    constexpr uint64_t kFrames[] = {0, 5, 20};
    const char* backend = backendName(device.caps().backend);
    Mpm demo(kSurfaceCount);
    HeadlessDemo headless;
    const bool started = headless.init(device, demo, compiler, kSize, kSize) == sf::Result::Ok;
    bool ok = check(started, backend, "pictures", "couldn't start");
    for (size_t i = 0; ok && i < std::size(kFrames); ++i) {
        const bool splats = kFrames[i] != 5;
        ShaderParams params;
        params.set("splats", splats ? "1" : "0");
        DemoFrame frame;
        frame.number = kFrames[i];
        sf::OrbitController orbit;
        demo.startCamera(orbit, frame.camera);
        sf::Image image;
        const sf::Result result = headless.drawImage(device, frame, params, &image);
        ok = check(result == sf::Result::Ok && showsKnot(image), backend, "pictures",
                   "didn't draw the knot");
        if (first->size() == i) first->push_back(image);
        ok = ok && comparePicture((*first)[i], image, backend, kFrames[i], splats);
    }
    headless.shutdown(device);
    return ok;
}

}

int main(int argc, char** argv) {
    int32_t material = 0;
    while (argc == 3 && material < 4 && std::strcmp(argv[2], kMaterials[material]) != 0) ++material;
    if (argc != 3 || material == 4) {
        std::fprintf(stderr, "usage: mpm_test <shader folder> jelly|sand|snow|liquid\n");
        return 2;
    }
    int errors = 0;
    bool ok = true;
    std::vector<sf::Device*> devices;
    for (const sf::Backend backend : sf::compiledBackends()) {
        const int errorsBefore = errors;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.log = onLog;
        desc.adapterName = testAdapter();
        desc.logUser = &errors;
        sf::Result result = sf::Result::NotReady;
        if (sf::Device* device = createDeviceNow(desc, &result)) {
            devices.push_back(device);
        } else if (result == sf::Result::Unsupported) {
            errors = errorsBefore;
        } else {
            ok = false;
        }
    }
    const bool skipped = ok && devices.empty();
    sf::ShaderCompiler compiler(argv[1]);
    Particles first;
    for (sf::Device* device : devices) {
        ok = testMaterial(*device, compiler, material, &first) && ok;
    }
    // the picture is drawn the same way for them all, so one is enough
    std::vector<sf::Image> pictures;
    for (sf::Device* device : devices) {
        ok = ok && (material != 0 || testPictures(*device, compiler, &pictures));
    }
    for (sf::Device* device : devices) sf::destroyDevice(device);
    if (skipped) return kSkipped;
    return ok && errors == 0 ? 0 : 1;
}
