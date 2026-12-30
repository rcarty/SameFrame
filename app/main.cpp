#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "app.h"
#include "backend.h"
#include "camera_controllers.h"
#include "camera_preset.h"
#include "data_files.h"
#include "demo.h"
#include "difference.h"
#include "headless.h"
#include "image/compare.h"
#include "layout.h"
#include "options.h"
#include "pane.h"
#include "panel.h"
#if !defined(__EMSCRIPTEN__)
#include "report.h"
#endif
#include "sameframe/rhi.h"
#include "scene_files.h"
#include "shader/shader_compiler.h"
#include "shader_check.h"
#include "timing.h"
#include "window.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kTimedFrames = 200;
// looking at the files takes a while, so not on every frame
constexpr std::chrono::milliseconds kShaderCheckEvery{250};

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

std::string withoutExtension(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.rfind('.');
    const bool hasExtension =
        dot != std::string::npos && (slash == std::string::npos || dot > slash);
    return hasExtension ? path.substr(0, dot) : path;
}

// out.png becomes out-vulkan.png and so on when there are several
std::string imagePath(const std::string& path, const Pane& pane, bool several) {
    if (!several) return path;
    std::string name = backendName(pane.backend());
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string start = withoutExtension(path);
    return start + "-" + name + path.substr(start.size());
}

bool saveImage(const std::string& path, const sf::Image& image) {
    std::string error;
    if (sf::savePng(path.c_str(), image, &error)) return true;
    std::fprintf(stderr, "can't write %s: %s\n", path.c_str(), error.c_str());
    return false;
}

// the camera is the demo's own unless there's a saved one
bool startCamera(const Options& options, const Demo& demo, App& app) {
    demo.startCamera(app.orbit, app.frame.camera);
    if (options.camera.empty()) return true;
    sf::CameraPreset preset;
    if (!sf::loadPreset(options.camera, preset)) {
        std::fprintf(stderr, "can't read a camera from %s\n", options.camera.c_str());
        return false;
    }
    app.frame.camera = preset.camera;
    app.orbit.distance = preset.orbitDistance;
    return true;
}

bool drawImage(const Options& options, sf::ShaderCompiler& compiler, App& app, sf::Device& device,
               sf::Image* out) {
    const std::unique_ptr<Demo> demo = makeDemo(options.demo);
    HeadlessDemo headless;
    const bool ok =
        headless.init(device, *demo, compiler, options.width, options.height) == sf::Result::Ok &&
        options.params.checkNames(headless.programs()) && startCamera(options, *demo, app) &&
        headless.drawImage(device, app.frame, options.params, out) == sf::Result::Ok;
    headless.shutdown(device);
    return ok;
}

bool writeImages(const Panes& panes, const Options& options, sf::ShaderCompiler& compiler,
                 App& app) {
    if (!options.difference.empty() && panes.size() < 2) {
        std::fprintf(stderr, "--difference needs two backends\n");
        return false;
    }
    sf::Image first;
    for (const auto& pane : panes) {
        sf::Image image;
        app.frame = {};
        app.frame.number = options.frame;
        if (!drawImage(options, compiler, app, pane->device(), &image)) return false;
        if (!options.image.empty() &&
            !saveImage(imagePath(options.image, *pane, panes.size() > 1), image)) {
            return false;
        }
        if (first.rgba.empty()) {
            first = std::move(image);
            continue;
        }
        if (options.difference.empty()) continue;
        sf::Image heat;
        const sf::CompareResult result = sf::compareImages(first, image, {}, &heat);
        const std::string names =
            std::string(backendName(panes[0]->backend())) + " and " + backendName(pane->backend());
        std::printf(
            "%s\n",
            describeDifference(result, uint64_t{options.width} * options.height, names).c_str());
        if (!saveImage(imagePath(options.difference, *pane, panes.size() > 2), heat)) return false;
    }
    return true;
}

bool startTiming(App& app, const Panes& panes, sf::ShaderCompiler& compiler, bool demoCamera) {
    TimingSetup setup;
    setup.demo = app.demo;
    setup.camera = app.frame.camera;
    setup.demoCamera = demoCamera;
    setup.params = app.params;
    setup.width = app.width;
    setup.height = app.height;
    setup.frames = app.timedFrames;
    std::vector<sf::Device*> devices;
    devices.reserve(panes.size());
    for (const auto& pane : panes) devices.push_back(&pane->device());
    if (app.timing.start(devices, compiler, setup)) return true;
    app.saved = "Can't time this, as it doesn't run on every backend";
    std::fprintf(stderr, "can't time this demo\n");
    return false;
}

bool writeTimes(const Panes& panes, const Options& options, sf::ShaderCompiler& compiler,
                App& app) {
    if (!options.camera.empty() && !startCamera(options, *makeDemo(options.demo), app)) {
        return false;
    }
    if (!startTiming(app, panes, compiler, options.camera.empty())) return false;
    constexpr double kNoRush = 1000.0;
    while (app.timing.step(kNoRush)) waitForBrowser();
    if (app.timing.failed()) return false;
    const TimingReport& report = app.timing.report();
    printTimes(report);
    return saveCsv(options.times, report) &&
           saveGraph(withoutExtension(options.times) + ".svg", report);
}

ShaderCheck runCheck(const App& app, const Panes& panes, sf::ShaderCompiler& compiler,
                     uint32_t width, uint32_t height) {
    CheckSetup setup;
    setup.demo = app.demo;
    setup.frame = app.frame;
    setup.params = app.params;
    setup.orbitDistance = app.orbit.distance;
    setup.width = width;
    setup.height = height;
    std::vector<CheckDevice> devices;
    for (const auto& pane : panes) devices.push_back({&pane->device(), &pane->lastError()});
    return checkShader(devices, compiler, setup);
}

// the ones that can run it, one at a time
bool timeCheck(App& app, const Panes& panes, const ShaderCheck& check,
               sf::ShaderCompiler& compiler) {
    TimingSetup setup;
    setup.demo = check.setup.demo;
    setup.camera = check.setup.frame.camera;
    setup.params = check.setup.params;
    setup.width = check.setup.width;
    setup.height = check.setup.height;
    setup.frames = app.timedFrames;
    std::vector<sf::Device*> devices;
    for (size_t i = 0; i < panes.size(); ++i) {
        if (check.backends[i].error.empty()) devices.push_back(&panes[i]->device());
    }
    if (!app.timing.start(devices, compiler, setup)) return false;
    constexpr double kNoRush = 1000.0;
    while (app.timing.step(kNoRush)) waitForBrowser();
    return !app.timing.failed();
}

// true if they all match
bool checkFromCommandLine(const Panes& panes, const Options& options, sf::ShaderCompiler& compiler,
                          App& app) {
    std::error_code error;
    if (panes.size() < 2) {
        std::fprintf(stderr, "--check needs two backends\n");
        return false;
    }
    if (std::filesystem::exists(options.check, error) &&
        !std::filesystem::is_empty(options.check, error)) {
        std::fprintf(stderr, "%s already has something in it\n", options.check.c_str());
        return false;
    }
    if (!startCamera(options, *makeDemo(options.demo), app)) return false;
    app.frame.number = options.frame;
    const ShaderCheck check = runCheck(app, panes, compiler, options.width, options.height);
    if (!check.worksAnywhere()) {
        std::fprintf(stderr, "this shader doesn't run on any backend\n");
        return false;
    }
    for (const BackendCheck& backend : check.backends) {
        if (backend.program.entryPoints.empty()) continue;
        if (!options.params.checkNames({&backend.program, 1})) return false;
        break;
    }
    const bool timed = timeCheck(app, panes, check, compiler);
    if (timed) printTimes(app.timing.report());
    std::printf("\n");
    for (const std::string& line : describeCheck(check)) std::printf("%s\n", line.c_str());
    if (check.matches()) {
        std::printf("\nEvery backend matches\n");
        return true;
    }
    if (saveTestCase(options.check, check, timed ? &app.timing.report() : nullptr)) {
        std::printf("\nThey don't all match, so there's a test case in %s\n",
                    options.check.c_str());
    }
    return false;
}

#if !defined(__EMSCRIPTEN__)
bool writeReport(const Panes& panes, const Options& options, sf::ShaderCompiler& compiler,
                 const App& app) {
    ReportSetup setup;
    setup.width = options.width;
    setup.height = options.height;
    setup.timedFrames = app.timedFrames;
    std::vector<CheckDevice> devices;
    for (const auto& pane : panes) devices.push_back({&pane->device(), &pane->lastError()});
    return makeReport(options.report, devices, compiler, setup);
}
#endif

void saveFromWindow(App& app, const Panes& panes, sf::ShaderCompiler& compiler) {
    // the size they're drawn at now, as it could matter
    const Rect& picture = panes[0]->layout().picture;
    const ShaderCheck check = runCheck(app, panes, compiler, picture.width, picture.height);
    const std::string name = saveName("case", app.demo.label());
    app.saved = check.worksAnywhere()
                    ? saveMessage(saveTestCase(name, check, nullptr), name)
                    : "Nothing to save, as this shader doesn't run on any backend";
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
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) {
        const std::string path = event.drop.data;
        if (std::filesystem::path(path).extension() == ".slang") {
            app.demo.shader = path;
            app.nextDemo = "shader";
            app.saved.clear();
        } else if (isSceneFile(path)) {
            app.demo.scene = path;
            app.nextDemo = "gltf";
            app.saved.clear();
        } else {
            app.saved = "Only .slang, .gltf and .glb files can be dropped here";
        }
        return;
    }
    if (app.ui.handleEvent(event)) return;
#if !defined(__EMSCRIPTEN__)
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) app.running = false;
#endif
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_H && !event.key.repeat) {
        app.hidesPanels = !app.hidesPanels;
    }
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

// true if any pane has it, even if its shader needs fixing first
bool startDemo(App& app, const Panes& panes, const std::string& name) {
    app.demo.name = name;
    app.orbit = {};
    app.frame = {};
    bool started = false;
    for (const auto& pane : panes) {
        if (!pane->setDemo(app.demo)) {
            std::fprintf(stderr, "%s: %s\n", backendName(pane->backend()),
                         pane->messages().c_str());
        }
        if (!started && pane->demo()) {
            pane->demo()->startCamera(app.orbit, app.frame.camera);
            started = true;
        }
    }
    return started;
}

// compares the last pictures that arrived, then asks for the next ones
void updateDifference(App& app, const Panes& panes) {
    const bool showsHeat = app.shownView() == PictureView::Difference;
    if (!app.compares() || panes.size() < 2) {
        app.difference.clear();
        return;
    }
    const bool waiting = std::any_of(panes.begin(), panes.end(),
                                     [](const auto& pane) { return pane->isCapturing(); });
    const sf::Image* first = panes[0]->captured(app.capture);
    for (size_t i = 1; i < panes.size(); ++i) {
        const sf::Image* other = panes[i]->captured(app.capture);
        if (!waiting && first && other) app.difference.update(i, *first, *other, showsHeat);
        if (!showsHeat) continue;
        app.difference.draw(i, panes[i]->layout().picture,
                            std::string(backendName(panes[0]->backend())) + " and " +
                                backendName(panes[i]->backend()));
    }
    if (!waiting) ++app.capture;
}

bool placePanes(const Panes& panes, const App& app) {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    LayoutSetup setup;
    setup.view = app.shownView();
    setup.panes = panes.size();
    setup.single = app.single;
    setup.cuts = app.cuts;
    setup.area = pictureArea(app);
    setup.width = static_cast<uint32_t>(std::max(width, 1));
    setup.height = static_cast<uint32_t>(std::max(height, 1));
    const std::vector<PaneLayout> layouts = layoutPanes(setup);
    bool ok = true;
    for (size_t i = 0; i < panes.size(); ++i) {
        panes[i]->setLayout(layouts[i]);
        ok = panes[i]->resize(setup.width, setup.height) && ok;
    }
    return ok;
}

bool sharesVsync(const Panes& panes) { return VsyncWait::kSupported && panes.size() > 1; }

bool drawPanes(const Panes& panes, const App& app, bool capture) {
    bool ok = true;
    PaneFrame frame = {app.frame, app.params, app.ui};
    if (capture) frame.capture = app.capture;
    // each one draws the whole picture, and the others cover what it isn't showing
    for (const auto& pane : panes) {
        if (pane->layout().visible) ok = ok && pane->draw(frame);
    }
    if (sharesVsync(panes)) {
        // so they all show together, however long each one takes
        for (const auto& pane : panes) {
            if (pane->layout().visible) pane->device().waitIdle();
        }
    }
    for (const auto& pane : panes) pane->applyLayout();
    for (const auto& pane : panes) {
        if (pane->layout().visible) ok = pane->present() && ok;
    }
    return ok;
}

// the other panes keep still, so this backend has the GPU to itself
bool stepTiming(App& app, const Panes& panes) {
    constexpr double kStep = 100.0;
    Pane& last = *panes[app.timing.current()];
    app.timing.step(kStep);
    if (!app.timing.isActive()) {
        app.showsTimes = app.timing.isComplete();
        if (app.showsTimes) printTimes(app.timing.report());
        return !app.timing.failed();
    }
    Pane& pane = *panes[app.timing.current()];
    app.ui.beginFrame();
    drawPanel(app, panes);
    drawPaneNames(app, panes);
    drawTimingProgress(app, pane);
    app.ui.endFrame();
    PaneFrame frame = {app.frame, app.params, app.ui};
    frame.uiOnly = true;
    bool ok = pane.draw(frame) && pane.present();
    // clears the progress bar it had
    if (&last != &pane) ok = ok && last.draw(frame) && last.present();
    return ok;
}

bool drawFrame(App& app, const Panes& panes) {
    app.ui.beginFrame();
    drawPanel(app, panes);
    const bool placed = placePanes(panes, app);
    const uint64_t last = app.capture;
    updateDifference(app, panes);
    drawPaneNames(app, panes);
    app.ui.endFrame();
    if (!placed || !drawPanes(panes, app, app.capture != last)) return false;
    ++app.frame.number;
    return true;
}

bool runLoop(App& app, const Panes& panes, const Options& options, sf::ShaderCompiler& compiler) {
    uint32_t drawn = 0;
    bool checked = false;
    std::chrono::steady_clock::time_point nextShaderCheck;
    while (app.running && (options.frames == 0 || drawn < options.frames)) {
        // before the input, so the picture uses the newest
        if (sharesVsync(panes)) app.vsync.wait(app.window);
        SDL_Event event;
        while (SDL_PollEvent(&event)) handleEvent(app, event);
        if ((SDL_GetWindowFlags(app.window) & SDL_WINDOW_MINIMIZED) != 0) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }
        if (app.timing.isActive()) {
            if (!stepTiming(app, panes)) return false;
            waitForBrowser();
            continue;
        }

        if (!options.switchTo.empty() && drawn == options.frames / 2)
            app.nextDemo = options.switchTo;
        if (!app.nextDemo.empty()) {
            // a new scene keeps the sliders
            if (app.nextDemo != "gltf" || app.demo.name != "gltf") app.params = {};
            startDemo(app, panes, app.nextDemo);
            app.nextDemo.clear();
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= nextShaderCheck) {
            for (const auto& pane : panes) pane->updateShaders();
            nextShaderCheck = now + kShaderCheckEvery;
        }
        // some GPUs use extra shaders, with sliders the others don't have
        sf::Span<const sf::ShaderProgram> programs;
        for (const auto& pane : panes) {
            if (pane->programs().count > programs.count) programs = pane->programs();
        }
        if (programs.count > 0) {
            app.params.reset(programs);
            if (!checked && !app.params.checkNames(programs)) return false;
            checked = true;
        }
        if (!drawFrame(app, panes)) return false;
        ++drawn;
        if (app.wantsTestCase) {
            app.wantsTestCase = false;
            saveFromWindow(app, panes, compiler);
        }
        if (app.startsTiming) {
            startTiming(app, panes, compiler, false);
            app.startsTiming = false;
        }
        if (app.wantsTiming) {
            app.wantsTiming = false;
            app.showsTimes = false;
            app.startsTiming = true;
        }
        waitForBrowser();
    }
    return true;
}

bool openPanes(SDL_Window* window, const Panes& panes) {
    const bool child = panes.size() > 1;
    const bool vsync = !sharesVsync(panes);
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    for (const auto& pane : panes) {
        if (pane->openWindow(window, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                             child, vsync)) {
            continue;
        }
        std::fprintf(stderr, "can't open a pane for %s\n", backendName(pane->backend()));
        return false;
    }
    return true;
}

bool runWindow(App& app, const Panes& panes, const Options& options, sf::ShaderCompiler& compiler) {
    // Wayland has no child windows, so side by side goes through XWayland, and so does OpenGL
    if (panes.size() > 1 || panes[0]->backend() == sf::Backend::OpenGL)
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "windows,x11,cocoa");
    if (SDL_Init(SDL_INIT_VIDEO)) {
        app.window = SDL_CreateWindow(
            windowTitle(panes).c_str(), static_cast<int>(options.width),
            static_cast<int>(options.height),
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FILL_DOCUMENT);
    }
    if (!app.window) {
        std::fprintf(stderr, "can't open a window: %s\n", SDL_GetError());
        return false;
    }
    // room for the panel, a picture and every button
    const float scale =
        SDL_GetWindowDisplayScale(app.window) / SDL_GetWindowPixelDensity(app.window);
    SDL_SetWindowMinimumSize(app.window, static_cast<int>(840.0f * scale),
                             static_cast<int>(420.0f * scale));
    app.cuts = evenCuts(panes.size());
    if (!openPanes(app.window, panes) || !startDemo(app, panes, options.demo.name)) return false;
    const auto working = std::find_if(panes.begin(), panes.end(),
                                      [](const auto& pane) { return pane->demo() != nullptr; });
    if (!startCamera(options, *(*working)->demo(), app)) return false;
    app.view = options.view;
    app.wantsTiming = options.startsTiming;
    return app.ui.init(app.window) && runLoop(app, panes, options, compiler);
}

}

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, &options)) return 2;

    App app;
    app.demo = options.demo;
    app.params = options.params;
    app.width = options.width;
    app.height = options.height;
    app.timedFrames = kTimedFrames;
    const bool times = !options.times.empty() || !options.check.empty() || !options.report.empty();
    if (times && options.frames > 0) app.timedFrames = options.frames;

    sf::ShaderCompiler compiler(dataPath("shaders"));
    Panes panes;
    bool ok = createPanes(options, compiler, &panes);
    if (ok && options.needsWindow()) {
        ok = runWindow(app, panes, options, compiler);
    } else if (ok) {
        if (!options.image.empty() || !options.difference.empty()) {
            ok = writeImages(panes, options, compiler, app);
        }
        if (ok && !options.check.empty()) {
            ok = checkFromCommandLine(panes, options, compiler, app);
        }
        if (ok && !options.times.empty()) ok = writeTimes(panes, options, compiler, app);
#if !defined(__EMSCRIPTEN__)
        if (ok && !options.report.empty()) ok = writeReport(panes, options, compiler, app);
#endif
    }
    app.timing.shutdown();
    for (const auto& pane : panes) {
        pane->close();
        ok = ok && !pane->sawError();
    }
    app.ui.shutdown();
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return ok ? 0 : 1;
}
