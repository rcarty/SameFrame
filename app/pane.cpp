#include "pane.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>
#include <vector>

#include "backend.h"

namespace sf = sameframe;

namespace {

// for the live graph
constexpr size_t kFramesKept = 240;

}

void Pane::onLog(sf::LogLevel level, const char* message, void* user) {
    constexpr const char* kNames[] = {"info", "warning", "error"};
    auto* pane = static_cast<Pane*>(user);
    std::fprintf(stderr, "%s %s: %s\n", backendName(pane->desc_.backend),
                 kNames[static_cast<size_t>(level)], message);
    if (level == sf::LogLevel::Error) pane->errors_.add(message);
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
        shutdownBlit();
        offscreen_.shutdown(*device_);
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

bool Pane::openWindow(SDL_Window* parent, uint32_t width, uint32_t height, bool child, bool vsync) {
    width_ = width;
    height_ = height;
    if (child) {
        ownsWindow_ = createChildWindow(parent, width, height, &window_);
        if (!ownsWindow_) return false;
    } else if (!nativeWindow(parent, &window_.content)) {
        return false;
    }
    sf::SurfaceDesc desc;
    desc.window = window_.content;
    desc.width = width;
    desc.height = height;
    desc.vsync = vsync;
    timer_.keepFrames(kFramesKept);
    return timer_.init(*device_) == sf::Result::Ok &&
           device_->createSurface(desc, &surface_) == sf::Result::Ok;
}

bool Pane::resize(uint32_t width, uint32_t height) {
    if (width == width_ && height == height_) return true;
    width_ = width;
    height_ = height;
    if (ownsWindow_) resizeChildWindow(window_, width, height);
    return recover(sf::Result::SurfaceOutdated);
}

void Pane::setLayout(const PaneLayout& layout) { layout_ = layout; }

void Pane::applyLayout() {
    const PaneLayout old = std::exchange(applied_, layout_);
    if (!ownsWindow_) return;
    if (layout_.clipWidth != old.clipWidth || layout_.clipHeight != old.clipHeight) {
        clipChildWindow(window_, layout_.clipWidth, layout_.clipHeight);
    }
    if (layout_.visible != old.visible) showChildWindow(window_, layout_.visible);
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
        if (demo_) {
            error_ = demo_->error();
            demo_->shutdown(*device_);
        }
        demo_ = nullptr;
        if (error_.empty()) error_ = "This demo can't run here";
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
    errors_.last().clear();
    if (demo_->setShaders(*device_, {programs.data(), programs.size()}, format_) ==
        sf::Result::Ok) {
        programs_ = std::move(programs);
    } else {
        error_ = demo_->error();
        if (error_.empty())
            error_ = "The shader compiled, but the demo can't use it\n" + errors_.last();
        error_ += "\n";
    }
}

bool Pane::isCurrent() const {
    return !programs_.empty() && error_.empty() &&
           std::none_of(shaders_.begin(), shaders_.end(),
                        [](const LiveShader& shader) { return shader.isBroken(); });
}

std::string Pane::messages() const {
    std::string text = error_;
    for (const LiveShader& shader : shaders_) text += shader.messages();
    return text;
}

bool Pane::setFormat(sf::Format format) {
    format_ = format;
    sf::ShaderProgram ui;
    sf::ShaderProgram blit;
    std::string messages;
    if (!desc_.compiler->compile(desc_.backend, "imgui", &ui, &messages) ||
        !desc_.compiler->compile(desc_.backend, "pane", &blit, &messages)) {
        std::fprintf(stderr, "%s", messages.c_str());
        return false;
    }
    ui_.shutdown(*device_);
    shutdownBlit();
    if (ui_.init(*device_, ui, format) != sf::Result::Ok || !initBlit(blit)) return false;
    applyShaders();
    return true;
}

bool Pane::initBlit(const sf::ShaderProgram& program) {
    if (blitLayout_.init(*device_, program) != sf::Result::Ok) return false;
    sf::ColorTargetState targets[1];
    targets[0].format = format_;
    sf::RenderPipelineDesc desc;
    desc.name = "blit";
    desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
    desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
    desc.layout = blitLayout_.pipelineLayout();
    desc.cull = sf::CullMode::None;
    desc.colorTargets = targets;
    return device_->createRenderPipeline(desc, &blitPipeline_) == sf::Result::Ok;
}

void Pane::shutdownBlit() {
    device_->destroy(blitGroup_);
    device_->destroy(blitPipeline_);
    blitGroup_ = {};
    blitPipeline_ = {};
    blitLayout_.shutdown(*device_);
}

// restoring a minimised window needs a resize even though its size is the same
bool Pane::recover(sf::Result result) {
    if (result == sf::Result::SurfaceOutdated) {
        result = device_->resizeSurface(surface_, width_, height_);
    }
    return result == sf::Result::Ok || result == sf::Result::NotReady;
}

bool Pane::draw(const PaneFrame& frame) {
    const sf::Format format = device_->surfaceFormat(surface_);
    // a window that opens minimised has no format yet
    if (format == sf::Format::Unknown) return recover(sf::Result::SurfaceOutdated);
    if (format != format_ && !setFormat(format)) return false;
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

bool Pane::drawsDirectly(const PaneFrame& frame, const sf::SurfaceImage& image) const {
    return frame.capture == 0 && layout_.picture == Rect{0, 0, image.width, image.height};
}

sf::Result Pane::prepareDemo(const PaneFrame& frame, const sf::SurfaceImage& image) {
    const uint32_t width = layout_.picture.width;
    const uint32_t height = layout_.picture.height;
    if (!drawsDirectly(frame, image)) {
        const sf::TextureHandle old = offscreen_.texture();
        sf::Result result = offscreen_.resize(*device_, format_, width, height);
        if (result == sf::Result::Ok && (old != offscreen_.texture() || !blitGroup_)) {
            device_->destroy(blitGroup_);
            blitGroup_ = {};
            sf::BindGroupEntry entries[1];
            entries[0].texture = offscreen_.view();
            sf::BindGroupDesc group;
            group.name = "blit";
            group.layout = blitLayout_.group(0);
            group.entries = entries;
            result = device_->createBindGroup(group, &blitGroup_);
        }
        if (result != sf::Result::Ok) return result;
    }
    if (width == demoWidth_ && height == demoHeight_) return sf::Result::Ok;
    demoWidth_ = width;
    demoHeight_ = height;
    return demo_->resize(*device_, width, height);
}

void Pane::recordDemo(sf::CommandList& cmd, const PaneFrame& frame, const sf::SurfaceImage& image) {
    const bool direct = drawsDirectly(frame, image);
    std::vector<std::vector<uint8_t>> bytes;
    bytes.reserve(programs_.size());
    for (const sf::ShaderProgram& program : programs_) bytes.push_back(frame.params.pack(program));
    DemoTarget target;
    target.texture = direct ? image.texture : offscreen_.texture();
    target.view = direct ? image.view : offscreen_.view();
    target.width = demoWidth_;
    target.height = demoHeight_;
    target.params = {bytes.data(), bytes.size()};
    target.timer = &timer_;
    demo_->record(cmd, frame.demo, target);
    if (direct) {
        sf::TextureBarrier barrier[1];
        barrier[0].texture = image.texture;
        barrier[0].before = sf::Access::ColorTarget;
        barrier[0].after = sf::Access::ColorTarget;
        cmd.barrier({}, barrier);
    } else {
        recordBlit(cmd, frame, image);
    }
}

void Pane::recordBlit(sf::CommandList& cmd, const PaneFrame& frame, const sf::SurfaceImage& image) {
    if (frame.capture != 0) offscreen_.copy(cmd);
    sf::TextureBarrier barriers[2];
    barriers[0].texture = offscreen_.texture();
    barriers[0].before = frame.capture != 0 ? sf::Access::CopyRead : sf::Access::ColorTarget;
    barriers[0].after = sf::Access::GraphicsRead;
    barriers[1].texture = image.texture;
    barriers[1].after = sf::Access::ColorTarget;
    cmd.barrier({}, barriers);
    sf::ColorAttachment colors[1];
    colors[0].view = image.view;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "blit";
    pass.colors = colors;
    cmd.beginRenderPass(pass);
    cmd.setPipeline(blitPipeline_);
    cmd.setBindGroup(0, blitGroup_);
    const Rect& picture = layout_.picture;
    const int32_t corner[4] = {static_cast<int32_t>(picture.x), static_cast<int32_t>(picture.y)};
    cmd.setPushConstants(corner, sizeof(corner));
    // the window can be a frame behind when it's resizing
    const uint32_t right = std::min(picture.x + picture.width, image.width);
    const uint32_t bottom = std::min(picture.y + picture.height, image.height);
    if (right > picture.x && bottom > picture.y) {
        cmd.setScissor(picture.x, picture.y, right - picture.x, bottom - picture.y);
    }
    sf::DrawArgs args;
    args.vertexCount = 3;
    cmd.draw(args);
    cmd.endRenderPass();
    barriers[1].before = sf::Access::ColorTarget;
    cmd.barrier({}, {&barriers[1], 1});
}

sf::Result Pane::record(const PaneFrame& frame) {
    sf::SurfaceImage image;
    sf::Result result = device_->acquire(surface_, &image);
    if (result != sf::Result::Ok) return result;
    const bool ready = !programs_.empty() && !frame.uiOnly && layout_.picture.width > 0 &&
                       layout_.picture.height > 0;
    if (ready) result = prepareDemo(frame, image);
    if (result != sf::Result::Ok) return result;
    const auto start = std::chrono::steady_clock::now();
    sf::CommandList* cmd = device_->beginCommands("pane");
    if (!cmd) return sf::Result::OutOfMemory;
    sf::TextureBarrier barrier[1];
    barrier[0].texture = image.texture;
    if (ready) {
        recordDemo(*cmd, frame, image);
    } else {
        barrier[0].after = sf::Access::ColorTarget;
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
    ui_.record(*device_, *cmd, frame.ui, image.view, {0, 0, image.width, image.height});

    barrier[0].before = sf::Access::ColorTarget;
    barrier[0].after = sf::Access::Present;
    cmd->barrier({}, barrier);
    sf::CommandList* const lists[] = {cmd};
    result = device_->submit(lists);
    const std::chrono::duration<double, std::milli> taken =
        std::chrono::steady_clock::now() - start;
    cpuMilliseconds_ = smoothed(cpuMilliseconds_, taken.count());
    if (result != sf::Result::Ok) return result;
    timer_.read(*device_);
    if (ready && frame.capture != 0) {
        captureNumber_ = frame.capture;
        result = offscreen_.read(*device_);
    }
    return result;
}

bool Pane::present() {
    if (!drawn_) return true;
    drawn_ = false;
    const sf::Result result = device_->present(surface_);
    device_->endFrame();
    return recover(result);
}
