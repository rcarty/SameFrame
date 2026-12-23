#include "shader_check.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "camera_controllers.h"
#include "test_adapter.h"

namespace sf = sameframe;
namespace fs = std::filesystem;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kWidth = 150;  // not a multiple of the workgroup size
constexpr uint32_t kHeight = 90;
int failures = 0;

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what.c_str());
    ++failures;
}

struct Target {
    sf::Device* device = nullptr;
    sf::Result result = sf::Result::NotReady;
    std::string lastError;
    int errors = 0;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level != sf::LogLevel::Error) return;
    auto* target = static_cast<Target*>(user);
    target->lastError = message;
    ++target->errors;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    auto* target = static_cast<Target*>(user);
    target->result = result;
    target->device = device;
}

void write(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

const std::string kStart = R"(
import sameframe;
import ui;
import shared;
struct Params { [Range(0, 1, 0.25)] float level; int count; };
struct Block { ConstantBuffer<Params> params; ConstantBuffer<Frame> frame; OUTPUT };
ParameterBlock<Block> block;
float4 colorAt(float2 at)
{
    return float4(at / block.frame.resolution, block.params.level * block.params.count * kHalf, 1);
}
)";
const std::string kFragment = R"(
#define OUTPUT
)" + kStart + R"(
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target { return colorAt(position.xy); }
)";
const std::string kCompute = R"(
#define OUTPUT RWTexture2D<float4> output;
)" + kStart + R"(
[shader("compute")]
[numthreads(8, 4, 1)]
void computeMain(uint3 id : SV_DispatchThreadID) { block.output[id.xy] = colorAt(id.xy + 0.5); }
)";
// only WebGPU is without bindless
const std::string kDifferent = R"(
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target
{
    return float4(BINDLESS && position.x < 20.0 ? 1.0 : 0.5);
}
)";
const std::string kBroken = R"(
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target
{
#if BINDLESS
    return float4(1);
#else
    return missing;
#endif
}
)";
const std::string kTexture = R"(
struct Block { Texture2D<float4> wood; };
ParameterBlock<Block> block;
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target { return block.wood.Load(int3(0)); }
)";

void testVerdicts() {
    sf::CompareResult result;
    result.sameSize = true;
    check(verdictOf(result, 5000) == Verdict::Identical, "identical");
    result.pixelsDifferent = 900;
    result.pixelsOver = 5;
    check(verdictOf(result, 5000) == Verdict::Close, "a few pixels over");
    result.pixelsOver = 6;
    check(verdictOf(result, 5000) == Verdict::Different, "too many pixels over");
}

class Checker {
public:
    Checker(std::vector<CheckDevice> devices, const char* shaderDir, fs::path folder)
        : devices_(std::move(devices)), compiler_(shaderDir), folder_(std::move(folder)) {}

    ShaderCheck run(const fs::path& file) {
        CheckSetup setup;
        setup.demo.name = "shader";
        setup.demo.shader = file.string();
        setup.frame.number = 30;
        setup.params.set("count", "3");
        setup.width = kWidth;
        setup.height = kHeight;
        sf::OrbitController orbit;
        orbit.focus(setup.frame.camera, sf::vec3(0.0f, 0.0f, 0.0f), 8.0f);
        return checkShader(devices_, compiler_, setup);
    }

    ShaderCheck run(const std::string& name, const std::string& source) {
        write(folder_ / name, source);
        return run(folder_ / name);
    }

private:
    std::vector<CheckDevice> devices_;
    sf::ShaderCompiler compiler_;
    fs::path folder_;
};

void testMatching(Checker& checker) {
    const ShaderCheck fragment = checker.run("my shader-1.slang", kFragment);
    const ShaderCheck compute = checker.run("compute.slang", kCompute);
    check(fragment.matches(), "a fragment shader matches everywhere");
    check(compute.matches(), "a compute shader matches everywhere");
    if (!fragment.matches() || !compute.matches()) return;
    check(checker.run({}).matches(), "the example matches everywhere");

    const sf::Image& image = fragment.backends[0].image;
    const uint8_t* last = &image.rgba[image.rgba.size() - 4];
    check(last[0] > 250 && last[1] > 250, "the frame buffer has the resolution");
    // 0.25 * 3 * 0.5
    check(last[2] == 95 || last[2] == 96, "params and imports");
    const sf::CompareResult same = sf::compareImages(image, compute.backends[0].image);
    check(same.passed, "both kinds of shader draw the same thing");

    const BackendCheck& backend = fragment.backends[0];
    check(backend.program.params.size() == 2 &&
              fragment.setup.params.text(backend.program.params[0]) == "0.25" &&
              fragment.setup.params.text(backend.program.params[1]) == "3",
          "slider values as text");
}

void testDifferent(Checker& checker, const fs::path& folder) {
    const ShaderCheck different = checker.run("different.slang", kDifferent);
    check(different.worksAnywhere() && !different.matches(), "notices a difference");
    const fs::path saved = folder / "case";
    check(saveTestCase(saved.string(), different, nullptr), "saves a test case");
    check(fs::exists(saved / "different.slang") && fs::exists(saved / "webgpu.png") &&
              fs::exists(saved / "webgpu-fragmentMain.wgsl"),
          "the test case has everything");
    const std::string readme = read(saved / "README.md");
    check(readme.find("DIFFERENT") != std::string::npos, "the readme says what's different");
    check(readme.find(folder.string()) == std::string::npos, "the readme has no private paths");
    check(!checker.run(saved / "different.slang").matches(), "the test case shows it again");

    const ShaderCheck broken = checker.run("broken.slang", kBroken);
    check(broken.worksAnywhere() && !broken.matches(), "notices one that doesn't compile");
    for (const BackendCheck& backend : broken.backends) {
        const bool fails = backend.caps.backend == sf::Backend::WebGPU;
        check(fails == (backend.error.find("missing") != std::string::npos), "says why");
        check(backend.error.find(folder.string()) == std::string::npos, "errors have no paths");
    }
    const ShaderCheck texture = checker.run("texture.slang", kTexture);
    check(!texture.worksAnywhere(), "refuses a texture");
    check(texture.backends[0].error.find("wood") != std::string::npos, "says which binding");
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    testVerdicts();
    std::vector<Target> targets(sf::compiledBackends().count);
    std::vector<CheckDevice> devices;
    for (size_t i = 0; i < targets.size(); ++i) {
        sf::DeviceDesc desc;
        desc.backend = sf::compiledBackends()[i];
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &targets[i];
        sf::createDevice(desc, onDevice, &targets[i]);
        if (targets[i].device) devices.push_back({targets[i].device, &targets[i].lastError});
        if (targets[i].result == sf::Result::Unsupported) targets[i].errors = 0;
    }
    const bool skipped = devices.size() < 2;
    if (!skipped) {
        const fs::path folder = fs::temp_directory_path() / "sameframe-shader-check";
        std::error_code error;
        fs::remove_all(folder, error);
        fs::create_directories(folder, error);
        write(folder / "shared.slang", "public static const float kHalf = 0.5;\n");
        Checker checker(devices, argv[1], folder);
        testMatching(checker);
        testDifferent(checker, folder);
        fs::remove_all(folder, error);
    }
    for (Target& target : targets) {
        sf::destroyDevice(target.device);
        failures += target.errors;
    }
    if (failures > 0) return 1;
    return skipped ? kSkipped : 0;
}
