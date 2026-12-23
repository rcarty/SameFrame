#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "demo.h"
#include "gpu_timer.h"
#include "headless.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"
#include "shader_params.h"

struct TimedFrame {
    double cpu = 0.0;
    std::vector<PassTime> passes;  // empty if the GPU can't time them
};

struct BackendTimes {
    sameframe::Backend backend = sameframe::Backend::Vulkan;
    std::string adapter;
    // every round has the same frames
    std::vector<std::vector<TimedFrame>> rounds;
};

struct TimingReport {
    std::string demo;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t firstFrame = 0;
    std::vector<BackendTimes> backends;
};

// "CPU", "GPU", then each pass if there's more than one
std::vector<std::string> timeNames(const TimingReport& report);
// one per frame, the median of the rounds
std::vector<double> frameTimes(const BackendTimes& times, const std::string& name);
double median(std::vector<double> values);
// a round number at or above the value, for the top of an axis
double axisTop(double value);
// 0xrrggbb, and always the same for a backend
uint32_t backendColor(sameframe::Backend backend, bool dark);

void printTimes(const TimingReport& report);
bool saveCsv(const std::string& path, const TimingReport& report);
bool saveGraph(const std::string& path, const TimingReport& report);

struct TimingSetup {
    DemoOptions demo;
    sameframe::Camera camera;
    bool demoCamera = false;  // uses the one the demo starts with instead
    ShaderParams params;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t frames = 200;
    std::chrono::milliseconds warmUp{1000};
};

// draws a demo offscreen with one backend at a time, so they don't slow each other down
class TimingRun {
public:
    bool start(const std::vector<sameframe::Device*>& devices, sameframe::ShaderCompiler& compiler,
               const TimingSetup& setup);
    // draws for about this long, false when there's nothing left to do
    bool step(double milliseconds);
    void shutdown();

    bool isActive() const { return !runs_.empty(); }
    // the device being timed, by its place in the list
    size_t current() const;
    float progress() const;
    // false if it was cancelled or went wrong
    bool isComplete() const { return complete_; }
    bool failed() const { return failed_; }
    const TimingReport& report() const { return report_; }

private:
    using Clock = std::chrono::steady_clock;

    struct Run {
        sameframe::Device* device = nullptr;
        std::unique_ptr<Demo> demo;
        HeadlessDemo headless;
        GpuTimer timer;
    };

    bool drawFrame();
    void finishTurn();

    TimingSetup setup_;
    TimingReport report_;
    std::vector<std::unique_ptr<Run>> runs_;
    size_t turn_ = 0;
    bool warm_ = false;
    Clock::time_point warmUntil_;
    uint64_t frame_ = 0;
    std::vector<double> cpu_;
    bool complete_ = false;
    bool failed_ = false;
};
