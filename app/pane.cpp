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
    return timer_.init(*device_) == sf::Result::Ok &&
           device_->createSurface(desc, &surface_) == sf::Result::Ok;
}

bool Pane::move(const Rect& rect) {
    const bool resized = rect.width != rect_.width || rect.height != rect_.height;
    rect_ = rect;
    if (ownsWindow_) moveChildWindow(window_, rect);
    return !resized || recover(sf::Result::SurfaceOutdated);
}

bool Pane::setDemo(const DemoOptions& options) {
    device_->waitIdle();
    if (demo_) demo_->shutdown(*device_);
    shaders_.clear();
    programs_.clear();
    error_.clear();
    demoWidth_ = 0;
    demoHeight_ = 0;
    demo_ = makeDemo(options);
    if (!demo_ || demo_->init(*device_) != sf::Result::Ok) {
        if (demo_) demo_->shutdown(*device_);
        demo_ = nullptr;
        error_ = "This demo can't run here";
        return false;
    }
    for (const char* name : demo_->shaders()) {
        shaders_.emplace_back().load(*desc_.compiler, desc_.backend, name);
    }
    applyShaders();
    return messages().empty();
}

void Pane::updateShaders() {
    bool changed = false;
    for (LiveShader& shader : shaders_) changed = shader.update(*desc_.compiler) || changed;
    if (changed) applyShaders();
}

void Pane::applyShaders() {
    if (!demo_ || format_ == sf::Format::Unknown) return;
    std::vector<sf::ShaderProgram> programs;
    for (const LiveShader& shader : shaders_) {
        // one that has never compiled
        if (shader.program().entryPoints.empty()) return;
        programs.push_back(shader.program());
    }
    device_->waitIdle();
    error_.clear();
    if (demo_->setShaders(*device_, {programs.data(), programs.size()}, format_) ==
        sf::Result::Ok) {
        programs_ = std::move(programs);
    } else {
        error_ = "The shader compiled, but the demo can't use it";
    }
}

std::string Pane::messages() const {
    std::string text = error_;
    for (const LiveShader& shader : shaders_) text += shader.messages();
    return text;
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
    if (ui_.init(*device_, program, format) != sf::Result::Ok) return false;
    applyShaders();
    return true;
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
    const bool ready = !programs_.empty();
    if (ready && (image.width != demoWidth_ || image.height != demoHeight_)) {
        result = demo_->resize(*device_, image.width, image.height);
        if (result != sf::Result::Ok) return result;
        demoWidth_ = image.width;
        demoHeight_ = image.height;
    }
    const auto start = std::chrono::steady_clock::now();
    sf::CommandList* cmd = device_->beginCommands("pane");
    if (!cmd) return sf::Result::OutOfMemory;
    sf::TextureBarrier barrier[1];
    barrier[0].texture = image.texture;
    barrier[0].after = sf::Access::ColorTarget;
    if (ready) {
        std::vector<std::vector<uint8_t>> bytes;
        bytes.reserve(programs_.size());
        for (const sf::ShaderProgram& program : programs_) bytes.push_back(params.pack(program));
        DemoTarget target;
        target.texture = image.texture;
        target.view = image.view;
        target.width = image.width;
        target.height = image.height;
        target.params = {bytes.data(), bytes.size()};
        target.timer = &timer_;
        demo_->record(*cmd, frame, target);
        barrier[0].before = sf::Access::ColorTarget;
        cmd->barrier({}, barrier);
    } else {
        cmd->barrier({}, barrier);
        sf::ColorAttachment colors[1];
        colors[0].view = image.view;
        colors[0].clear[3] = 1.0f;
        sf::RenderPassDesc pass;
        pass.name = "clear";
        pass.colors = colors;
        cmd->beginRenderPass(pass);
        cmd->endRenderPass();
        barrier[0].before = sf::Access::ColorTarget;
        cmd->barrier({}, barrier);
    }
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

bool Pane::renderImage(const DemoOptions& options, const DemoFrame& frame, uint32_t width,
                       uint32_t height, const std::string& path) {
    const std::unique_ptr<Demo> demo = makeDemo(options);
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
