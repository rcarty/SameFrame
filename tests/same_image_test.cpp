#include <cstdio>
#include <memory>
#include <vector>

#include "backend.h"
#include "camera_controllers.h"
#include "demo.h"
#include "image/compare.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kWidth = 426;
constexpr uint32_t kHeight = 720;
constexpr int kSkipped = 77;

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

// the grid covers the middle, and the corner is background
bool looksRight(const sf::Image& image) {
    const uint8_t* corner = image.rgba.data();
    const uint8_t* middle = corner + (size_t{kHeight / 2} * kWidth + kWidth / 2) * 4;
    return corner[0] == 13 && corner[2] == 20 && middle[0] + middle[1] + middle[2] > 100;
}

bool compare(const std::vector<sf::Device*>& devices, sf::ShaderCompiler& compiler,
             uint64_t number) {
    DemoFrame frame;
    frame.number = number;
    sf::OrbitController orbit;
    orbit.focus(frame.camera, sf::vec3(0.0f, 0.0f, 0.0f), 8.0f);

    sf::Image first;
    for (sf::Device* device : devices) {
        const std::unique_ptr<Demo> demo = makeDemo({});
        sf::Image image;
        if (renderDemoImage(*device, *demo, compiler, frame, kWidth, kHeight, &image) !=
            sf::Result::Ok) {
            return false;
        }
        const char* name = backendName(device->caps().backend);
        if (!looksRight(image)) {
            std::fprintf(stderr, "%s didn't draw the grid\n", name);
            return false;
        }
        if (first.rgba.empty()) {
            first = image;
            continue;
        }
        // GPUs may round an edge differently between APIs
        sf::CompareOptions options;
        options.allowedOver = kWidth * kHeight / 1000;
        const sf::CompareResult result = compareImages(first, image, options);
        std::printf("frame %u, %s: %u pixels different, %u over the tolerance\n",
                    static_cast<unsigned>(number), name,
                    static_cast<unsigned>(result.pixelsDifferent),
                    static_cast<unsigned>(result.pixelsOver));
        if (!result.passed) return false;
    }
    return true;
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    int errors = 0;
    bool ok = true;
    // every device stays alive at once, as in the app
    std::vector<sf::Device*> devices;
    for (const sf::Backend backend : sf::compiledBackends()) {
        const int errorsBefore = errors;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.log = onLog;
        desc.adapterName = testAdapter();
        desc.logUser = &errors;
        Created created;
        sf::createDevice(desc, onDevice, &created);
        if (created.device) {
            devices.push_back(created.device);
        } else if (created.result == sf::Result::Unsupported) {
            errors = errorsBefore;
        } else {
            ok = false;
        }
    }
    const bool skipped = ok && devices.size() < 2;
    if (!skipped) {
        sf::ShaderCompiler compiler(argv[1]);
        for (const uint64_t number : {0u, 75u, 310u}) ok = ok && compare(devices, compiler, number);
    }
    for (sf::Device* device : devices) sf::destroyDevice(device);
    if (skipped) return kSkipped;
    return ok && errors == 0 ? 0 : 1;
}
