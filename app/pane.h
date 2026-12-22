#pragma once

#include <memory>
#include <string>
#include <utility>

#include "demo.h"
#include "sameframe/rhi.h"
#include "window.h"

struct PaneDesc {
    sameframe::Backend backend = sameframe::Backend::Vulkan;
    std::string adapter;
    std::string demo;
    std::string shaderDir;
};

// one backend, with its own device, demo and part of the main window
class Pane {
public:
    explicit Pane(PaneDesc desc) : desc_(std::move(desc)) {}
    ~Pane() { close(); }
    Pane(const Pane&) = delete;
    Pane& operator=(const Pane&) = delete;

    sameframe::Result createDevice();
    // a child window if `child` is set, or else the whole main window
    bool openWindow(SDL_Window* parent, const Rect& rect, bool child);
    bool move(const Rect& rect);

    // draw every pane before presenting any, so they change together
    bool draw(const DemoFrame& frame);
    bool present();

    // keeps the old demo if the new one can't start
    sameframe::Result reloadDemo();

    // sawError() is only final after this, as some errors are about leaks
    void close();

    bool renderImage(const DemoFrame& frame, uint32_t width, uint32_t height,
                     const std::string& path);

    sameframe::Backend backend() const { return desc_.backend; }
    sameframe::Device& device() { return *device_; }
    const Rect& rect() const { return rect_; }
    sameframe::Format format() const { return format_; }
    bool sawError() const { return sawError_; }

private:
    static void onLog(sameframe::LogLevel level, const char* message, void* user);
    static void onDevice(sameframe::Result result, sameframe::Device* device, void* user);
    sameframe::Result record(const DemoFrame& frame);
    bool recover(sameframe::Result result);

    PaneDesc desc_;
    sameframe::Device* device_ = nullptr;
    sameframe::Result deviceResult_ = sameframe::Result::NotReady;
    std::unique_ptr<Demo> demo_;
    sameframe::SurfaceHandle surface_;
    sameframe::Format format_ = sameframe::Format::Unknown;
    sameframe::NativeWindow window_;
    Rect rect_;
    uint32_t demoWidth_ = 0;
    uint32_t demoHeight_ = 0;
    bool ownsWindow_ = false;
    bool drawn_ = false;
    bool sawError_ = false;
};
