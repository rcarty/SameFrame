#include "report.h"

#include <algorithm>
#include <cctype>
#include <iterator>

#include "backend.h"
#include "worker.h"

namespace sf = sameframe;

namespace hunt {

namespace {

const char* const kVerdicts[] = {"right", "wrong answers", "failed", "crashed", "got stuck"};

// messages quote names and code, which change with every shader
std::string withoutDetails(const std::string& text) {
    std::string out;
    char quote = 0;
    for (const char c : withoutNumbers(text)) {
        if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '\'' || c == '"' || c == '`') {
            quote = c;
            out += "_";
        } else {
            out += c;
        }
    }
    constexpr size_t kLongest = 160;
    return out.substr(0, kLongest);
}

// error messages start with where the file is
std::string withoutPath(const std::string& text) {
    const size_t name = text.rfind(".slang");
    if (name == std::string::npos) return text;
    const size_t start = text.find_last_of("/\\ ", name);
    return start == std::string::npos ? text : text.substr(start + 1);
}

bool isBad(const Outcome& outcome) { return outcome.verdict != Verdict::Right; }

const Outcome* find(const std::vector<Outcome>& outcomes, sf::Backend backend) {
    const auto found =
        std::find_if(outcomes.begin(), outcomes.end(),
                     [backend](const Outcome& outcome) { return outcome.backend == backend; });
    return found == outcomes.end() ? nullptr : &*found;
}

bool isBad(const std::vector<Outcome>& outcomes, sf::Backend backend) {
    const Outcome* outcome = find(outcomes, backend);
    return outcome && isBad(*outcome);
}

// empty unless it went wrong before a driver could be at fault
std::string causeBeforeDriver(const Outcome& outcome) {
    const auto says = [&outcome](const char* text) {
        return outcome.message.find(text) != std::string::npos;
    };
    if (outcome.stage == "compile") {
        return outcome.backend == sf::Backend::D3D12
                   ? "Slang or DXC, as it stopped before the driver saw the shader. If `slangc "
                     "-target hlsl` goes wrong too, it's Slang."
                   : "Slang, as it stopped before the driver saw the shader.";
    }
    if (says("invalid SPIR-V")) return "Slang, as its SPIR-V breaks the rules.";
    if (says("Error while parsing WGSL")) return "Slang, as Dawn couldn't read its WGSL.";
    return {};
}

std::string causeOfOne(const Outcome& outcome) {
    std::string early = causeBeforeDriver(outcome);
    if (!early.empty()) return early;
    switch (outcome.backend) {
        case sf::Backend::Vulkan:
            return "the Vulkan driver. Slang makes OpenGL's shader the same way, so it would "
                   "probably have failed there too.";
        case sf::Backend::OpenGL:
            return "SPIRV-Cross or the OpenGL driver, as Vulkan runs the same SPIR-V.";
        case sf::Backend::WebGPU:
            return "Slang's WGSL output or Dawn. Read `webgpu.wgsl` to see which.";
        case sf::Backend::D3D12:
            return "Slang's HLSL output, DXC or the D3D12 driver. Try it with "
                   "`SAMEFRAME_ADAPTER=\"Microsoft Basic Render Driver\"`, and if that's wrong "
                   "too, it isn't the driver.";
        default:
            return "Slang or the driver.";
    }
}

// drivers from one company often share a shader compiler
std::string companyOf(const Outcome& outcome, const std::vector<DeviceInfo>& devices) {
    for (const DeviceInfo& device : devices) {
        if (device.backend == outcome.backend) {
            return device.adapter.substr(0, device.adapter.find(' '));
        }
    }
    return {};
}

}

std::string withoutNumbers(const std::string& text) {
    std::string out;
    for (const char c : text) {
        const bool digit = std::isdigit(static_cast<unsigned char>(c)) != 0;
        if (!digit) {
            out += c;
        } else if (out.empty() || out.back() != '#') {
            out += '#';
        }
    }
    return out;
}

std::string describeProblem(const std::vector<Outcome>& outcomes) {
    std::string out;
    for (const sf::Backend backend : {sf::Backend::Vulkan, sf::Backend::D3D12, sf::Backend::WebGPU,
                                      sf::Backend::OpenGL, sf::Backend::Metal}) {
        const Outcome* outcome = find(outcomes, backend);
        if (!outcome || !isBad(*outcome)) continue;
        if (!out.empty()) out += "; ";
        out += shortName(outcome->backend) + " ";
        out += kVerdicts[static_cast<size_t>(outcome->verdict)];
        if (outcome->verdict != Verdict::Wrong) out += " in " + outcome->stage;
        if (!outcome->message.empty()) {
            out += ": " + withoutDetails(withoutPath(outcome->message));
        }
    }
    return out;
}

std::string describeOutcome(const Outcome& outcome) {
    std::string out = kVerdicts[static_cast<size_t>(outcome.verdict)];
    if (outcome.verdict == Verdict::Right) return out;
    if (outcome.verdict == Verdict::Wrong) {
        return std::to_string(outcome.wrongWords) + " wrong, first in thread " +
               std::to_string(outcome.thread) + " output " + std::to_string(outcome.slot) +
               ": got 0x" + outcome.got + ", not 0x" + outcome.expected;
    }
    out += " in " + outcome.stage;
    if (!outcome.message.empty()) out += ": " + withoutPath(outcome.message);
    return out;
}

std::string likelyCause(const std::vector<Outcome>& outcomes,
                        const std::vector<DeviceInfo>& devices) {
    std::vector<Outcome> bad;
    std::copy_if(outcomes.begin(), outcomes.end(), std::back_inserter(bad),
                 [](const Outcome& outcome) { return isBad(outcome); });
    if (bad.empty()) return "nothing, as every backend got it right.";
    if (bad.size() == 1) return causeOfOne(bad.front());
    if (bad.size() == outcomes.size()) {
        return "Slang's front end, or a mistake in this tool, as every backend went wrong.";
    }
    if (std::none_of(bad.begin(), bad.end(),
                     [](const Outcome& outcome) { return causeBeforeDriver(outcome).empty(); })) {
        std::string out = "more than one bug.";
        for (const Outcome& outcome : bad) {
            out += " " + shortName(outcome.backend) + ": " + causeBeforeDriver(outcome);
        }
        return out;
    }
    if (bad.size() == 2 && isBad(outcomes, sf::Backend::Vulkan) &&
        isBad(outcomes, sf::Backend::OpenGL)) {
        return "Slang's SPIR-V output, as Vulkan and OpenGL share it. It could still be a driver, "
               "if both come from the same company.";
    }
    const std::string company = companyOf(bad.front(), devices);
    if (!company.empty() && std::all_of(bad.begin(), bad.end(), [&](const Outcome& outcome) {
            return outcome.verdict == Verdict::Wrong && companyOf(outcome, devices) == company;
        })) {
        return "the " + company +
               " driver or Slang, as all the wrong answers came from one company's GPU. Try it "
               "with `SAMEFRAME_ADAPTER=\"Microsoft Basic Render Driver\"`, and if that's right, "
               "it's probably the driver.";
    }
    return "Slang, as unrelated backends went wrong.";
}

std::string findingReadme(const Finding& finding) {
    std::string out = "# " + finding.problem + "\n\n";
    if (finding.unsteady) out += "**It only happened once**, so this may not be a shader bug.\n\n";
    out += "Suspect " + likelyCause(finding.outcomes, finding.devices) +
           " That's a guess, so check it.\n\n";
    out += "| API | GPU | Driver | Result |\n| --- | --- | --- | --- |\n";
    for (const Outcome& outcome : finding.outcomes) {
        std::string gpu = "|";
        for (const DeviceInfo& device : finding.devices) {
            if (device.backend == outcome.backend) gpu = device.adapter + " | " + device.driver;
        }
        std::string result = describeOutcome(outcome);
        std::replace(result.begin(), result.end(), '|', '/');
        out += "| ";
        out += backendName(outcome.backend);
        out += " | " + gpu;
        out += " | " + result + " |\n";
    }
    out += "\nSlang " + finding.slangVersion + ", seed " + std::to_string(finding.seed) + ".\n\n";
    out += finding.shrunk ? "`original.slang` is what it was cut down from.\n\n"
                          : "This hasn't been cut down.\n\n";
    out +=
        "Run it again with `shader_hunt --case` and this folder. The right answers are in "
        "`expected.txt`, worked out on the CPU, with a line for each thread.\n\n```hlsl\n" +
        finding.source + "```\n";
    return out;
}

}
