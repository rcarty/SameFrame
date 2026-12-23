#include "timing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

namespace sf = sameframe;

namespace {

constexpr size_t kRounds = 3;
constexpr uint64_t kSkippedFrames = 60;
constexpr std::chrono::milliseconds kWarmUp(1000);

double timeOf(const TimedFrame& frame, const std::string& name) {
    if (name == "CPU") return frame.cpu;
    if (name == "GPU") return totalTime(frame.passes);
    double sum = 0.0;
    for (const PassTime& pass : frame.passes) sum += pass.name == name ? pass.milliseconds : 0.0;
    return sum;
}

}

std::vector<std::string> timeNames(const TimingReport& report) {
    std::vector<std::string> passes;
    for (const BackendTimes& times : report.backends) {
        for (const std::vector<TimedFrame>& round : times.rounds) {
            for (const TimedFrame& frame : round) {
                for (const PassTime& pass : frame.passes) {
                    if (std::find(passes.begin(), passes.end(), pass.name) == passes.end()) {
                        passes.push_back(pass.name);
                    }
                }
            }
        }
    }
    std::vector<std::string> names = {"CPU"};
    if (!passes.empty()) names.emplace_back("GPU");
    if (passes.size() > 1) names.insert(names.end(), passes.begin(), passes.end());
    return names;
}

std::vector<double> frameTimes(const BackendTimes& times, const std::string& name) {
    std::vector<double> result;
    if (times.rounds.empty()) return result;
    for (size_t i = 0; i < times.rounds[0].size(); ++i) {
        std::vector<double> values;
        for (const std::vector<TimedFrame>& round : times.rounds) {
            if (i < round.size()) values.push_back(timeOf(round[i], name));
        }
        result.push_back(median(std::move(values)));
    }
    return result;
}

double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t middle = values.size() / 2;
    return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) * 0.5;
}

double axisTop(double value) {
    if (value <= 0.0) return 1.0;
    const double power = std::pow(10.0, std::floor(std::log10(value)));
    for (const double step : {1.0, 2.0, 4.0, 6.0, 8.0}) {
        if (value <= step * power) return step * power;
    }
    return 10.0 * power;
}

uint32_t backendColor(sf::Backend backend, bool dark) {
    constexpr uint32_t kLight[] = {0x257de0, 0xf47230, 0x00b894, 0xf2a600};
    constexpr uint32_t kDark[] = {0x338ced, 0xe76624, 0x00a888, 0xd28e05};
    return (dark ? kDark : kLight)[static_cast<size_t>(backend)];
}

bool TimingRun::start(const std::vector<sf::Device*>& devices, sf::ShaderCompiler& compiler,
                      const TimingSetup& setup) {
    shutdown();
    setup_ = setup;
    report_ = {};
    report_.demo = setup.demo.label();
    report_.width = setup.width;
    report_.height = setup.height;
    report_.firstFrame = kSkippedFrames;
    complete_ = false;
    failed_ = false;
    for (sf::Device* device : devices) {
        device->waitIdle();
        BackendTimes times;
        times.backend = device->caps().backend;
        times.adapter = device->caps().adapterName;
        report_.backends.push_back(std::move(times));
        Run& run = *runs_.emplace_back(std::make_unique<Run>());
        run.device = device;
        run.demo = makeDemo(setup.demo);
        if (!run.demo || run.timer.init(*device) != sf::Result::Ok ||
            run.headless.init(*device, *run.demo, compiler, setup.width, setup.height) !=
                sf::Result::Ok ||
            !setup.params.checkNames(run.headless.programs())) {
            failed_ = true;
            shutdown();
            return false;
        }
        // uploads would slow down whichever goes first
        device->waitIdle();
    }
    if (setup.demoCamera && !runs_.empty()) {
        sf::OrbitController orbit;
        setup_.camera = {};
        runs_[0]->demo->startCamera(orbit, setup_.camera);
    }
    return !runs_.empty();
}

void TimingRun::shutdown() {
    for (const auto& run : runs_) {
        run->device->waitIdle();
        run->headless.shutdown(*run->device);
        run->timer.shutdown(*run->device);
    }
    runs_.clear();
    turn_ = 0;
    warm_ = false;
    frame_ = 0;
    cpu_.clear();
}

// there and back, so it isn't always the same one that starts with a cold GPU
size_t TimingRun::current() const {
    const size_t place = turn_ % runs_.size();
    return turn_ / runs_.size() % 2 == 0 ? place : runs_.size() - 1 - place;
}

float TimingRun::progress() const {
    if (runs_.empty()) return 1.0f;
    const uint64_t last = kSkippedFrames + setup_.frames;
    const float part = warm_ ? static_cast<float>(frame_) / static_cast<float>(last) : 0.0f;
    return (static_cast<float>(turn_) + part) / static_cast<float>(runs_.size() * kRounds);
}

bool TimingRun::step(double milliseconds) {
    if (runs_.empty()) return false;
    const auto end = Clock::now() + std::chrono::duration<double, std::milli>(milliseconds);
    const size_t turn = turn_;
    while (!failed_ && turn_ == turn && Clock::now() < end) failed_ = !drawFrame();
    if (!failed_ && turn_ < runs_.size() * kRounds) return true;
    complete_ = !failed_;
    shutdown();
    return false;
}

// frames overlap and follow the warm-up without a gap, so the GPU can't clock down again
bool TimingRun::drawFrame() {
    Run& run = *runs_[current()];
    if (!warm_ && frame_ == 0) {
        warmUntil_ = Clock::now() + kWarmUp;
        run.timer.keepFrames(setup_.frames);
    }
    if (!warm_ && Clock::now() >= warmUntil_) {
        warm_ = true;
        frame_ = 0;
    }
    DemoFrame frame;
    frame.number = frame_;
    frame.camera = setup_.camera;
    if (run.headless.draw(*run.device, frame, setup_.params, run.timer) != sf::Result::Ok) {
        return false;
    }
    if (warm_ && frame_ >= kSkippedFrames) cpu_.push_back(run.headless.cpuMilliseconds());
    ++frame_;
    if (warm_ && frame_ == kSkippedFrames + setup_.frames) finishTurn();
    return true;
}

void TimingRun::finishTurn() {
    Run& run = *runs_[current()];
    // the last times are still on their way
    run.device->waitIdle();
    const auto& passes = run.timer.frames();
    std::vector<TimedFrame> round;
    for (size_t i = 0; i < cpu_.size(); ++i) {
        TimedFrame frame;
        frame.cpu = cpu_[i];
        if (passes.size() == cpu_.size()) frame.passes = passes[i];
        round.push_back(std::move(frame));
    }
    report_.backends[current()].rounds.push_back(std::move(round));
    cpu_.clear();
    warm_ = false;
    frame_ = 0;
    ++turn_;
}
