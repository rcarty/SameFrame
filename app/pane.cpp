#include "pane.h"

#include <cstdio>
#include <utility>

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
    return device_->createSurface(desc, &surface_) == sf::Result::Ok;
}

bool Pane::move(const Rect& rect) {
    const bool resized = rect.width != rect_.width || rect.height != rect_.height;
    rect_ = rect;
    if (ownsWindow_) moveChildWindow(window_, rect);
    return !resized || recover(sf::Result::SurfaceOutdated);
}

sf::Result Pane::reloadDemo() {
    std::unique_ptr<Demo> next = makeDemo(desc_.demo);
    if (!next) return sf::Result::InvalidArgument;
    sf::Result result = device_->waitIdle();
    if (result == sf::Result::Ok) result = next->init(*device_, desc_.shaderDir, format_);
    if (result != sf::Result::Ok) {
        next->shutdown(*device_);
        return result;
    }
    if (demo_) demo_->shutdown(*device_);
    demo_ = std::move(next);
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

bool Pane::draw(const DemoFrame& frame) {
    const sf::Format format = device_->surfaceFormat(surface_);
    // a window that opens minimised has no format yet
    if (format == sf::Format::Unknown) return recover(sf::Result::SurfaceOutdated);
    if (format != format_) {
        format_ = format;
        if (reloadDemo() != sf::Result::Ok) return false;
    }
    sf::Result result = device_->beginFrame();
    if (result != sf::Result::Ok) return recover(result);
    result = record(frame);
    if (result == sf::Result::Ok) {
        drawn_ = true;
        return true;
    }
    device_->endFrame();
    return recover(result);
}

sf::Result Pane::record(const DemoFrame& frame) {
    sf::SurfaceImage image;
    sf::Result result = device_->acquire(surface_, &image);
    if (result != sf::Result::Ok) return result;
    if (image.width != demoWidth_ || image.height != demoHeight_) {
        result = demo_->resize(*device_, image.width, image.height);
        if (result != sf::Result::Ok) return result;
        demoWidth_ = image.width;
        demoHeight_ = image.height;
    }
    sf::CommandList* cmd = device_->beginCommands("pane");
    if (!cmd) return sf::Result::OutOfMemory;
    demo_->record(*cmd, frame, {image.texture, image.view, image.width, image.height});

    // the UI pass goes here

    sf::TextureBarrier toPresent[1];
    toPresent[0].texture = image.texture;
    toPresent[0].before = sf::Access::ColorTarget;
    toPresent[0].after = sf::Access::Present;
    cmd->barrier({}, toPresent);
    sf::CommandList* const lists[] = {cmd};
    return device_->submit(lists);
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
    if (!demo || renderDemoImage(*device_, *demo, desc_.shaderDir, frame, width, height, &image) !=
                     sf::Result::Ok) {
        return false;
    }
    std::string error;
    if (sf::savePng(path.c_str(), image, &error)) return true;
    std::fprintf(stderr, "can't write %s: %s\n", path.c_str(), error.c_str());
    return false;
}
