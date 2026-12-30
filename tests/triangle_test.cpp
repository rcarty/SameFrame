#include "triangle.h"

#include <cstdio>
#include <cstdlib>

#include "backend.h"
#include "test_device.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kSize = 200;
constexpr int kSkipped = 77;

bool near(const sf::Image& image, uint32_t x, uint32_t y, int r, int g, int b) {
    constexpr int kTolerance = 12;
    const uint8_t* pixel = image.rgba.data() + (size_t{y} * image.width + x) * 4;
    const bool ok = std::abs(pixel[0] - r) <= kTolerance && std::abs(pixel[1] - g) <= kTolerance &&
                    std::abs(pixel[2] - b) <= kTolerance && pixel[3] == 255;
    if (!ok) {
        std::fprintf(stderr, "pixel %u,%u is %d %d %d %d, expected %d %d %d\n", x, y, pixel[0],
                     pixel[1], pixel[2], pixel[3], r, g, b);
    }
    return ok;
}

}

int main(int argc, char** argv) {
    sf::Backend backend = sf::Backend::Vulkan;
    if (argc != 3 || !parseBackend(argv[2], &backend)) return 2;
    int errors = 0;
    const CreatedDevice created = createTestDevice(backend, countErrors, &errors);
    if (created.result == sf::Result::Unsupported) return kSkipped;
    if (!created.device) return 1;
    std::printf("%s on %s\n", backendName(backend), created.device->caps().adapterName);

    sf::ShaderCompiler compiler(argv[1]);
    bool ok = true;
    // more frames than are in flight, so slots get reused
    for (int run = 0; run < 5; ++run) {
        sf::Image image;
        Triangle triangle;
        if (renderDemoImage(*created.device, triangle, compiler, {}, kSize, kSize, &image) !=
            sf::Result::Ok) {
            ok = false;
            break;
        }
        ok = near(image, 2, 2, 13, 13, 20) && ok;
        ok = near(image, kSize / 2, 45, 242, 6, 6) && ok;
        ok = near(image, 46, 156, 4, 242, 10) && ok;
        ok = near(image, 153, 156, 4, 10, 242) && ok;
        ok = near(image, kSize / 2, 120, 85, 85, 85) && ok;
    }
    sf::destroyDevice(created.device);
    return ok && errors == 0 ? 0 : 1;
}
