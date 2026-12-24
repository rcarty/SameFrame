#include "causes.h"

#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <sstream>
#include <system_error>
#include <tuple>
#include <utility>

#include "case_files.h"

namespace fs = std::filesystem;

namespace hunt {

namespace {

struct KnownCause {
    const char* backend;
    const char* text;  // as describeProblem writes it, without names or numbers
    const char* name;
};

const KnownCause kKnownCauses[] = {
    {"vulkan", "Case construct that targets _ has invalid branch",
     "Slang: a `case` that falls through makes invalid SPIR-V"},
    {"vulkan", "branches to the selection construct, but not to the selection header",
     "Slang: a `break` or `continue` in an `if` makes invalid SPIR-V, if the `switch` or loop "
     "around it gets simplified away"},
    {"vulkan", "exits the selection headed by",
     "Slang: a `break` or `continue` in an `if` makes invalid SPIR-V, if the `switch` or loop "
     "around it gets simplified away"},
    {"vulkan", "(OpTypeBool) does not match the type",
     "Slang: writing part of a `bool` vector in a storage buffer makes invalid SPIR-V"},
    {"opengl", "implicit cast from _ to _",
     "Slang: writing part of a `bool` vector in a storage buffer makes invalid SPIR-V"},
    {"opengl", "conflicts with previous declaration",
     "SPIRV-Cross: two variables that were never set get the same name"},
    {"d3d12", "Access to out-of-bounds memory is disallowed",
     "DXC: it rejects code in a loop that can never run"},
    {"d3d12", "Assignment of undefined values to UAV",
     "DXC: it rejects code in a loop that can never run"},
    {"webgpu", "non-host-shareable", "Slang: a `bool` in a storage buffer makes invalid WGSL"},
    {"webgpu", "error: _ cannot be represented as _",
     "Slang: a constant shift that overflows makes invalid WGSL"},
    {"webgpu", "cannot take the address of an rvalue",
     "Dawn: its Metal code puts a type cast in brackets, which can read as something else"},
    {"webgpu", "XPC_ERROR_CONNECTION_INTERRUPTED", "Apple: its shader compiler crashes"},
    {"metal", "XPC_ERROR_CONNECTION_INTERRUPTED", "Apple: its shader compiler crashes"},
    {"d3d12", "crashed in compile",
     "Slang, or maybe DXC: a crash while compiling, so far always from a constant `select`"},
};

const char* const kBackends[] = {"vulkan", "d3d12", "webgpu", "opengl", "metal"};

std::string backendOf(const std::string& text) {
    for (const std::string backend : kBackends) {
        if (text.rfind(backend + " ", 0) == 0) return backend;
    }
    return {};
}

// messages can have semicolons in them too
std::vector<std::string> splitProblem(const std::string& problem) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (size_t at = problem.find("; "); at != std::string::npos; at = problem.find("; ", at + 2)) {
        if (backendOf(problem.substr(at + 2)).empty()) continue;
        parts.push_back(problem.substr(start, at - start));
        start = at + 2;
    }
    parts.push_back(problem.substr(start));
    return parts;
}

std::string nameOf(const std::string& part) {
    const std::string backend = backendOf(part);
    for (const KnownCause& known : kKnownCauses) {
        if (backend == known.backend && part.find(known.text) != std::string::npos) {
            return known.name;
        }
    }
    return "Not known: " + part;
}

struct Example {
    std::string name;  // of its folder
    std::string source;
    size_t causes = 0;
    bool shrunk = false;
};

struct Group {
    uint64_t seen = 0;
    std::vector<Example> examples;
};

using Groups = std::map<std::string, Group>;

bool readCounts(const std::string& folder, Groups* groups) {
    std::string text;
    if (!readText(folder + "/state.txt", &text)) return false;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::string name;
        words >> name;
        if (name != "problem") continue;
        uint64_t seen = 0;
        uint32_t shrunk = 0;
        uint32_t kept = 0;
        std::string problem;
        words >> seen >> shrunk >> kept >> std::ws;
        std::getline(words, problem);
        for (const std::string& cause : causesOf(problem)) (*groups)[cause].seen += seen;
    }
    return true;
}

void readExamples(const std::string& folder, Groups* groups) {
    std::error_code error;
    fs::directory_iterator entry(folder + "/findings", error);
    for (; !error && entry != fs::directory_iterator(); entry.increment(error)) {
        Example example;
        example.name = entry->path().filename().string();
        const std::string path = folder + "/findings/" + example.name;
        std::string readme;
        // the ones that only happened once might not be shader bugs
        if (example.name.find("-once") != std::string::npos ||
            !readText(path + "/README.md", &readme) || readme.rfind("# ", 0) != 0 ||
            !readText(path + "/shader.slang", &example.source)) {
            continue;
        }
        example.shrunk = readme.find("This hasn't been cut down.") == std::string::npos;
        const std::vector<std::string> causes = causesOf(readme.substr(2, readme.find('\n') - 2));
        example.causes = causes.size();
        for (const std::string& cause : causes) (*groups)[cause].examples.push_back(example);
    }
}

// the easiest one to read comes first
bool isBetter(const Example& a, const Example& b) {
    return std::make_tuple(!a.shrunk, a.causes, a.source.size(), a.name) <
           std::make_tuple(!b.shrunk, b.causes, b.source.size(), b.name);
}

std::string describeGroup(const std::string& cause, const Group& group) {
    std::string out = "\n## " + cause + "\n\nSeen in " + std::to_string(group.seen) + " shaders.";
    if (group.examples.empty()) return out + " None were saved.\n";
    const Example& best = group.examples.front();
    out += " The best example is `findings/" + best.name + "`";
    out += best.shrunk ? ".\n" : ", which hasn't been cut down.\n";
    if (group.examples.size() > 1) {
        out += "\nThe others are";
        for (size_t i = 1; i < group.examples.size(); ++i) {
            out += (i == 1 ? " " : ", ") + group.examples[i].name;
        }
        out += ".\n";
    }
    // a big one would bury the rest of the list
    constexpr size_t kLongest = 3000;
    if (best.source.size() <= kLongest) out += "\n```hlsl\n" + best.source + "```\n";
    return out;
}

}

std::vector<std::string> causesOf(const std::string& problem) {
    std::vector<std::string> causes;
    std::string wrong;
    for (const std::string& part : splitProblem(problem)) {
        const std::string backend = backendOf(part);
        if (!backend.empty() && part == backend + " wrong answers") {
            wrong += (wrong.empty() ? "" : ", ") + backend;
            continue;
        }
        const std::string name = nameOf(part);
        if (std::find(causes.begin(), causes.end(), name) == causes.end()) causes.push_back(name);
    }
    // these can be different bugs, as there's no message to tell them apart
    if (!wrong.empty()) causes.push_back("Check each one: wrong answers on " + wrong);
    return causes;
}

bool groupFindings(const std::string& folder) {
    Groups groups;
    if (!readCounts(folder, &groups)) {
        std::fprintf(stderr, "there's no hunt in %s\n", folder.c_str());
        return false;
    }
    readExamples(folder, &groups);
    std::vector<std::pair<std::string, Group>> sorted(groups.begin(), groups.end());
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const auto& a, const auto& b) { return a.second.seen > b.second.seen; });
    std::string out =
        "# Shader bugs by cause\n\nA shader with more than one bug counts for each.\n";
    for (auto& [cause, group] : sorted) {
        std::sort(group.examples.begin(), group.examples.end(), isBetter);
        out += describeGroup(cause, group);
        std::printf("%6" PRIu64 "  %s\n", group.seen, cause.c_str());
    }
    return writeText(folder + "/causes.md", out);
}

}
