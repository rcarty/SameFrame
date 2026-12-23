#include <cstdio>
#include <string>
#include <vector>

#include "report.h"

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
    return ok ? 0 : 1;
}
