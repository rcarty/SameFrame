#include "pane.h"

#include <chrono>
#include <cstdio>
#include <utility>
#include <vector>

#include "backend.h"

namespace sf = sameframe;

void Pane::onLog(sf::LogLevel level, const char* message, void* user) {
    constexpr const char* kNames[] = {"info", "warning", "error"};
    auto* pane = static_cast<Pane*>(user);
    std::fprintf(stderr, "%s %s: %s\n", backendName(pane->desc_.backend),
                 kNames[static_cast<size_t>(level)], message);
    if (level == sf::LogLevel::Error) pane->sawError_ = true;
}

void Pane::onDevice(sf::Result result, sf::Device* device, void* user) {
    auto* pane = static_cast<Pane*>(user);
    pane->deviceResult_ = result;
    pane->device_ = device;
}

void Pane::close() {
    if (device_) {
        if (demo_) demo_->shutdown(*device_);
        ui_.shutdown(*device_);
        timer_.shutdown(*device_);
        device_->destroy(surface_);
        sf::destroyDevice(device_);
        device_ = nullptr;
    }
    if (ownsWindow_) destroyChildWindow(window_);
    ownsWindow_ = false;
}

sf::Result Pane::createDevice() {
    sf::DeviceDesc desc;
    desc.backend = desc_.backend;
    desc.adapterName = desc_.adapter.c_str();
#if defined(NDEBUG)
    // validation would swamp the CPU times
    desc.rhiValidation = false;
    desc.nativeValidation = false;
#endif
    desc.log = onLog;
    desc.logUser = this;
    sf::createDevice(desc, onDevice, this);
    return deviceResult_;
}

bool Pane::openWindow(SDL_Window* parent, const Rect& rect, bool child) {
    rect_ = rect;
    if (child) {
        ownsWindow_ = createChildWindow(parent, rect, &window_);
        if (!ownsWindow_) return false;
    } else if (!nativeWindow(parent, &window_)) {
        return false;
    }
    sf::SurfaceDesc desc;
    desc.window = window_;
    desc.width = rect.width;
    desc.height = rect.height;
    const std::unique_ptr<Demo> demo = makeDemo(desc_.demo);
    if (!demo || !shader_.load(*desc_.compiler, desc_.backend, demo->shader())) {
        std::fprintf(stderr, "%s", shader_.messages().c_str());
        return false;
    }
    return timer_.init(*device_) == sf::Result::Ok &&
           device_->createSurface(desc, &surface_) == sf::Result::Ok;
}

bool Pane::move(const Rect& rect) {
    const bool resized = rect.width != rect_.width || rect.height != rect_.height;
    rect_ = rect;
    if (ownsWindow_) moveChildWindow(window_, rect);
    return !resized || recover(sf::Result::SurfaceOutdated);
}

void Pane::updateShader() {
    if (!shader_.update(*desc_.compiler) || !demo_) return;
    shaderRejected_ = reloadDemo() != sf::Result::Ok;
}

std::string Pane::messages() const {
    if (shader_.messages().empty() && shaderRejected_) {
        return "The shader compiled, but the demo can't use it";
    }
    return shader_.messages();
}

bool Pane::setFormat(sf::Format format) {
    format_ = format;
    sf::ShaderProgram program;
    std::string messages;
    if (!desc_.compiler->compile(desc_.backend, "imgui", &program, &messages)) {
        std::fprintf(stderr, "%s", messages.c_str());
        return false;
    }
    ui_.shutdown(*device_);
    return ui_.init(*device_, program, format) == sf::Result::Ok && reloadDemo() == sf::Result::Ok;
}

sf::Result Pane::reloadDemo() {
    std::unique_ptr<Demo> next = makeDemo(desc_.demo);
    if (!next) return sf::Result::InvalidArgument;
    sf::Result result = device_->waitIdle();
    if (result == sf::Result::Ok) result = next->init(*device_, shader_.program(), format_);
    if (result != sf::Result::Ok) {
        next->shutdown(*device_);
        return result;
    }
    if (demo_) demo_->shutdown(*device_);
    demo_ = std::move(next);
    program_ = shader_.program();
    demoWidth_ = 0;
    demoHeight_ = 0;
    return sf::Result::Ok;
}

// restoring a minimised window needs a resize even though its size is the same
bool Pane::recover(sf::Result result) {
    if (result == sf::Result::SurfaceOutdated) {
        result = device_->resizeSurface(surface_, rect_.width, rect_.height);
    }
    return result == sf::Result::Ok || result == sf::Result::NotReady;
}

bool Pane::draw(const DemoFrame& frame, const ShaderParams& params, const Ui& ui) {
    const sf::Format format = device_->surfaceFormat(surface_);
    // a window that opens minimised has no format yet
    if (format == sf::Format::Unknown) return recover(sf::Result::SurfaceOutdated);
    if (format != format_ && !setFormat(format)) return false;
    sf::Result result = device_->beginFrame();
    if (result != sf::Result::Ok) return recover(result);
    result = record(frame, params, ui);
    if (result == sf::Result::Ok) {
        drawn_ = true;
        return true;
    }
    device_->endFrame();
    return recover(result);
}

sf::Result Pane::record(const DemoFrame& frame, const ShaderParams& params, const Ui& ui) {
    sf::SurfaceImage image;
    sf::Result result = device_->acquire(surface_, &image);
    if (result != sf::Result::Ok) return result;
    if (image.width != demoWidth_ || image.height != demoHeight_) {
        result = demo_->resize(*device_, image.width, image.height);
        if (result != sf::Result::Ok) return result;
        demoWidth_ = image.width;
        demoHeight_ = image.height;
    }
    const auto start = std::chrono::steady_clock::now();
    sf::CommandList* cmd = device_->beginCommands("pane");
    if (!cmd) return sf::Result::OutOfMemory;
    const std::vector<uint8_t> bytes = params.pack(program_);
    DemoTarget target;
    target.texture = image.texture;
    target.view = image.view;
    target.width = image.width;
    target.height = image.height;
    target.params = {bytes.data(), bytes.size()};
    target.timestamps = timer_.next();
    demo_->record(*cmd, frame, target);

    sf::TextureBarrier barrier[1];
    barrier[0].texture = image.texture;
    barrier[0].before = sf::Access::ColorTarget;
    barrier[0].after = sf::Access::ColorTarget;
    cmd->barrier({}, barrier);
    ui_.record(*device_, *cmd, ui, image.view, {rect_.x, rect_.y, image.width, image.height});

    barrier[0].after = sf::Access::Present;
    cmd->barrier({}, barrier);
    sf::CommandList* const lists[] = {cmd};
    result = device_->submit(lists);
    const std::chrono::duration<double, std::milli> taken =
        std::chrono::steady_clock::now() - start;
    cpuMilliseconds_ = smoothed(cpuMilliseconds_, taken.count());
    if (result == sf::Result::Ok) timer_.read(*device_);
    return result;
}

bool Pane::present() {
    if (!drawn_) return true;
    drawn_ = false;
    const sf::Result result = device_->present(surface_);
    device_->endFrame();
    return recover(result);
}

bool Pane::renderImage(const DemoFrame& frame, uint32_t width, uint32_t height,
                       const std::string& path) {
    const std::unique_ptr<Demo> demo = makeDemo(desc_.demo);
    sf::Image image;
    if (!demo || renderDemoImage(*device_, *demo, *desc_.compiler, frame, width, height, &image) !=
                     sf::Result::Ok) {
        return false;
    }
    std::string error;
    if (sf::savePng(path.c_str(), image, &error)) return true;
    std::fprintf(stderr, "can't write %s: %s\n", path.c_str(), error.c_str());
    return false;
}
