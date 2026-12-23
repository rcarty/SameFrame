#include "report.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "private_paths.h"
#include "test_adapter.h"

namespace sf = sameframe;
namespace fs = std::filesystem;

namespace {

constexpr int kSkipped = 77;
int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

struct Target {
    sf::Device* device = nullptr;
    sf::Result result = sf::Result::NotReady;
    std::string lastError;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) static_cast<Target*>(user)->lastError = message;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    auto* target = static_cast<Target*>(user);
    target->result = result;
    target->device = device;
}

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

void testPaths() {
    const auto is = [](const char* text, const char* expected) {
        const std::string got = withoutPaths(text, {"C:\\Users\\Jo Smith", "/home/jo smith/"});
        if (got != expected) std::fprintf(stderr, "%s became %s\n", text, got.c_str());
        check(got == expected, "a path");
    };
    is("/opt/work/a.slang(3): error 1", "a.slang(3): error 1");
    is("in \"D:\\work\\a.slang\", line 2", "in \"a.slang\", line 2");
    is("c:/users/jo smith/work/a.slang:3:4", "a.slang:3:4");
    is("/home/jo smith/a.slang and /home/jo smith", "a.slang and ");
    is("\\\\server\\share\\a.slang", "a.slang");
    is("1/2 or 3 / 4, N/A and /", "1/2 or 3 / 4, N/A and /");
    is("NVIDIA 610.62 (D3D12)", "NVIDIA 610.62 (D3D12)");
}

void testReport(const std::vector<CheckDevice>& devices, const char* shaderDir) {
    std::error_code error;
    const fs::path folder = fs::temp_directory_path() / "sameframe-report-test";
    fs::remove_all(folder, error);
    fs::create_directories(folder, error);
    sf::ShaderCompiler compiler(shaderDir);
    ReportSetup setup;
    setup.demos = {{"cube", 5}};
    setup.width = 64;
    setup.height = 64;
    setup.timedFrames = 3;
    setup.warmUp = std::chrono::milliseconds(20);
    check(makeReport((folder / "gpu.html").string(), devices, compiler, setup), "makes a report");
    const std::string json = read(folder / "gpu.json");
    check(has(json, "\"stoppedAt\":\"\""), "finishes");
    check(has(json, "\"name\":\"shared edges\"") && has(json, "\"status\":\"passed\""),
          "strict tests");
    check(has(json, "\"picture\":\"identical\"") && has(json, "\"cpuFrames\":["), "a demo");
    check(!has(json, "base64"), "the data is small");
    const std::string page = read(folder / "gpu.html");
    check(has(page, "\"cube/") && has(page, "data:image/png;base64,iVBOR"), "a picture");
    check(has(page, json.c_str()), "the page has the same data");
    check(!has(page, "@REPORT@") && !has(page, "@PICTURES@"), "the page is filled in");
    fs::remove_all(folder, error);
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    testPaths();
    std::vector<Target> targets(sf::compiledBackends().count);
    std::vector<CheckDevice> devices;
    for (size_t i = 0; i < targets.size(); ++i) {
        sf::DeviceDesc desc;
        desc.backend = sf::compiledBackends()[i];
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &targets[i];
        sf::createDevice(desc, onDevice, &targets[i]);
        if (targets[i].device) {
            devices.push_back({targets[i].device, &targets[i].lastError});
        } else {
            check(targets[i].result == sf::Result::Unsupported, "makes a device");
        }
    }
    if (!devices.empty()) testReport(devices, argv[1]);
    for (Target& target : targets) sf::destroyDevice(target.device);
    if (failures > 0) return 1;
    return devices.empty() ? kSkipped : 0;
}
