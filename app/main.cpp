#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "backend.h"
#include "camera_controllers.h"
#include "demo.h"
#include "pane.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"
#include "shader_params.h"
#include "ui.h"
#include "window.h"

namespace sf = sameframe;

namespace {

using Panes = std::vector<std::unique_ptr<Pane>>;

constexpr uint32_t kWidth = 1280;
constexpr uint32_t kHeight = 720;

struct Options {
    std::string image;
    std::string adapter;
    DemoOptions demo;
    std::vector<sf::Backend> backends;  // empty means all that work here
    int frames = 0;
};

struct App {
    SDL_Window* window = nullptr;
    sf::OrbitController orbit;
    DemoOptions demo;
    DemoFrame frame;
    ShaderParams params;
    Ui ui;
    bool running = true;
};

bool parseBackends(const std::string& text, std::vector<sf::Backend>* out) {
    out->clear();
    if (text == "all") return true;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = std::min(text.find(',', start), text.size());
        sf::Backend backend = sf::Backend::Vulkan;
        if (!parseBackend(text.substr(start, end - start).c_str(), &backend)) return false;
        out->push_back(backend);
        start = end + 1;
    }
    return true;
}

bool isDemo(const char* name) {
    const sf::Span<const char* const> names = demoNames();
    return std::any_of(names.begin(), names.end(),
                       [&](const char* item) { return std::strcmp(item, name) == 0; });
}

bool parseOptions(int argc, char** argv, Options* out) {
    for (int i = 1; i < argc; i += 2) {
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (value && std::strcmp(argv[i], "--image") == 0) {
            out->image = value;
        } else if (value && std::strcmp(argv[i], "--adapter") == 0) {
            out->adapter = value;
        } else if (value && std::strcmp(argv[i], "--demo") == 0 && isDemo(value)) {
            out->demo.name = value;
        } else if (value && std::strcmp(argv[i], "--scene") == 0) {
            out->demo.scene = value;
        } else if (value && std::strcmp(argv[i], "--backend") == 0 &&
                   parseBackends(value, &out->backends)) {
            continue;
        } else if (value && std::strcmp(argv[i], "--frames") == 0) {
            out->frames = static_cast<int>(std::strtol(value, nullptr, 10));
        } else {
            std::fprintf(stderr,
                         "usage: sameframe [--backend all|vulkan,d3d12,webgpu,metal] "
                         "[--demo name] [--scene file] [--adapter name] "
                         "[--image file.png] [--frames n]\ndemos:");
            for (const char* name : demoNames()) std::fprintf(stderr, " %s", name);
            std::fprintf(stderr, "\n");
            return false;
        }
    }
    return true;
}

bool createPanes(const Options& options, sf::ShaderCompiler& compiler, Panes* out) {
    std::vector<sf::Backend> backends = options.backends;
    if (backends.empty()) {
        const sf::Span<const sf::Backend> compiled = sf::compiledBackends();
        backends.assign(compiled.begin(), compiled.end());
    }
    for (const sf::Backend backend : backends) {
        auto pane = std::make_unique<Pane>(PaneDesc{backend, options.adapter, &compiler});
        const sf::Result result = pane->createDevice();
        if (result == sf::Result::Unsupported && options.backends.empty()) {
            std::fprintf(stderr, "skipping %s, it doesn't work here\n", backendName(backend));
            continue;
        }
        if (result != sf::Result::Ok) return false;
        std::printf("%s on %s\n", backendName(backend), pane->device().caps().adapterName);
        out->push_back(std::move(pane));
    }
    return !out->empty();
}

// out.png becomes out-vulkan.png and so on when there are several
std::string imagePath(const std::string& path, const Pane& pane, bool several) {
    if (!several) return path;
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.rfind('.');
    const bool hasExtension =
        dot != std::string::npos && (slash == std::string::npos || dot > slash);
    const size_t split = hasExtension ? dot : path.size();
    std::string name = backendName(pane.backend());
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return path.substr(0, split) + "-" + name + path.substr(split);
}

bool writeImages(const Panes& panes, const Options& options, const DemoFrame& frame) {
    for (const auto& pane : panes) {
        if (!pane->renderImage(options.demo, frame, kWidth, kHeight,
                               imagePath(options.image, *pane, panes.size() > 1))) {
            return false;
        }
    }
    return true;
}

Rect paneRect(SDL_Window* window, size_t index, size_t count) {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    const size_t left = static_cast<size_t>(width) * index / count;
    const size_t right = static_cast<size_t>(width) * (index + 1) / count;
    return {static_cast<uint32_t>(left), 0, static_cast<uint32_t>(right - left),
            static_cast<uint32_t>(height)};
}

void moveCamera(App& app, const SDL_Event& event) {
    sf::OrbitInput input;
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        int height = 0;
        SDL_GetWindowSize(app.window, nullptr, &height);
        if (height <= 0) return;
        const sf::Vec2 drag =
            sf::vec2(event.motion.xrel, event.motion.yrel) / static_cast<float>(height);
        if ((event.motion.state & SDL_BUTTON_LMASK) != 0) {
            input.rotate = drag;
        } else if ((event.motion.state & (SDL_BUTTON_RMASK | SDL_BUTTON_MMASK)) != 0) {
            input.pan = drag;
        }
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        input.zoom = event.wheel.y;
    }
    app.orbit.update(app.frame.camera, input);
}

void handleEvent(App& app, const SDL_Event& event) {
    if (event.type == SDL_EVENT_QUIT) app.running = false;
    if (app.ui.handleEvent(event)) return;
#if !defined(__EMSCRIPTEN__)
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) app.running = false;
#endif
    moveCamera(app, event);
}

std::string windowTitle(const Panes& panes) {
    std::string title = "SameFrame: ";
    for (size_t i = 0; i < panes.size(); ++i) {
        if (i > 0) title += " | ";
        title += backendName(panes[i]->backend());
    }
    return title;
}

// true if any pane can run it, and the others show why not
bool startDemo(App& app, const Panes& panes, const std::string& name) {
    app.demo.name = name;
    app.orbit = {};
    app.frame = {};
    app.params = {};
    bool started = false;
    for (const auto& pane : panes) {
        if (!pane->setDemo(app.demo)) {
            std::fprintf(stderr, "%s: %s\n", backendName(pane->backend()),
                         pane->messages().c_str());
        } else if (!started) {
            pane->demo()->startCamera(app.orbit, app.frame.camera);
            started = true;
        }
    }
    return started;
}

void drawTimeRow(const char* name, const Panes& panes, double (*time)(const Pane&, const char*)) {
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(name);
    for (const auto& pane : panes) {
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", time(*pane, name));
    }
}

double passTime(const Pane& pane, const char* name) {
    for (const PassTime& pass : pane.gpuTimer().passes()) {
        if (pass.name == name) return pass.milliseconds;
    }
    return 0.0;
}

void drawTimes(const Panes& panes) {
    if (!ImGui::BeginTable("times", static_cast<int>(panes.size()) + 1)) return;
    ImGui::TableSetupColumn("ms per frame");
    for (const auto& pane : panes) ImGui::TableSetupColumn(backendName(pane->backend()));
    ImGui::TableHeadersRow();
    drawTimeRow("CPU", panes, [](const Pane& pane, const char*) { return pane.cpuMilliseconds(); });
    drawTimeRow("GPU", panes,
                [](const Pane& pane, const char*) { return pane.gpuTimer().total(); });
    const std::vector<PassTime>& passes = panes[0]->gpuTimer().passes();
    if (passes.size() > 1) {
        for (const PassTime& pass : passes) drawTimeRow(pass.name.c_str(), panes, passTime);
    }
    ImGui::EndTable();
}

void drawPanel(App& app, const Panes& panes) {
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::Begin("SameFrame", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::BeginCombo("demo", app.demo.name.c_str())) {
        for (const char* name : demoNames()) {
            if (ImGui::Selectable(name, app.demo.name == name)) startDemo(app, panes, name);
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Restart")) app.frame.number = 0;
    drawTimes(panes);
    app.params.drawUi();
    std::string last;
    for (const auto& pane : panes) {
        const std::string messages = pane->messages();
        // a broken shader usually says the same thing for every backend
        if (messages.empty() || messages == last) continue;
        last = messages;
        ImGui::SeparatorText(backendName(pane->backend()));
        ImGui::TextUnformatted(messages.c_str());
    }
    ImGui::End();
}

bool drawPanes(const Panes& panes, const App& app) {
    bool ok = true;
    for (size_t i = 0; i < panes.size(); ++i) {
        const Rect rect = paneRect(app.window, i, panes.size());
        if (rect != panes[i]->rect()) ok = panes[i]->move(rect) && ok;
    }
    for (const auto& pane : panes) ok = ok && pane->draw(app.frame, app.params, app.ui);
    for (const auto& pane : panes) ok = pane->present() && ok;
    return ok;
}

bool runLoop(App& app, const Panes& panes, int frameLimit) {
    for (int drawn = 0; app.running && (frameLimit == 0 || drawn < frameLimit); ++drawn) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) handleEvent(app, event);
        if ((SDL_GetWindowFlags(app.window) & SDL_WINDOW_MINIMIZED) != 0) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }

        for (const auto& pane : panes) pane->updateShaders();
        for (const auto& pane : panes) {
            if (pane->programs().count == 0) continue;
            app.params.reset(pane->programs());
            break;
        }
        app.ui.beginFrame();
        drawPanel(app, panes);
        app.ui.endFrame();
        if (!drawPanes(panes, app)) return false;
        ++app.frame.number;
        waitForBrowser();
    }
    return true;
}

bool openPanes(SDL_Window* window, const Panes& panes) {
    const bool child = panes.size() > 1;
    for (size_t i = 0; i < panes.size(); ++i) {
        if (panes[i]->openWindow(window, paneRect(window, i, panes.size()), child)) continue;
        std::fprintf(stderr, "can't open a pane for %s\n", backendName(panes[i]->backend()));
        return false;
    }
    return true;
}

}

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, &options)) return 2;

    App app;
    app.demo = options.demo;

    sf::ShaderCompiler compiler(SAMEFRAME_SHADER_DIR);
    Panes panes;
    bool ok = createPanes(options, compiler, &panes);
    if (ok && !options.image.empty()) {
        makeDemo(options.demo)->startCamera(app.orbit, app.frame.camera);
        ok = writeImages(panes, options, app.frame);
    } else if (ok) {
        // Wayland has no child windows, so side by side goes through XWayland
        if (panes.size() > 1) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "windows,x11");
        if (SDL_Init(SDL_INIT_VIDEO)) {
            app.window = SDL_CreateWindow(
                windowTitle(panes).c_str(), static_cast<int>(kWidth), static_cast<int>(kHeight),
                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FILL_DOCUMENT);
        }
        if (app.window) {
            SDL_SetWindowMinimumSize(app.window, 320, 180);
            ok = openPanes(app.window, panes) && startDemo(app, panes, options.demo.name) &&
                 app.ui.init(app.window) && runLoop(app, panes, options.frames);
        } else {
            std::fprintf(stderr, "can't open a window: %s\n", SDL_GetError());
            ok = false;
        }
    }
    for (const auto& pane : panes) {
        pane->close();
        ok = ok && !pane->sawError();
    }
    app.ui.shutdown();
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return ok ? 0 : 1;
}
