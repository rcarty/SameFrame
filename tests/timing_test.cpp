#include "timing.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "backend.h"
#include "sameframe/rhi.h"
#include "shader_params.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kFrames = 7;
int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

void testNumbers() {
    check(median({}) == 0.0 && median({3.0, 1.0, 2.0}) == 2.0, "median");
    check(median({4.0, 1.0, 2.0, 3.0}) == 2.5, "median of an even count");
    check(axisTop(5.7) == 6.0 && axisTop(0.6) >= 0.6 && axisTop(0.0) == 1.0, "axis top");

    BackendTimes times;
    times.rounds = {{{1.0, {{"a", 2.0}, {"b", 3.0}}}},
                    {{5.0, {{"a", 9.0}, {"b", 1.0}}}},
                    {{2.0, {{"a", 4.0}, {"b", 2.0}}}}};
    check(frameTimes(times, "CPU") == std::vector<double>{2.0}, "CPU across rounds");
    check(frameTimes(times, "GPU") == std::vector<double>{6.0}, "GPU across rounds");
    check(frameTimes(times, "a") == std::vector<double>{4.0}, "a pass across rounds");
}

void testSettings() {
    ShaderParams params;
    check(params.set("size", "0.25") && params.set("tint", "1,0.5,0"), "settings");
    check(!params.set("size", "") && !params.set("size", "1,") && !params.set("size", "1x") &&
              !params.set("size", "1,2,3,4,5"),
          "bad settings");
    sf::ShaderProgram program;
    program.paramsBytes = 16;
    sf::ShaderParam size;
    size.name = "size";
    size.value[0] = 1.0f;
    program.params = {size};
    check(!params.checkNames({&program, 1}), "a name the shader doesn't have");
    float value = 0.0f;
    std::memcpy(&value, params.pack(program).data(), sizeof(value));
    check(value == 0.25f, "a setting before the sliders exist");
    params.reset({&program, 1});
    std::memcpy(&value, params.pack(program).data(), sizeof(value));
    check(value == 0.25f, "a setting becomes the slider's start");
}

std::string read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void testRun(const std::vector<sf::Device*>& devices, const char* shaderDir) {
    sf::ShaderCompiler compiler(shaderDir);
    TimingSetup setup;
    setup.demoCamera = true;
    setup.width = 64;
    setup.height = 64;
    setup.frames = kFrames;
    setup.warmUp = std::chrono::milliseconds(20);
    TimingRun run;
    check(run.start(devices, compiler, setup), "start");
    std::vector<size_t> order;
    while (run.isActive()) {
        const size_t device = run.current();
        if (order.empty() || order.back() != device) order.push_back(device);
        run.step(50.0);
    }
    check(run.isComplete() && !run.failed(), "finishes");
    if (devices.size() == 2) check(order == std::vector<size_t>{0, 1, 0, 1}, "there and back");
    const TimingReport& report = run.report();
    check(report.backends.size() == devices.size(), "every backend");
    for (size_t i = 0; i < report.backends.size(); ++i) {
        const BackendTimes& times = report.backends[i];
        const bool timed = sf::hasAny(devices[i]->caps().features, sf::Feature::Timestamps);
        check(times.rounds.size() == 3, "every round");
        for (const std::vector<TimedFrame>& round : times.rounds) {
            check(round.size() == kFrames, "every frame");
            // a frame this small can be too quick for the GPU's clock
            double gpu = 0.0;
            for (const TimedFrame& frame : round) {
                check(frame.cpu > 0.0, "CPU time");
                gpu += totalTime(frame.passes);
            }
            check(!timed || gpu > 0.0, "GPU time");
        }
    }
    const std::string name =
        (std::filesystem::temp_directory_path() / "sameframe-timing-test").string();
    check(saveCsv(name + ".csv", report) && saveGraph(name + ".svg", report), "saves");
    const std::string csv = read(name + ".csv");
    check(csv.rfind("demo,width,height,backend,adapter,round,frame,name,ms\n", 0) == 0, "csv");
    check(read(name + ".svg").find("</svg>") != std::string::npos, "svg");
    std::error_code error;
    std::filesystem::remove(name + ".csv", error);
    std::filesystem::remove(name + ".svg", error);

    check(run.start(devices, compiler, setup) && run.step(1.0), "starts again");
    run.shutdown();
    check(!run.isActive() && !run.isComplete(), "can be cancelled");
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    testNumbers();
    testSettings();
    std::vector<sf::Device*> devices;
    for (const sf::Backend backend : sf::compiledBackends()) {
        const int before = failures;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &failures;
        Created created;
        sf::createDevice(desc, onDevice, &created);
        if (created.device) devices.push_back(created.device);
        if (created.result == sf::Result::Unsupported) failures = before;
    }
    if (!devices.empty()) testRun(devices, argv[1]);
    for (sf::Device* device : devices) sf::destroyDevice(device);
    if (failures > 0) return 1;
    return devices.empty() ? kSkipped : 0;
}
