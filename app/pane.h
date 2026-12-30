#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo.h"
#include "error_log.h"
#include "gpu_timer.h"
#include "layout.h"
#include "live_shader.h"
#include "offscreen.h"
#include "program_layout.h"
#include "sameframe/rhi.h"
#include "shader_params.h"
#include "ui.h"
#include "window.h"

struct PaneDesc {
    sameframe::Backend backend = sameframe::Backend::Vulkan;
    std::string adapter;
    sameframe::ShaderCompiler* compiler = nullptr;
};

struct PaneFrame {
    const DemoFrame& demo;
    const ShaderParams& params;
    const Ui& ui;
    uint64_t capture = 0;  // not 0 to read the picture back under this number
    bool uiOnly = false;
};

// one backend, with its own device and demo, and a window that covers the main one
class Pane {
public:
    explicit Pane(PaneDesc desc) : desc_(std::move(desc)) {}
    ~Pane() { close(); }
    Pane(const Pane&) = delete;
    Pane& operator=(const Pane&) = delete;

    sameframe::Result createDevice();
    // a child window if `child` is set, or else the main window
    bool openWindow(SDL_Window* parent, uint32_t width, uint32_t height, bool child, bool vsync);
    // the size of the main window, which every pane has
    bool resize(uint32_t width, uint32_t height);
    void setLayout(const PaneLayout& layout);
    // call once the new pictures are drawn, so there's no gap before they show
    void applyLayout();

    // draw every pane before presenting any, so they change together
    bool draw(const PaneFrame& frame);
    bool present();

    // starts a demo, false if it can't run here
    bool setDemo(const DemoOptions& options);
    // picks up any shader that was saved
    void updateShaders();

    // sawError() is only final after this, as some errors are about leaks
    void close();

    bool isCapturing() const { return offscreen_.isReading(); }
    // null if that one didn't work out
    const sameframe::Image* captured(uint64_t number) const {
        return number == captureNumber_ ? offscreen_.image() : nullptr;
    }

    sameframe::Backend backend() const { return desc_.backend; }
    sameframe::Device& device() { return *device_; }
    const PaneLayout& layout() const { return layout_; }
    const Demo* demo() const { return demo_.get(); }
    // the ones the demo is using
    sameframe::Span<const sameframe::ShaderProgram> programs() const {
        return {programs_.data(), programs_.size()};
    }
    std::string messages() const;
    // false if it's still drawing an older shader, or nothing
    bool isCurrent() const;
    // the last thing its device complained about
    std::string& lastError() { return errors_.last(); }
    double cpuMilliseconds() const { return cpuMilliseconds_; }
    const GpuTimer& gpuTimer() const { return timer_; }
    bool sawError() const { return errors_.any(); }

private:
    static void onLog(sameframe::LogLevel level, const char* message, void* user);
    static void onDevice(sameframe::Result result, sameframe::Device* device, void* user);
    bool setFormat(sameframe::Format format);
    void applyShaders();
    bool initBlit(const sameframe::ShaderProgram& program);
    void shutdownBlit();
    sameframe::Result prepareDemo(const PaneFrame& frame, const sameframe::SurfaceImage& image);
    void recordDemo(sameframe::CommandList& cmd, const PaneFrame& frame,
                    const sameframe::SurfaceImage& image);
    bool drawsDirectly(const PaneFrame& frame, const sameframe::SurfaceImage& image) const;
    void recordBlit(sameframe::CommandList& cmd, const PaneFrame& frame,
                    const sameframe::SurfaceImage& image);
    sameframe::Result record(const PaneFrame& frame);
    bool recover(sameframe::Result result);

    PaneDesc desc_;
    sameframe::Device* device_ = nullptr;
    sameframe::Result deviceResult_ = sameframe::Result::NotReady;
    std::unique_ptr<Demo> demo_;
    std::vector<LiveShader> shaders_;
    std::vector<sameframe::ShaderProgram> programs_;
    std::string error_;
    ErrorLog errors_;
    UiRenderer ui_;
    GpuTimer timer_;
    OffscreenTarget offscreen_;
    ProgramLayout blitLayout_;
    sameframe::PipelineHandle blitPipeline_;
    sameframe::BindGroupHandle blitGroup_;
    uint64_t captureNumber_ = 0;
    double cpuMilliseconds_ = 0.0;
    sameframe::SurfaceHandle surface_;
    sameframe::Format format_ = sameframe::Format::Unknown;
    ChildWindow window_;  // only the content if it's the main window
    PaneLayout layout_;
    PaneLayout applied_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t demoWidth_ = 0;
    uint32_t demoHeight_ = 0;
    bool ownsWindow_ = false;
    bool drawn_ = false;
};
