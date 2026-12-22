#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "backend.h"
#include "sameframe/rhi.h"
#include "triangle.h"
#include "window.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kWidth = 1280;
constexpr uint32_t kHeight = 720;

struct Options {
    std::string image;
    std::string adapter;
    sf::Backend backend = sf::Backend::Vulkan;
    int frames = 0;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    constexpr const char* kNames[] = {"info", "warning", "error"};
    std::fprintf(stderr, "%s: %s\n", kNames[static_cast<size_t>(level)], message);
    if (level == sf::LogLevel::Error) *static_cast<bool*>(user) = true;
}

void onDevice(sf::Result /*result*/, sf::Device* device, void* user) {
    *static_cast<sf::Device**>(user) = device;
}

bool parseOptions(int argc, char** argv, Options* out) {
    for (int i = 1; i < argc; i += 2) {
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (value && std::strcmp(argv[i], "--image") == 0) {
            out->image = value;
        } else if (value && std::strcmp(argv[i], "--adapter") == 0) {
            out->adapter = value;
        } else if (value && std::strcmp(argv[i], "--backend") == 0 &&
                   parseBackend(value, &out->backend)) {
            continue;
        } else if (value && std::strcmp(argv[i], "--frames") == 0) {
            out->frames = static_cast<int>(std::strtol(value, nullptr, 10));
        } else {
            std::fprintf(stderr,
                         "usage: sameframe [--backend vulkan|d3d12|webgpu|metal] [--adapter name] "
                         "[--image file.png] [--frames n]\n");
            return false;
        }
    }
    return true;
}

std::string shaderDirectory() {
    const char* base = SDL_GetBasePath();
    return std::string(base ? base : "") + "shaders";
}

bool writeImage(sf::Device& device, const std::string& path) {
    sf::Image image;
    if (renderTriangleImage(device, shaderDirectory(), kWidth, kHeight, &image) != sf::Result::Ok) {
        return false;
    }
    std::string error;
    if (sf::savePng(path.c_str(), image, &error)) return true;
    std::fprintf(stderr, "can't write %s: %s\n", path.c_str(), error.c_str());
    return false;
}

sf::Result drawFrame(sf::Device& device, sf::SurfaceHandle surface, const Triangle& triangle) {
    const sf::Result begun = device.beginFrame();
    if (begun != sf::Result::Ok) return begun;
    sf::SurfaceImage image;
    sf::Result result = device.acquire(surface, &image);
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("window");
        if (cmd) {
            triangle.record(*cmd, image.texture, image.view);
            sf::TextureBarrier toPresent[1];
            toPresent[0].texture = image.texture;
            toPresent[0].before = sf::Access::ColorTarget;
            toPresent[0].after = sf::Access::Present;
            cmd->barrier({}, toPresent);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
            if (result == sf::Result::Ok) result = device.present(surface);
        } else {
            result = sf::Result::OutOfMemory;
        }
    }
    device.endFrame();
    return result;
}

bool runWindow(sf::Device& device, int frameLimit) {
    SDL_Window* window =
        SDL_CreateWindow("SameFrame", static_cast<int>(kWidth), static_cast<int>(kHeight),
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        std::fprintf(stderr, "can't open a window: %s\n", SDL_GetError());
        return false;
    }
    const std::string title = std::string("SameFrame: ") + backendName(device.caps().backend) +
                              " on " + device.caps().adapterName;
    SDL_SetWindowTitle(window, title.c_str());

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    sf::SurfaceDesc desc;
    desc.width = static_cast<uint32_t>(width);
    desc.height = static_cast<uint32_t>(height);
    sf::SurfaceHandle surface;
    Triangle triangle;
    bool ok = nativeWindow(window, &desc.window) &&
              device.createSurface(desc, &surface) == sf::Result::Ok;

    sf::Format format = sf::Format::Unknown;
    bool running = ok;
    for (int frame = 0; running && (frameLimit == 0 || frame < frameLimit); ++frame) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) running = false;
        }
        if (format != device.surfaceFormat(surface)) {
            format = device.surfaceFormat(surface);
            triangle.shutdown(device);
            ok = triangle.init(device, shaderDirectory(), format) == sf::Result::Ok;
            if (!ok) break;
        }
        int newWidth = 0;
        int newHeight = 0;
        SDL_GetWindowSizeInPixels(window, &newWidth, &newHeight);
        if (newWidth != width || newHeight != height) {
            width = newWidth;
            height = newHeight;
            device.resizeSurface(surface, static_cast<uint32_t>(width),
                                 static_cast<uint32_t>(height));
        }
        if ((SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }
        sf::Result result = drawFrame(device, surface, triangle);
        // restoring a minimised window needs this even though its size is the same
        if (result == sf::Result::SurfaceOutdated) {
            result = device.resizeSurface(surface, static_cast<uint32_t>(width),
                                          static_cast<uint32_t>(height));
        }
        ok = result == sf::Result::Ok || result == sf::Result::NotReady;
        running = running && ok;
    }

    triangle.shutdown(device);
    device.destroy(surface);
    SDL_DestroyWindow(window);
    return ok;
}

}

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, &options)) return 2;
    const bool headless = !options.image.empty();
    if (!headless && !SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "can't start SDL: %s\n", SDL_GetError());
        return 1;
    }

    bool sawError = false;
    sf::DeviceDesc desc;
    desc.backend = options.backend;
    desc.adapterName = options.adapter.c_str();
    desc.log = onLog;
    desc.logUser = &sawError;
    sf::Device* device = nullptr;
    sf::createDevice(desc, onDevice, reinterpret_cast<void*>(&device));
    bool ok = device != nullptr;
    if (ok) {
        std::printf("%s on %s\n", backendName(device->caps().backend), device->caps().adapterName);
        ok = headless ? writeImage(*device, options.image) : runWindow(*device, options.frames);
    }
    sf::destroyDevice(device);
    SDL_Quit();
    return ok && !sawError ? 0 : 1;
}
