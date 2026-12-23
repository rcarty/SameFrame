#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "causes.h"
#include "generate.h"
#include "hunter.h"
#include "worker.h"

namespace sf = sameframe;

namespace {

constexpr const char* kUsage =
    "shader_hunt <folder>          looks for shader bugs, or carries on where it stopped\n"
    "shader_hunt --case <folder>   runs one that it found\n"
    "shader_hunt --group <folder>  sorts what a hunt found by cause, into causes.md\n"
    "shader_hunt --show <seed>     prints the shader that a seed makes\n"
    "\n"
    "It stops with Ctrl+C, or when there's a file called stop in the folder.\n"
    "\n"
    "  --minutes <n>       stop after this long\n"
    "  --count <n>         stop after this many shaders\n"
    "  --seed <n>          where to start in a new folder, instead of 0\n"
    "  --workers <n>       how many to test at once, instead of one for every two threads\n"
    "  --backend <a,b>     such as vulkan,d3d12, instead of all of them\n"
    "  --limit <seconds>   how long a shader can take to compile or run, instead of 60\n"
    "  --no-validation     faster, but misses invalid shaders that still work\n"
    "  --plant <what>      wrong, crash or hang, puts a mistake in the first backend\n";

struct Arguments {
    hunt::HuntOptions hunt;
    hunt::WorkerOptions worker;
    bool isWorker = false;
    bool isCase = false;
    bool group = false;
    bool show = false;
};

bool number(const char* text, uint64_t* out) {
    char* end = nullptr;
    *out = std::strtoull(text, &end, 10);
    return *text >= '0' && *text <= '9' && *end == 0;
}

bool number(const char* text, uint32_t* out) {
    uint64_t value = 0;
    if (!number(text, &value) || value > UINT32_MAX) return false;
    *out = static_cast<uint32_t>(value);
    return true;
}

bool parsePlant(const char* text, hunt::Plant* out) {
    if (std::strcmp(text, "wrong") == 0) {
        *out = hunt::Plant::Wrong;
    } else if (std::strcmp(text, "crash") == 0) {
        *out = hunt::Plant::Crash;
    } else if (std::strcmp(text, "hang") == 0) {
        *out = hunt::Plant::Hang;
    } else {
        return false;
    }
    return true;
}

bool parse(int argc, char** argv, Arguments* out) {
    hunt::HuntOptions& hunt = out->hunt;
    hunt.workers = std::max(std::thread::hardware_concurrency() / 2, 1u);
    hunt.worker = {argv[0], "--worker"};
    for (int i = 1; i < argc; ++i) {
        const std::string name = argv[i];
        if (name == "--worker") {
            out->isWorker = true;
            continue;
        }
        if (name == "--no-validation") {
            out->worker.validate = false;
            hunt.worker.push_back(name);
            continue;
        }
        if (name.rfind("--", 0) != 0) {
            if (!hunt.folder.empty()) return false;
            hunt.folder = name;
            continue;
        }
        if (++i == argc) return false;
        const char* value = argv[i];
        bool ok = false;
        if (name == "--case") {
            out->isCase = true;
            hunt.folder = value;
            ok = true;
        } else if (name == "--group") {
            out->group = true;
            hunt.folder = value;
            ok = true;
        } else if (name == "--show") {
            out->show = true;
            ok = number(value, &hunt.firstSeed);
        } else if (name == "--seed") {
            ok = number(value, &hunt.firstSeed);
        } else if (name == "--count") {
            ok = number(value, &hunt.count);
        } else if (name == "--minutes") {
            ok = number(value, &hunt.minutes);
        } else if (name == "--workers") {
            ok = number(value, &hunt.workers) && hunt.workers > 0;
        } else if (name == "--limit") {
            ok = number(value, &hunt.limitSeconds) && hunt.limitSeconds > 0;
        } else if (name == "--backend") {
            ok = hunt::splitBackends(value, &hunt.backends);
            hunt.worker.insert(hunt.worker.end(), {name, value});
        } else if (name == "--plant") {
            ok = parsePlant(value, &out->worker.plant);
            hunt.worker.insert(hunt.worker.end(), {name, value});
        }
        if (!ok) return false;
    }
    if (hunt.backends.empty()) {
        for (const sf::Backend backend : sf::compiledBackends()) hunt.backends.push_back(backend);
    }
    out->worker.backends = hunt.backends;
    return out->isWorker || out->show || !hunt.folder.empty();
}

}

int main(int argc, char** argv) {
    Arguments arguments;
    if (!parse(argc, argv, &arguments)) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    if (arguments.isWorker) return hunt::runWorker(arguments.worker);
    if (arguments.show) {
        const hunt::Shader shader = hunt::generate(arguments.hunt.firstSeed);
        std::fputs(hunt::printProgram(shader.program).c_str(), stdout);
        return 0;
    }
    if (arguments.group) return hunt::groupFindings(arguments.hunt.folder) ? 0 : 2;
    return arguments.isCase ? hunt::runCase(arguments.hunt) : hunt::huntBugs(arguments.hunt);
}
