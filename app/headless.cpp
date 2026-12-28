#include "headless.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <utility>

namespace sf = sameframe;

sf::Result HeadlessDemo::init(sf::Device& device, Demo& demo, sf::ShaderCompiler& compiler,
                              uint32_t width, uint32_t height) {
    demo_ = &demo;
    messages_.clear();
    sf::Result result = demo.init(device);
    if (result != sf::Result::Ok) return result;
    for (const char* name : demo.shaders()) {
        sf::ShaderProgram program;
        std::string messages;
        const bool compiled = compiler.compile(device.caps().backend, name, &program, &messages);
        std::fprintf(stderr, "%s", messages.c_str());
        messages_ += messages;
        if (!compiled) return sf::Result::InvalidArgument;
        programs_.push_back(std::move(program));
    }
    constexpr sf::Format kFormat = sf::Format::RGBA8Unorm;
    result = target_.resize(device, kFormat, width, height);
    if (result == sf::Result::Ok) {
        result = demo.setShaders(device, {programs_.data(), programs_.size()}, kFormat);
        if (!demo.error().empty()) std::fprintf(stderr, "%s\n", demo.error().c_str());
        messages_ += demo.error();
    }
    if (result == sf::Result::Ok) result = demo.resize(device, width, height);
    return result;
}

void HeadlessDemo::shutdown(sf::Device& device) {
    if (demo_) demo_->shutdown(device);
    demo_ = nullptr;
    programs_.clear();
    target_.shutdown(device);
}

sf::Result HeadlessDemo::draw(sf::Device& device, const DemoFrame& frame,
                              const ShaderParams& params, GpuTimer& timer, bool image) {
    sf::Result result = device.beginFrame();
    if (result != sf::Result::Ok) return result;
    result = submit(device, frame, params, timer, image);
    if (result == sf::Result::Ok) timer.read(device);
    if (result == sf::Result::Ok && image) result = target_.read(device);
    device.endFrame();
    return result;
}

sf::Result HeadlessDemo::submit(sf::Device& device, const DemoFrame& frame,
                                const ShaderParams& params, GpuTimer& timer, bool image) {
    const auto start = std::chrono::steady_clock::now();
    sf::CommandList* cmd = device.beginCommands("headless");
    if (!cmd) return sf::Result::OutOfMemory;
    std::vector<std::vector<uint8_t>> bytes;
    bytes.reserve(programs_.size());
    for (const sf::ShaderProgram& program : programs_) bytes.push_back(params.pack(program));
    DemoTarget target;
    target.texture = target_.texture();
    target.view = target_.view();
    target.width = target_.width();
    target.height = target_.height();
    target.params = {bytes.data(), bytes.size()};
    target.timer = &timer;
    demo_->record(*cmd, frame, target);
    if (image) target_.copy(*cmd);
    sf::CommandList* const lists[] = {cmd};
    const sf::Result result = device.submit(lists);
    const std::chrono::duration<double, std::milli> taken =
        std::chrono::steady_clock::now() - start;
    cpuMilliseconds_ = taken.count();
    return result;
}

sf::Result HeadlessDemo::drawImage(sf::Device& device, const DemoFrame& frame,
                                   const ShaderParams& params, sf::Image* out) {
    GpuTimer noTimer;
    sf::Result result = draw(device, frame, params, noTimer, true);
    if (result == sf::Result::Ok) result = device.waitIdle();
    if (result != sf::Result::Ok) return result;
    if (!target_.image()) return sf::Result::DeviceLost;
    *out = *target_.image();
    return sf::Result::Ok;
}
