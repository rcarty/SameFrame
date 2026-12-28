#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "sameframe/rhi.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;

struct State {
    sf::Device* device = nullptr;
    sf::Result created = sf::Result::NotReady;
    std::string error;
};

struct Case {
    const char* name;
    const char* code;
    const char* entryPoint;
    bool works;
    bool needsValidation;
};

constexpr const char* kGood = "@compute @workgroup_size(1) fn main() {}";

const Case kCases[] = {
    {"good", kGood, "main", true, false},
    {"syntax error", "@compute @workgroup_size(1) fn main() { nope }", "main", false, false},
    {"no such entry point", kGood, "other", false, true},
    {"binding that isn't in the layout",
     "@group(0) @binding(0) var<storage, read_write> data: array<u32>;"
     "@compute @workgroup_size(1) fn main() { data[0] = 1u; }",
     "main", false, true},
    {"good after bad", kGood, "main", true, false},
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    if (level == sf::LogLevel::Error) static_cast<State*>(user)->error = message;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    auto* state = static_cast<State*>(user);
    state->created = result;
    state->device = device;
}

sf::ShaderCode shaderCode(const char* code, const char* entryPoint = "main") {
    sf::ShaderCode out;
    out.code = {reinterpret_cast<const uint8_t*>(code), std::strlen(code)};
    out.entryPoint = entryPoint;
    return out;
}

bool check(State& state, const char* name, sf::Result result, bool works) {
    const bool ok = works ? result == sf::Result::Ok && state.error.empty()
                          : result == sf::Result::InvalidArgument && !state.error.empty();
    std::printf("%s: %s, result %d %s\n", ok ? "ok" : "FAILED", name, static_cast<int>(result),
                state.error.c_str());
    std::fflush(stdout);
    state.error.clear();
    return ok;
}

bool testCompute(State& state, const Case& item) {
    sf::ComputePipelineDesc desc;
    desc.name = item.name;
    desc.shader = shaderCode(item.code, item.entryPoint);
    sf::PipelineHandle pipeline;
    const sf::Result result = state.device->createComputePipeline(desc, &pipeline);
    state.device->destroy(pipeline);
    return check(state, item.name, result, item.works);
}

// Slang allows this, but WGSL doesn't
bool testDerivative(State& state) {
    sf::RenderPipelineDesc desc;
    desc.name = "derivative in a branch";
    desc.vertex = shaderCode("@vertex fn main() -> @builtin(position) vec4f { return vec4f(); }");
    desc.fragment = shaderCode(
        "@fragment fn main(@builtin(position) at: vec4f) -> @location(0) vec4f {"
        "if (at.x > 1.0) { return dpdx(at); } return at; }");
    sf::ColorTargetState target;
    target.format = sf::Format::RGBA8Unorm;
    desc.colorTargets = {&target, 1};
    sf::PipelineHandle pipeline;
    const sf::Result result = state.device->createRenderPipeline(desc, &pipeline);
    state.device->destroy(pipeline);
    return check(state, desc.name, result, false);
}

}

int main() {
    int failures = 0;
    // the app turns these off in release
    for (const bool validation : {true, false}) {
        State state;
        sf::DeviceDesc desc;
        desc.backend = sf::Backend::WebGPU;
        desc.adapterName = testAdapter();
        desc.rhiValidation = validation;
        desc.nativeValidation = validation;
        desc.log = onLog;
        desc.logUser = &state;
        sf::createDevice(desc, onDevice, &state);
        if (state.created == sf::Result::Unsupported) return kSkipped;
        if (state.created != sf::Result::Ok) return 1;
        std::printf("validation %s\n", validation ? "on" : "off");
        std::fflush(stdout);
        failures += testDerivative(state) ? 0 : 1;
        for (const Case& item : kCases) {
            if (item.needsValidation && !validation) continue;
            failures += testCompute(state, item) ? 0 : 1;
        }
        sf::destroyDevice(state.device);
    }
    return failures == 0 ? 0 : 1;
}
