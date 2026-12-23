#include <cstdio>
#include <string>
#include <vector>

#include "causes.h"
#include "report.h"
#include "worker.h"

namespace {

using hunt::Outcome;
using hunt::Verdict;
using sameframe::Backend;

Outcome bad(Backend backend, Verdict verdict, const char* stage, const char* message) {
    Outcome outcome;
    outcome.backend = backend;
    outcome.verdict = verdict;
    outcome.stage = stage;
    outcome.message = message;
    return outcome;
}

Outcome wrong(Backend backend) { return bad(backend, Verdict::Wrong, "run", ""); }

Outcome right(Backend backend) { return bad(backend, Verdict::Right, "", ""); }

bool blames(const std::vector<Outcome>& outcomes, const char* who) {
    const std::vector<hunt::DeviceInfo> devices = {{Backend::Vulkan, "NVIDIA GeForce", ""},
                                                   {Backend::D3D12, "NVIDIA GeForce", ""},
                                                   {Backend::WebGPU, "AMD Radeon", ""},
                                                   {Backend::OpenGL, "NVIDIA GeForce/PCIe", ""}};
    const std::string cause = hunt::likelyCause(outcomes, devices);
    const bool ok = cause.rfind(who, 0) == 0;
    if (!ok) std::fprintf(stderr, "FAILED: blamed %s\nnot %s\n", cause.c_str(), who);
    return ok;
}

bool splits(const std::string& problem, const std::vector<const char*>& causes) {
    const std::vector<std::string> got = hunt::causesOf(problem);
    bool ok = got.size() == causes.size();
    for (size_t i = 0; ok && i < got.size(); ++i) ok = got[i].rfind(causes[i], 0) == 0;
    if (!ok) std::fprintf(stderr, "FAILED: the causes of %s\n", problem.c_str());
    return ok;
}

bool findsError(const char* messages, const char* error) {
    const std::string got = hunt::firstError(messages);
    const bool ok = got == error;
    if (!ok) std::fprintf(stderr, "FAILED: found %s\nnot %s\n", got.c_str(), error);
    return ok;
}

}

int main() {
    const Outcome spirv =
        bad(Backend::Vulkan, Verdict::Failed, "pipeline", "invalid SPIR-V: bad block");
    const Outcome wgsl =
        bad(Backend::WebGPU, Verdict::Failed, "pipeline", "Error while parsing WGSL: :1:2");
    const Outcome crash = bad(Backend::D3D12, Verdict::Crashed, "compile", "");
    const Outcome fine = right(Backend::OpenGL);

    bool ok = blames({spirv, fine}, "Slang, as its SPIR-V");
    ok = blames({wgsl, fine}, "Slang, as Dawn") && ok;
    ok = blames({crash, fine}, "Slang or DXC") && ok;
    ok = blames({spirv, crash, fine}, "more than one bug") && ok;
    ok = blames({wrong(Backend::Vulkan), fine}, "the Vulkan driver") && ok;
    ok = blames({wrong(Backend::Vulkan), wrong(Backend::D3D12), fine}, "the NVIDIA driver") && ok;
    ok =
        blames({wrong(Backend::Vulkan), wrong(Backend::WebGPU), fine}, "Slang, as unrelated") && ok;
    ok = blames({wrong(Backend::Vulkan), wrong(Backend::OpenGL)}, "Slang's front end") && ok;

    // a known cause has to match what describeProblem writes
    const Outcome fallthrough =
        bad(Backend::Vulkan, Verdict::Failed, "pipeline",
            "invalid SPIR-V: Case construct that targets '6[%6]' has invalid branch to block '8'");
    const Outcome shift = bad(Backend::WebGPU, Verdict::Failed, "pipeline",
                              "Error while parsing WGSL: :4:3 error: '65536 << 31' cannot be "
                              "represented as 'u32'");
    ok = splits(hunt::describeProblem({fallthrough, crash, fine}),
                {"Slang: a `case`", "Slang, or maybe DXC"}) &&
         ok;
    ok = splits(hunt::describeProblem({shift, wrong(Backend::Vulkan), wrong(Backend::D3D12)}),
                {"Slang: a constant shift", "Check each one: wrong answers on vulkan, d3d12"}) &&
         ok;
    ok = splits("opengl failed in pipeline: one; two", {"Not known: opengl failed in pipeline"}) &&
         ok;
    ok = splits(
             "d3d12 failed in compile: dxc #.#: hlsl.hlsl(#): error :  Assignment of undefined "
             "values to UAV.",
             {"DXC: it rejects"}) &&
         ok;
    ok = findsError(
             "DXC compile failed with error: E_FAIL.\n - While compiling\nhlsl:4:9: error: bad",
             "DXC compile failed with error: E_FAIL. hlsl:4:9: error: bad") &&
         ok;
    ok = findsError("DXC compile failed with error: E_FAIL.\n - While compiling",
                    "DXC compile failed with error: E_FAIL.") &&
         ok;
    ok = findsError("spirv-val produced an error:\nbad block", "invalid SPIR-V: bad block") && ok;
    ok =
        findsError("a warning\nfile.slang(3): error 1: bad\nmore", "file.slang(3): error 1: bad") &&
        ok;
    return ok ? 0 : 1;
}
